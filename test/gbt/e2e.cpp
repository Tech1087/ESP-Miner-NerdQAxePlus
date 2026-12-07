// End to end against a real Bitcoin Core (regtest): the real gbt::run loop, each job turned
// into a mining.notify exactly as StratumManager::gbtJob does, the header built by the
// firmware's own components/bm1397/mining.cpp (calculate_merkle_root_hash, construct_bm_job,
// test_nonce_value), a nonce mined on the CPU, the share checked and submitted with
// gbt::checkShare / gbt::submitBlock. The node must accept every block.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <thread>
#include "gbt_client.h"
#include "mining.h"
#include "mining_utils.h"

using namespace gbt;
static uint64_t nowMsHost() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ---- the node over a plain TCP connection: Content-Length or chunked answers, fed in small pieces
struct SockRpc : Rpc {
    std::string ip; int port; std::string auth; size_t feedChunk;
    SockRpc(const char *i, int p, const std::string &cred, size_t fc = 1361) : ip(i), port(p), auth(basicAuth(cred)), feedChunk(fc) {}
    Fail post(size_t len, const BodyWriter &body, Sink &sink, int &status) override {
        status = 0;
        int s = socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); inet_pton(AF_INET, ip.c_str(), &a.sin_addr);
        if (connect(s, (sockaddr *) &a, sizeof a)) { close(s); return Fail::Connect; }
        char head[512]; int hn = snprintf(head, sizeof head, "POST / HTTP/1.1\r\nHost: %s:%d\r\nAuthorization: %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", ip.c_str(), port, auth.c_str(), len);
        auto wr = [&](const char *p, size_t n) { while (n) { ssize_t w = send(s, p, n, 0); if (w <= 0) return false; p += w; n -= w; } return true; };
        size_t sent = 0;
        if (!wr(head, hn) || !body([&](const char *p, size_t n) { sent += n; return wr(p, n); })) { close(s); return Fail::Connect; }
        if (sent != len) { printf("BODY LENGTH MISMATCH %zu vs %zu\n", sent, len); close(s); return Fail::Connect; }
        std::string all; char buf[65536]; ssize_t r;
        while ((r = recv(s, buf, sizeof buf, 0)) > 0) all.append(buf, r);
        close(s);
        size_t e = all.find("\r\n\r\n"); if (e == std::string::npos) return Fail::Read;
        std::string h = all.substr(0, e); status = atoi(h.c_str() + h.find(' ') + 1);
        if (status != 200 && status != 500) return Fail::Http;
        std::string b = all.substr(e + 4);
        if (h.find("chunked") != std::string::npos) { // decode chunked
            std::string out; size_t i = 0; while (i < b.size()) { size_t le = b.find("\r\n", i); size_t n = strtoul(b.c_str() + i, nullptr, 16); if (!n) break; out += b.substr(le + 2, n); i = le + 2 + n + 2; } b = out;
            sink.begin(0);
        } else sink.begin(b.size());
        for (size_t i = 0; i < b.size(); i += feedChunk) if (!sink.data((const uint8_t *) b.data() + i, std::min(feedChunk, b.size() - i))) return Fail::Answer;
        return Fail::None;
    }
};

// ---- the job pipeline stand-in: the latest job as the firmware would hold it
struct Job { bool valid = false; uint32_t id; bool clean; mining_notify n; std::string c1, c2, en1; uint32_t height; size_t ntx; bool empty; };
static std::mutex jm; static std::condition_variable jcv; static Job latest, latestEmpty; static std::atomic<int> jobsSeen{0};

struct HostHooks : Hooks {
    std::atomic<bool> stop{false};
    bool exitRequested() override { return stop; }
    void nodeAnswered() override {}
    uint64_t nowMs() override { return nowMsHost(); }
    void sleepMs(uint32_t ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
    void job(const Work &w, uint32_t id, bool clean, double nd, uint32_t fetchMs) override {
        // == StratumManager::gbtJob ==
        Job j; j.valid = true; j.id = id; j.clean = clean; memset(&j.n, 0, sizeof j.n);
        w.prevHashStratum(j.n._prev_block_hash);
        j.c1 = w.coinb1Hex(); j.c2 = w.coinb2Hex(); j.en1 = toHex(w.extranonce1.data(), w.extranonce1.size());
        j.n.n_merkle_branches = w.branches.size();
        for (size_t i = 0; i < w.branches.size(); i++) memcpy(j.n._merkle_branches[i], w.branches[i].data(), 32);
        j.n.version = w.tpl->version; j.n.target = w.tpl->bits; j.n.ntime = w.tpl->curtime;
        j.height = w.tpl->height; j.ntx = w.tpl->txCount(); j.empty = fetchMs == 0;
        { std::lock_guard<std::mutex> g(jm); latest = j; if (j.empty) latestEmpty = j; jobsSeen++; }
        jcv.notify_all();
    }
    void log(int level, const char *fmt, ...) override { va_list ap; va_start(ap, fmt); printf("  [%s] ", level == 0 ? "E" : level == 1 ? "W" : "I"); vprintf(fmt, ap); printf("\n"); va_end(ap); }
};

int main(int argc, char **argv)
{
    // argv: ip port miner_cred admin_cred payout_address [mode]
    setvbuf(stdout, NULL, _IOLBF, 0);
    const char *ip = argv[1]; int port = atoi(argv[2]); std::string cred = argv[3]; std::string addr = argv[5];
    std::string mode = argc > 6 ? argv[6] : "full";
    SockRpc rpc(ip, port, cred);
    Session sess; std::vector<uint8_t> payout = payoutScript(addr);
    if (payout.empty()) { printf("FAIL payout script for %s\n", addr.c_str()); return 1; }
    sess.reset(payout, {0xaa, 0xbb, 0xcc, 0x00}, "/NerdQX/");
    HostHooks hooks; FailInfo fi;
    std::thread loop([&] { Fail f = run(rpc, hooks, sess, fi); if (f != Fail::None) printf("  loop ended: %s %s\n", failName(f), fi.message.c_str()); });

    int blocks = mode == "empty" ? 1 : 3, found = 0; uint32_t en2 = 0x01020304;
    int lastId = -1;
    for (int b = 0; b < blocks; b++) {
        Job j;
        { std::unique_lock<std::mutex> g(jm);
          bool ok = jcv.wait_for(g, std::chrono::seconds(60), [&] {
              const Job &c = mode == "empty" ? latestEmpty : latest;
              return c.valid && (int) c.id != lastId && (mode == "empty" ? c.empty : !c.empty); });
          if (!ok) { printf("FAIL no %s job within 60 s\n", mode == "empty" ? "empty" : "full"); hooks.stop = true; loop.join(); return 1; }
          j = mode == "empty" ? latestEmpty : latest; }
        lastId = j.id;
        // == MiningInfoV1::buildBmJob ==
        char en2s[9]; snprintf(en2s, sizeof en2s, "%08lx", (unsigned long) en2);
        std::string cbtx = j.c1 + j.en1 + en2s + j.c2;
        char root[65]; calculate_merkle_root_hash(cbtx.c_str(), j.n._merkle_branches, (int) j.n.n_merkle_branches, root);
        bm_job bj; memset(&bj, 0, sizeof bj); construct_bm_job(&j.n, root, 0x1fffe000, &bj);
        // version rolling as the ASICs do it, within the mask
        uint32_t version = bj.version | 0x00002000u * (uint32_t) (b + 1);
        double netDiff = networkDifficulty(j.n.target);
        uint32_t nonce = 0; double d = 0;
        for (;; nonce++) { d = test_nonce_value(&bj, nonce, version); if (d >= netDiff) break; }
        char jid[12]; snprintf(jid, sizeof jid, "%u", j.id);
        std::shared_ptr<Work> work; std::vector<uint8_t> head;
        SubmitResult r = checkShare(sess, jid, en2s, j.n.ntime, nonce, version, work, head);
        if (r.what != Submitted::Accepted) { printf("FAIL share for job %u not a block (what=%d) - header mismatch between firmware and gbt core\n", j.id, (int) r.what); hooks.stop = true; loop.join(); return 1; }
        // the firmware's header hash and gbt's must be the same hash
        double dg; { unsigned char hh[32]; memcpy(hh, r.hash.data(), 32); dg = 26959535291011309493156476344723991336010898738574164086137773096960.0 / le256todouble(hh); }
        if (fabs(dg - d) / d > 1e-9) { printf("FAIL difficulty mismatch firmware %.6g vs gbt %.6g\n", d, dg); return 1; }
        SubmitResult s = submitBlock(rpc, *work, head, r.hash);
        printf("  block at height %u: %zu txs%s, job %u, nonce %u, version %08x -> %s %s\n", j.height, j.ntx, j.empty ? " (EMPTY JOB)" : "", j.id, nonce, version,
               s.what == Submitted::Accepted ? "ACCEPTED" : "NOT ACCEPTED", s.reason.c_str());
        if (s.what != Submitted::Accepted) { hooks.stop = true; loop.join(); return 1; }
        printf("BLOCKHASH %s\n", s.blockHash.c_str());
        found++; en2++;
        if (mode == "full" && b + 1 < blocks) { // let the harness script add transactions for the next template
            printf("WAITING_FOR_TXS\n"); fflush(stdout); char line[16]; if (!fgets(line, sizeof line, stdin)) break; }
    }
    hooks.stop = true; loop.join();
    printf("OK %d blocks accepted\n", found);
    return 0;
}
