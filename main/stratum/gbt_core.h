#pragma once
// Solo mining against a Bitcoin Core node with getblocktemplate (BIP 22/23), no pool.
// Port of nerd-os-rs 2.0.0-test.1 (pool/gbt.rs, gbt_parse.rs and the pure parts of
// gbt_client.rs) to C++. Plain C++17 without ESP-IDF, so it is tested on a host.
//
// The template becomes the parts of a Stratum mining.notify (coinbase split around the
// extranonces, merkle branches), so the job pipeline stays the same; a solved header
// becomes the block for submitblock.
//
// Byte orders: getblocktemplate gives hashes (previousblockhash, txid) in the reversed
// display order; here and in the header they are in the internal order (as hashed).
//
// Memory: a mainnet template is 2-4 MB of JSON, ~2 MB of transactions once decoded. The
// transaction bytes, the txid table and the merkle working set live in large buffers from
// gbt_alloc() (PSRAM on the ESP32: plain malloc there is internal RAM only), never in
// small per-transaction allocations.

#include <stddef.h>
#include <stdint.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace gbt {

using Hash = std::array<uint8_t, 32>;

// ---- memory for the big buffers (PSRAM on the ESP32) ----
void *alloc(size_t n);
void *realloc_(void *p, size_t n);
void free_(void *p);

// ---- hashing and encoding ----
void sha256(const uint8_t *data, size_t len, uint8_t out[32]);
void sha256d(const uint8_t *data, size_t len, uint8_t out[32]);
std::string toHex(const uint8_t *b, size_t n);
bool fromHex(const char *s, size_t n, std::vector<uint8_t> &out);
// a display-order hash (64 hex digits) in internal order
bool hashInternal(const char *s, size_t n, Hash &out);
std::string basicAuth(const std::string &credentials); // "Basic <base64>"

// ---- payout ----
// The output script for a payout address: SegWit v0/v1+ (bc1, tb1, bcrt1), P2PKH and P2SH
// for mainnet and testnet. The Base58Check / bech32(m) checksum is verified: a typo must
// not send a block reward to a script nobody owns. Empty on failure.
std::vector<uint8_t> payoutScript(const std::string &address);
// "address" or "address.worker" -> "address"
std::string payoutAddress(const std::string &user);

// ---- the template ----
struct TxRec {
    Hash txid;     // internal order
    uint32_t off;  // into Template::data
    uint32_t len;
};

class Template {
  public:
    uint32_t version = 0;
    Hash prevHash{};      // internal order
    uint32_t bits = 0;
    uint32_t curtime = 0;
    uint32_t height = 0;
    uint64_t coinbaseValue = 0;     // subsidy plus fees (sat)
    bool hasCommitment = false;     // default_witness_commitment (BIP 141)
    std::vector<uint8_t> commitment;

    Template() = default;
    ~Template();
    Template(const Template &) = delete;
    Template &operator=(const Template &) = delete;

    size_t txCount() const { return m_n; }
    const TxRec &tx(size_t i) const { return m_recs[i]; }
    const uint8_t *data() const { return m_data; }
    size_t dataLen() const { return m_dataLen; }
    size_t bytesHeld() const { return m_dataCap + m_cap * sizeof(TxRec); }
    uint64_t fees() const; // coinbaseValue - subsidy at this height (mainnet halvings)

    // building (parser, tests)
    bool reserveData(size_t n);       // capacity for the decoded transaction bytes
    bool pushByte(uint8_t b);
    bool beginTx();                   // a new transaction record at the current data end
    void setTxid(const Hash &h);
    void endTx();
    bool addTx(const Hash &txid, const uint8_t *bytes, size_t n); // tests, empty jobs

  private:
    TxRec *m_recs = nullptr;
    size_t m_n = 0, m_cap = 0;
    uint8_t *m_data = nullptr;
    size_t m_dataLen = 0, m_dataCap = 0;
    bool m_open = false;
};

// BIP 34 height push, serialized as Bitcoin Core's CScript() << height
std::vector<uint8_t> heightPush(uint32_t height);
void varint(uint64_t n, std::vector<uint8_t> &out);

// The coinbase split around the extranonces, as in mining.notify:
// prefix | extranonce | suffix is the transaction without witness (txid, merkle root).
struct Coinbase {
    std::vector<uint8_t> prefix, suffix;
    size_t extranonceLen = 0;
    // false: the scriptSig would exceed 100 bytes (consensus)
    bool build(const Template &t, const std::vector<uint8_t> &payout, const uint8_t *tag, size_t tagLen,
               size_t extranonceLen);
    std::vector<uint8_t> tx(const uint8_t *extranonce) const;
    std::vector<uint8_t> txWithWitness(const uint8_t *extranonce) const;
};

// merkle branches of the coinbase (position 0) over the template's txids, in the order
// mining.notify gives them (internal order)
bool merkleBranches(const Template &t, std::vector<Hash> &out);
Hash merkleRoot(const std::vector<uint8_t> &coinbaseTx, const std::vector<Hash> &branches);

void header(const Template &t, const Hash &merkleRoot, uint32_t version, uint32_t ntime, uint32_t nonce,
            uint8_t out[80]);
// the target of bits as a little-endian 256-bit number
Hash target(uint32_t bits);
bool meetsTarget(const Hash &hash, const Hash &target);
double networkDifficulty(uint32_t bits);
uint64_t subsidy(uint32_t height, uint32_t halvingInterval = 210000);

// A template made ready for mining: its coinbase (extranonce1 plus the miner's
// extranonce2) and merkle branches.
class Work {
  public:
    std::unique_ptr<Template> tpl;
    Coinbase coinbase;
    std::vector<Hash> branches;
    std::vector<uint8_t> extranonce1;

    // false: no coinbase (scriptSig too long) or out of memory
    bool init(std::unique_ptr<Template> t, const std::vector<uint8_t> &payout, const uint8_t *tag, size_t tagLen,
              const std::vector<uint8_t> &en1, size_t extranonce2Len);

    // The share as a block: its header hash (internal order); *isBlock when it meets the
    // network target, then `head` holds header + tx count + coinbase (the transactions
    // follow from the template). false: the share fields don't fit this work.
    bool solve(const char *extranonce2Hex, uint32_t ntime, uint32_t nonce, uint32_t version, Hash &hash,
               bool &isBlock, std::vector<uint8_t> &head) const;

    // The block (head + transactions) as hex in pieces of at most 4 KB, never held whole
    // (a mainnet block is 3-4 MB as hex). Returns false when `out` returns false.
    template <typename F> bool writeBlockHex(const std::vector<uint8_t> &head, F out) const;
    size_t blockLen(const std::vector<uint8_t> &head) const { return head.size() + tpl->dataLen(); }

    // mining.notify parts for the V1 job builder
    std::string coinb1Hex() const; // prefix (extranonce1 is set separately)
    std::string coinb2Hex() const;
    void prevHashStratum(uint8_t out[32]) const; // the bytes mining.notify's prevhash hex decodes to
};

// ---- streaming reader for the getblocktemplate answer ----
// Kept: result.{version, previousblockhash, bits, curtime, height, coinbasevalue,
// default_witness_commitment}, result.transactions[].{txid, data} and error.message.
// Everything else is skipped at any depth; transaction hex is decoded on the fly.
class Parser {
  public:
    enum class Err : uint8_t { None, Syntax, Rpc, Field, Memory };

    explicit Parser(Template &t) : m_tpl(t) {}
    bool feed(const uint8_t *chunk, size_t n);
    bool finish();
    Err error() const { return m_err; }
    const std::string &message() const { return m_msg; } // what failed, or the node's error message

  private:
    enum class Place : uint8_t { Root, Result, Txs, Tx, ErrorObj, Other };
    enum class Field : uint8_t {
        None, Version, PrevHash, Bits, Curtime, Height, CoinbaseValue, Commitment, Txid, Data,
        ErrorMessage, ResultSlot, ErrorSlot, TxsSlot
    };
    enum class State : uint8_t { Value, Key, Colon, After, KeyStr, KeyStrEsc, Str, StrEsc, Scalar, Done };
    struct Frame {
        Place place;
        bool object;
    };

    Template &m_tpl;
    std::vector<Frame> m_stack;
    State m_state = State::Value;
    Field m_field = Field::None;
    std::string m_buf;
    int m_nibble = -1;
    bool m_rpcError = false;
    std::string m_errorMessage;
    uint8_t m_have = 0;
    uint8_t m_txHave = 0;
    Err m_err = Err::None;
    std::string m_msg;

    Place place() const { return m_stack.empty() ? Place::Root : m_stack.back().place; }
    Field member(const std::string &key) const;
    bool open(bool object);
    bool close(bool object);
    bool stringDone();
    bool scalarDone();
    bool byte(uint8_t c);
    bool strRun(const uint8_t *run, size_t n);
    bool pushStr(uint8_t c);
    bool pushShort(uint8_t c);
    bool fail(Err e, const char *what);
};

// ---- template helpers of the client ----
// a template without transactions on the new tip: mined while the full template is read
// (seconds for a mainnet one), as pools do
std::unique_ptr<Template> emptyTemplate(uint32_t version, uint32_t curtime, const Hash &tip, uint32_t height,
                                        uint32_t bits, uint32_t halvingInterval);

// ---- implementation of the template member ----
template <typename F> bool Work::writeBlockHex(const std::vector<uint8_t> &head, F out) const
{
    static const char HEX[] = "0123456789abcdef";
    char buf[4096];
    size_t n = 0;
    auto put = [&](const uint8_t *p, size_t len) -> bool {
        for (size_t i = 0; i < len; i++) {
            if (n + 2 > sizeof(buf)) {
                if (!out(buf, n)) return false;
                n = 0;
            }
            buf[n++] = HEX[p[i] >> 4];
            buf[n++] = HEX[p[i] & 15];
        }
        return true;
    };
    if (!put(head.data(), head.size())) return false;
    if (!put(tpl->data(), tpl->dataLen())) return false; // the transactions, in template order
    return n == 0 || out(buf, n);
}

} // namespace gbt
