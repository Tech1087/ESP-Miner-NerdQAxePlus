#include "gbt_client.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>

#include "ArduinoJson.h"

namespace gbt {

const char *failName(Fail f)
{
    switch (f) {
    case Fail::None: return "none";
    case Fail::Connect: return "no connection";
    case Fail::Http: return "HTTP error";
    case Fail::Read: return "connection broke while reading";
    case Fail::Stale: return "no new block for 2 h";
    case Fail::Answer: return "bad answer";
    case Fail::Memory: return "out of memory";
    }
    return "?";
}

// ---------------------------------------------------------------- session

void Session::reset(const std::vector<uint8_t> &p, const std::vector<uint8_t> &en1, const std::string &t)
{
    std::lock_guard<std::mutex> g(mutex);
    payout = p;
    extranonce1 = en1;
    tag = t.size() > 32 ? t.substr(0, 32) : t;
    works.clear();
    nextId = 1;
    hasTip = false;
    fetched = false;
}

std::shared_ptr<Work> Session::find(uint32_t id)
{
    std::lock_guard<std::mutex> g(mutex);
    for (auto &w : works) {
        if (w.first == id) return w.second;
    }
    return nullptr;
}

std::shared_ptr<Work> Session::newest()
{
    std::lock_guard<std::mutex> g(mutex);
    return works.empty() ? nullptr : works.back().second;
}

// ---------------------------------------------------------------- small calls

namespace {
struct Collect : Sink {
    std::string body;
    bool tooLong = false;
    bool data(const uint8_t *p, size_t n) override
    {
        if (body.size() + n > 64 * 1024) {
            tooLong = true;
            return false;
        }
        body.append((const char *) p, n);
        return true;
    }
};

// One small call; on success `doc` holds the answer and its "result".
Fail call(Rpc &rpc, const std::string &req, JsonDocument &doc, FailInfo &fi)
{
    Collect c;
    int status = 0;
    Fail f = rpc.post(req.size(), [&](const std::function<bool(const char *, size_t)> &put) { return put(req.data(), req.size()); },
                      c, status);
    if (f != Fail::None) {
        fi = FailInfo{f, status, c.tooLong ? "answer too long" : ""};
        return f;
    }
    if (deserializeJson(doc, c.body) != DeserializationError::Ok) {
        fi = FailInfo{Fail::Answer, status, "not JSON"};
        return Fail::Answer;
    }
    if (!doc["error"].isNull()) {
        const char *m = doc["error"]["message"].as<const char *>();
        fi = FailInfo{Fail::Answer, status, m ? m : "error"};
        return Fail::Answer;
    }
    return Fail::None;
}

std::string request(const char *method, const char *params)
{
    std::string r = "{\"jsonrpc\":\"1.0\",\"id\":1,\"method\":\"";
    r += method;
    r += "\",\"params\":";
    r += params;
    r += "}";
    return r;
}
} // namespace

Fail bestBlockHash(Rpc &rpc, Hash &out, FailInfo &fi)
{
    JsonDocument doc;
    Fail f = call(rpc, request("getbestblockhash", "[]"), doc, fi);
    if (f != Fail::None) return f;
    const char *h = doc["result"].as<const char *>();
    if (!h || !hashInternal(h, strlen(h), out)) {
        fi = FailInfo{Fail::Answer, 0, "bestblockhash"};
        return Fail::Answer;
    }
    return Fail::None;
}

Fail waitForNewBlock(Rpc &rpc, const Hash &current, uint32_t timeoutMs, Hash &out, FailInfo &fi)
{
    Hash d = current;
    std::reverse(d.begin(), d.end());
    char params[96];
    snprintf(params, sizeof(params), "[%lu,\"%s\"]", (unsigned long) timeoutMs, toHex(d.data(), 32).c_str());
    JsonDocument doc;
    Fail f = call(rpc, request("waitfornewblock", params), doc, fi);
    if (f != Fail::None) return f;
    const char *h = doc["result"]["hash"].as<const char *>();
    if (!h || !hashInternal(h, strlen(h), out)) {
        fi = FailInfo{Fail::Answer, 0, "hash"};
        return Fail::Answer;
    }
    return Fail::None;
}

Fail nextBlock(Rpc &rpc, uint32_t &height, uint32_t &bits, uint32_t &halving, FailInfo &fi)
{
    JsonDocument doc;
    Fail f = call(rpc, request("getmininginfo", "[]"), doc, fi);
    if (f != Fail::None) return f;
    JsonVariant next = doc["result"]["next"];
    const char *b = next["bits"].as<const char *>();
    if (!next["height"].is<uint32_t>() || !b) {
        fi = FailInfo{Fail::Answer, 0, "next"};
        return Fail::Answer;
    }
    height = next["height"].as<uint32_t>();
    bits = (uint32_t) strtoul(b, nullptr, 16);
    const char *chain = doc["result"]["chain"].as<const char *>();
    halving = (chain && !strcmp(chain, "regtest")) ? 150 : 210000;
    return Fail::None;
}

namespace {
struct TemplateSink : Sink {
    Template &t;
    Parser p;
    explicit TemplateSink(Template &tt) : t(tt), p(tt) {}
    void begin(size_t len) override
    {
        // the decoded transactions are at most half the answer: one buffer, no regrowth
        if (len) t.reserveData(len / 2 + 64);
    }
    bool data(const uint8_t *d, size_t n) override { return p.feed(d, n); }
};
} // namespace

Fail fetchTemplate(Rpc &rpc, Template &t, FailInfo &fi)
{
    static const char req[] = "{\"jsonrpc\":\"1.0\",\"id\":1,\"method\":\"getblocktemplate\",\"params\":[{\"rules\":[\"segwit\"]}]}";
    TemplateSink s(t);
    int status = 0;
    Fail f = rpc.post(sizeof(req) - 1, [&](const std::function<bool(const char *, size_t)> &put) { return put(req, sizeof(req) - 1); },
                      s, status);
    if (f != Fail::None) {
        bool mem = s.p.error() == Parser::Err::Memory;
        fi = FailInfo{mem ? Fail::Memory : f, status, s.p.message()};
        return fi.fail;
    }
    if (!s.p.finish()) {
        fi = FailInfo{s.p.error() == Parser::Err::Memory ? Fail::Memory : Fail::Answer, status, s.p.message()};
        return fi.fail;
    }
    return Fail::None;
}

// ---------------------------------------------------------------- the loop

// Makes `t` the newest work and hands it to the job pipeline (clean when it is on another
// block than the work before).
static bool publish(std::unique_ptr<Template> t, Session &s, Hooks &hooks, uint64_t now, uint32_t fetchMs, uint32_t &idOut,
                    std::shared_ptr<Work> &workOut)
{
    std::vector<uint8_t> payout, en1;
    std::string tag;
    {
        std::lock_guard<std::mutex> g(s.mutex);
        payout = s.payout;
        en1 = s.extranonce1;
        tag = s.tag;
    }
    std::shared_ptr<Work> w = std::make_shared<Work>();
    if (!w->init(std::move(t), payout, (const uint8_t *) tag.data(), tag.size(), en1, EXTRANONCE2_LEN)) return false;
    uint32_t id;
    bool clean;
    {
        std::lock_guard<std::mutex> g(s.mutex);
        const Hash &prev = w->tpl->prevHash;
        clean = !s.hasTip || s.tip != prev;
        id = s.nextId;
        s.nextId = s.nextId + 1 ? s.nextId + 1 : 1;
        s.works.emplace_back(id, w);
        while (s.works.size() > WORKS_KEPT) s.works.pop_front();
        s.hasTip = true;
        s.tip = prev;
        s.fetched = true;
        s.fetchedMs = now;
    }
    hooks.job(*w, id, clean, networkDifficulty(w->tpl->bits), fetchMs);
    idOut = id;
    workOut = w;
    return true;
}

Fail run(Rpc &rpc, Hooks &hooks, Session &s, FailInfo &fi)
{
    bool longPoll = true; // the node tells about a new block at once, else it is asked
    hooks.pollMode(true);
    bool haveTipSince = false;
    Hash tipSince{};
    uint64_t since = 0;

    while (true) {
        if (hooks.exitRequested()) return Fail::None;

        bool known;
        Hash k;
        {
            std::lock_guard<std::mutex> g(s.mutex);
            known = s.hasTip;
            k = s.tip;
        }
        Hash tip;
        Fail f;
        if (known && longPoll) {
            f = waitForNewBlock(rpc, k, WAIT_MS, tip, fi);
            if (f == Fail::Http || (f == Fail::Answer && fi.http == 500) || (f == Fail::Answer && fi.message.find("not found") != std::string::npos)) {
                hooks.log(1, "GBT: no waitfornewblock (%s; needs Bitcoin Core 29+ and the call allowed for the RPC user): asking every %u s",
                          fi.message.c_str(), (unsigned) (POLL_MS / 1000));
                longPoll = false;
                hooks.pollMode(false);
                continue;
            }
            if (f != Fail::None) return f;
        } else {
            f = bestBlockHash(rpc, tip, fi);
            if (f != Fail::None) return f;
        }
        hooks.nodeAnswered();
        uint64_t now = hooks.nowMs();
        if (haveTipSince && tipSince == tip) {
            if (now - since >= STALE_MS) {
                hooks.log(0, "GBT: no new block from the node for %u h: stuck (no peers, a stalled sync?)",
                          (unsigned) (STALE_MS / 3600000));
                fi = FailInfo{Fail::Stale, 0, ""};
                return Fail::Stale;
            }
        } else {
            haveTipSince = true;
            tipSince = tip;
            since = now;
        }

        // a new block: at once an empty job on it, then the full template
        bool newBlock = false;
        uint32_t bVersion = 0, bCurtime = 0;
        uint64_t bFetched = now;
        {
            std::lock_guard<std::mutex> g(s.mutex);
            if (!s.works.empty() && (!s.hasTip || s.tip != tip)) {
                newBlock = true;
                bVersion = s.works.back().second->tpl->version;
                bCurtime = s.works.back().second->tpl->curtime;
                bFetched = s.fetched ? s.fetchedMs : now;
            }
        }
        if (newBlock) {
            uint32_t height, bits, halving;
            FailInfo nfi;
            if (nextBlock(rpc, height, bits, halving, nfi) == Fail::None) {
                uint32_t secs = (uint32_t) ((now - bFetched) / 1000);
                {
                    std::lock_guard<std::mutex> g(s.mutex);
                    s.works.clear(); // the old block's work is stale: free its megabytes first
                }
                uint32_t id;
                std::shared_ptr<Work> w;
                if (publish(emptyTemplate(bVersion, bCurtime + secs, tip, height, bits, halving), s, hooks, now, 0, id, w)) {
                    hooks.log(2, "GBT: empty job %u for height %u until the template is read", (unsigned) id, (unsigned) height);
                } else {
                    hooks.log(0, "GBT: no coinbase for the empty job");
                }
                std::lock_guard<std::mutex> g(s.mutex);
                s.fetched = false; // the full template right after
            } else {
                hooks.log(1, "GBT: no empty job on the new block (getmininginfo: %s; needs Bitcoin Core 29+ and the call allowed)",
                          nfi.message.c_str());
            }
        }

        bool due;
        {
            std::lock_guard<std::mutex> g(s.mutex);
            due = !s.hasTip || s.tip != tip || !s.fetched;
            // room for the new template first: on a new block the old ones are stale, else
            // the empty job stays for late shares
            size_t keep = (s.hasTip && s.tip == tip) ? WORKS_KEPT - 1 : 0;
            if (due) {
                while (s.works.size() > keep) s.works.pop_front();
            }
        }
        if (due) {
            uint64_t started = hooks.nowMs();
            std::unique_ptr<Template> t(new Template());
            f = fetchTemplate(rpc, *t, fi);
            if (f != Fail::None) return f;
            if (hooks.exitRequested()) return Fail::None;
            bool clean;
            {
                std::lock_guard<std::mutex> g(s.mutex);
                clean = !s.hasTip || s.tip != t->prevHash;
            }
            size_t ntx = t->txCount();
            uint32_t height = t->height;
            uint64_t fees = t->fees();
            size_t bytes = t->dataLen();
            uint32_t id;
            std::shared_ptr<Work> w;
            uint32_t fetchMs = (uint32_t) (hooks.nowMs() - started);
            if (!publish(std::move(t), s, hooks, now, fetchMs ? fetchMs : 1, id, w)) {
                hooks.log(0, "GBT: no coinbase for the template (payout script or tag too long, or out of memory)");
                fi = FailInfo{Fail::Answer, 0, "coinbase"};
                return Fail::Answer;
            }
            hooks.log(2, "GBT: template for height %u with %u transactions (%u kB, fees %llu sat) in %llu ms, job %u%s",
                      (unsigned) height, (unsigned) ntx, (unsigned) (bytes / 1024), (unsigned long long) fees,
                      (unsigned long long) (hooks.nowMs() - started), (unsigned) id, clean ? " (new block)" : "");
        }
        if (longPoll) continue;
        // in steps, so a stop is not kept waiting
        for (uint32_t slept = 0; slept < POLL_MS; slept += 100) {
            if (hooks.exitRequested()) return Fail::None;
            hooks.sleepMs(100);
        }
    }
}

// ---------------------------------------------------------------- shares and blocks

SubmitResult checkShare(Session &s, const char *jobId, const char *en2Hex, uint32_t ntime, uint32_t nonce, uint32_t version,
                        std::shared_ptr<Work> &work, std::vector<uint8_t> &head)
{
    SubmitResult r;
    char *end = nullptr;
    unsigned long id = jobId ? strtoul(jobId, &end, 10) : 0;
    if (!jobId || !end || *end) return r; // Unknown
    work = s.find((uint32_t) id);
    if (!work) return r;
    bool isBlock = false;
    if (!work->solve(en2Hex, ntime, nonce, version, r.hash, isBlock, head)) return r;
    Hash d = r.hash;
    std::reverse(d.begin(), d.end());
    r.blockHash = toHex(d.data(), 32);
    r.what = isBlock ? Submitted::Accepted : Submitted::NoBlock; // Accepted = "is a block", until submitted
    return r;
}

SubmitResult submitBlock(Rpc &rpc, const Work &work, const std::vector<uint8_t> &head, const Hash &hash)
{
    SubmitResult r;
    r.hash = hash;
    Hash d = hash;
    std::reverse(d.begin(), d.end());
    r.blockHash = toHex(d.data(), 32);

    static const char pre[] = "{\"jsonrpc\":\"1.0\",\"id\":1,\"method\":\"submitblock\",\"params\":[\"";
    static const char post[] = "\"]}";
    size_t len = (sizeof(pre) - 1) + 2 * work.blockLen(head) + (sizeof(post) - 1);
    Collect c;
    int status = 0;
    Fail f = rpc.post(
        len,
        [&](const std::function<bool(const char *, size_t)> &put) {
            if (!put(pre, sizeof(pre) - 1)) return false;
            if (!work.writeBlockHex(head, put)) return false;
            return put(post, sizeof(post) - 1);
        },
        c, status);
    if (f != Fail::None) {
        r.what = Submitted::Error;
        r.reason = failName(f);
        return r;
    }
    JsonDocument doc;
    if (deserializeJson(doc, c.body) != DeserializationError::Ok) {
        r.what = Submitted::Error;
        r.reason = "not JSON";
        return r;
    }
    if (!doc["error"].isNull()) {
        const char *m = doc["error"]["message"].as<const char *>();
        r.what = Submitted::Error;
        r.reason = m ? m : "error";
        return r;
    }
    // null result: the node took the block; a string: its reason (e.g. "duplicate", "inconclusive")
    if (doc["result"].isNull()) {
        r.what = Submitted::Accepted;
    } else {
        const char *m = doc["result"].as<const char *>();
        r.what = Submitted::Rejected;
        r.reason = m ? m : "rejected";
    }
    return r;
}

} // namespace gbt
