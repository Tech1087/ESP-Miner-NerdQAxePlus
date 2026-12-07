// Host tests for gbt_core / gbt_client: the nerd-os-rs test vectors, ported, plus more.
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include "gbt_core.h"
#include "gbt_client.h"
using namespace gbt;
static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
static std::vector<uint8_t> V(std::initializer_list<int> l) { std::vector<uint8_t> v; for (int x : l) v.push_back((uint8_t) x); return v; }
static Hash sd(const std::vector<uint8_t> &b) { Hash h; sha256d(b.data(), b.size(), h.data()); return h; }

static const char *ANSWER = R"({"result":{"capabilities":["proposal"],"version":536870912,"rules":["csv","!segwit","taproot"],"vbavailable":{},"vbrequired":0,"previousblockhash":"0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206","transactions":[{"data":"0200000001aa","txid":"1111111111111111111111111111111111111111111111111111111111111111","hash":"2222222222222222222222222222222222222222222222222222222222222222","depends":[],"fee":1000,"sigops":4,"weight":561},{"data":"02000000","txid":"3333333333333333333333333333333333333333333333333333333333333333","hash":"4444444444444444444444444444444444444444444444444444444444444444","depends":[1],"fee":-5,"sigops":1,"weight":400}],"coinbaseaux":{"flags":""},"coinbasevalue":5000002302,"longpollid":"0f91x","target":"7fffff0000000000000000000000000000000000000000000000000000000000","mintime":1296688603,"mutable":["time","transactions","prevblock"],"noncerange":"00000000ffffffff","sigoplimit":80000,"sizelimit":4000000,"weightlimit":4000000,"curtime":1733150000,"bits":"207fffff","height":137,"default_witness_commitment":"6a24aa21a9ed0000000000000000000000000000000000000000000000000000000000000000"},"error":null,"id":1})";

static bool parseIn(const std::string &text, size_t chunk, Template &t, Parser::Err &err, std::string &msg)
{
    Parser p(t);
    for (size_t i = 0; i < text.size(); i += chunk) {
        if (!p.feed((const uint8_t *) text.data() + i, std::min(chunk, text.size() - i))) { err = p.error(); msg = p.message(); return false; }
    }
    bool ok = p.finish(); err = p.error(); msg = p.message(); return ok;
}

int main()
{
    // sha256 known answers
    { uint8_t h[32]; sha256((const uint8_t *) "abc", 3, h);
      CHECK(toHex(h, 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
      std::string m(1000, 'a'); sha256((const uint8_t *) m.data(), m.size(), h);
      CHECK(toHex(h, 32) == "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"); }
    // height push like Bitcoin Core
    CHECK(heightPush(0) == V({0x00})); CHECK(heightPush(1) == V({0x51})); CHECK(heightPush(16) == V({0x60}));
    CHECK(heightPush(17) == V({0x01, 0x11})); CHECK(heightPush(127) == V({0x01, 0x7f}));
    CHECK(heightPush(128) == V({0x02, 0x80, 0x00})); CHECK(heightPush(255) == V({0x02, 0xff, 0x00}));
    CHECK(heightPush(256) == V({0x02, 0x00, 0x01})); CHECK(heightPush(925000) == V({0x03, 0x48, 0x1d, 0x0e}));
    // merkle branches give the full root, 0..40 transactions
    for (int n = 0; n <= 40; n++) {
        Template t; Hash cb = sd(V({'c','b'}));
        std::vector<Hash> level{cb};
        for (int i = 0; i < n; i++) { Hash id = sd(V({i})); t.addTx(id, nullptr, 0); level.push_back(id); }
        while (level.size() > 1) {
            if (level.size() % 2) level.push_back(level.back());
            std::vector<Hash> nx;
            for (size_t i = 0; i < level.size(); i += 2) { uint8_t p[64]; memcpy(p, level[i].data(), 32); memcpy(p + 32, level[i+1].data(), 32); Hash h; sha256d(p, 64, h.data()); nx.push_back(h); }
            level = nx;
        }
        std::vector<Hash> br; CHECK(merkleBranches(t, br));
        Hash r = cb; for (auto &b : br) { uint8_t p[64]; memcpy(p, r.data(), 32); memcpy(p + 32, b.data(), 32); sha256d(p, 64, r.data()); }
        if (r != level[0]) { printf("  merkle n=%d\n", n); }
        CHECK(r == level[0]);
    }
    // payout scripts: BIP 173/350 vectors, P2PKH/P2SH, refusals
    { auto s = payoutScript("bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4"); CHECK(s.size() == 22 && s[0] == 0x00 && s[1] == 0x14);
      CHECK(toHex(s.data(), s.size()) == "0014751e76e8199196d454941c45d1b3a323f1433bd6"); }
    { auto s = payoutScript("tb1qrp33g0q5c5txsp9arysrx4k6zdkfs4nce4xj0gdcccefvpysxf3q0sl5k7"); CHECK(s.size() == 34 && s[0] == 0x00 && s[1] == 0x20); }
    { auto s = payoutScript("bc1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqzk5jj0"); CHECK(s.size() == 34 && s[0] == 0x51 && s[1] == 0x20); }
    CHECK(payoutScript("bcrt1qfqpfh2ezuuv9ak5qjp6tepxavlem77xszsj5zs").size() == 22);
    { auto s = payoutScript("1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa"); CHECK(s.size() == 25 && s[0] == 0x76 && s[1] == 0xa9 && s[2] == 0x14);
      CHECK(toHex(s.data(), s.size()) == "76a91462e907b15cbf27d5425399ebf6f0fb50ebb88f1888ac"); }
    { auto s = payoutScript("3J98t1WpEZ73CNmQviecrnyiWrnqRhWNLy"); CHECK(s.size() == 23 && s[0] == 0xa9 && s[1] == 0x14); }
    CHECK(payoutScript("1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNb").empty());
    CHECK(payoutScript("ltc1qw508d6qejxtdg4c5ksdxwrs8wq3r96w4zyv8a6").empty());
    CHECK(payoutScript("").empty());
    CHECK(payoutScript("bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t5").empty()); // checksum
    { auto s = payoutScript("bc1zw508d6qejxtdg4y5r3zarvaryvaxxpcs"); CHECK(toHex(s.data(), s.size()) == "5210751e76e8199196d454941c45d1b3a323"); } // BIP350 v2 vector
    CHECK(payoutScript("bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kemeawh").empty());  // v0 with bech32m: refused (BIP350)
    // P2WSH (BIP173 mainnet example)
    { auto s = payoutScript("bc1qrp33g0q5c5txsp9arysrx4k6zdkfs4nce4xj0gdcccefvpysxf3qccfmv3"); CHECK(s.size() == 34 && s[0] == 0 && s[1] == 0x20); }
    CHECK(payoutAddress("bc1qabc.NerdQx") == "bc1qabc");
    // target of bits, difficulty
    { Hash t = target(0x207fffff); CHECK(t[29] == 0xff && t[30] == 0xff && t[31] == 0x7f); bool z = true; for (int i = 0; i < 29; i++) z &= t[i] == 0; CHECK(z);
      Hash d1 = target(0x1d00ffff); CHECK(d1[26] == 0xff && d1[27] == 0xff && d1[28] == 0x00);
      CHECK(networkDifficulty(0x1d00ffff) == 1.0);
      double nd = networkDifficulty(0x17021673); CHECK(nd > 1.34e14 && nd < 1.36e14); } // 134.82 T from his dashboard
    // coinbase parts and witness form
    { Template t; t.height = 2; t.coinbaseValue = 5000000000ULL; t.hasCommitment = true; t.commitment = V({0x6a, 0x01, 0xaa});
      Coinbase cb; CHECK(cb.build(t, V({0x51}), (const uint8_t *) "nerd", 4, 8));
      uint8_t en[8]; memset(en, 0x11, 8);
      auto tx = cb.tx(en); CHECK(tx[41] == 1 + 5 + 8);
      CHECK(std::vector<uint8_t>(tx.begin() + 42, tx.begin() + 48) == V({0x52, 4, 'n', 'e', 'r', 'd'}));
      auto w = cb.txWithWitness(en); CHECK(w[4] == 0 && w[5] == 1); CHECK(w.size() == tx.size() + 2 + 2 + 32);
      CHECK(std::equal(w.end() - 4, w.end(), tx.end() - 4));
      uint8_t big[75] = {0}; Coinbase c2; CHECK(!c2.build(t, V({0x51}), big, 75, 32)); }
    // the parser: same result in any chunking
    { Template want; Parser::Err e; std::string m;
      CHECK(parseIn(ANSWER, strlen(ANSWER), want, e, m));
      CHECK(want.txCount() == 2); CHECK(want.coinbaseValue == 5000002302ULL); CHECK(want.height == 137); CHECK(want.bits == 0x207fffff);
      CHECK(want.version == 536870912u); CHECK(want.curtime == 1733150000u); CHECK(want.hasCommitment && want.commitment.size() == 38);
      CHECK(want.tx(0).len == 6 && want.data()[want.tx(0).off + 5] == 0xaa); CHECK(want.tx(1).len == 4);
      CHECK(want.tx(0).txid[0] == 0x11 && want.tx(1).txid[31] == 0x33);
      CHECK(want.prevHash[31] == 0x0f && want.prevHash[0] == 0x06);
      for (size_t ch : {1, 2, 3, 7, 64, 1000}) {
          Template t; bool ok = parseIn(ANSWER, ch, t, e, m);
          CHECK(ok && t.txCount() == 2 && t.dataLen() == want.dataLen() && !memcmp(t.data(), want.data(), t.dataLen()) && t.prevHash == want.prevHash && t.tx(1).txid == want.tx(1).txid);
      } }
    // RPC errors and broken answers
    { Template t; Parser::Err e; std::string m;
      CHECK(!parseIn(R"({"result":null,"error":{"code":-9,"message":"Bitcoin Core is in initial sync and waiting for blocks..."},"id":1})", 5, t, e, m));
      CHECK(e == Parser::Err::Rpc && m == "Bitcoin Core is in initial sync and waiting for blocks...");
      Template t2; CHECK(!parseIn(std::string(ANSWER).substr(0, 500), 64, t2, e, m)); CHECK(e == Parser::Err::Syntax);
      std::string bad(ANSWER); bad.replace(bad.find("0200000001aa"), 12, "0200000001ax");
      Template t3; CHECK(!parseIn(bad, 9, t3, e, m)); CHECK(e == Parser::Err::Field && m == "data");
      std::string nh(ANSWER); nh.erase(nh.find("\"height\":137,"), 13);
      Template t4; CHECK(!parseIn(nh, 9, t4, e, m)); CHECK(e == Parser::Err::Field && m == "template"); }
    // basic auth
    CHECK(basicAuth("user:pass") == "Basic dXNlcjpwYXNz"); CHECK(basicAuth("ab") == "Basic YWI=");
    // stratum prevhash: word-swapped internal order (matches a real notify from the logs:
    // block 976,385's hash as the V1 pool sent it)
    { Work w; std::unique_ptr<Template> t(new Template()); 
      hashInternal("0000000000000000000173d451c188082f817c623a1aa95cdfb54defab567b19", 64, t->prevHash);
      w.tpl = std::move(t); uint8_t out[32]; w.prevHashStratum(out);
      CHECK(toHex(out, 32) == "ab567b19dfb54def3a1aa95c2f817c6251c18808000173d40000000000000000"); }
    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails != 0;
}
