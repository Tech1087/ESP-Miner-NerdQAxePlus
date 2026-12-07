#pragma once
// The "pool" for solo mining against a Bitcoin Core node: JSON-RPC over HTTP to the node,
// no Stratum server in between. Port of nerd-os-rs 2.0.0-test.1 pool/gbt_client.rs.
//
// The loop waits for a new block with `waitfornewblock` (or, on older nodes, asks for the
// best block hash every POLL_MS); on a new block it hands an empty job to the job
// pipeline at once, then reads the template (streamed, gbt_core Parser) and hands it on.
// One template per block: no refresh for newer transactions, so only one full template is
// in memory (a mainnet one takes megabytes and seconds to read). A share that meets the
// network target becomes a block for `submitblock`.
//
// Pool settings: host and port of the node's RPC, the payout address as the user (a
// `.worker` suffix is ignored), `rpcuser:rpcpassword` as the password.
//
// Portable (no ESP-IDF): the HTTP transport and the pool-manager side come in through Rpc
// and Hooks, so the same loop is tested on a host against a real bitcoind.

#include <stdint.h>

#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "gbt_core.h"

namespace gbt {

static constexpr uint32_t POLL_MS = 2000;   // best block hash interval without waitfornewblock
static constexpr uint32_t WAIT_MS = 1000;   // waitfornewblock timeout (a stop is not kept waiting)
static constexpr uint64_t STALE_MS = 2ULL * 3600 * 1000; // no new block this long: node stuck
static constexpr size_t EXTRANONCE2_LEN = 4;
static constexpr size_t WORKS_KEPT = 2;     // the works of a block: its empty job and its template
// the coinbase tag after the height: "/<board model>/" (Session::tag), at most 32 bytes

enum class Fail : uint8_t { None, Connect, Http, Read, Stale, Answer, Memory };
const char *failName(Fail f);

// The body of a request, written in pieces; `put` returns false when the write failed.
using BodyWriter = std::function<bool(const std::function<bool(const char *, size_t)> &put)>;

struct Sink {
    virtual ~Sink() = default;
    virtual void begin(size_t contentLength) { (void) contentLength; } // 0 = unknown
    virtual bool data(const uint8_t *p, size_t n) = 0;
};

class Rpc {
  public:
    virtual ~Rpc() = default;
    // POST a JSON-RPC body of `len` bytes; the answer arrives in pieces in `sink`.
    // The node answers RPC errors with HTTP 500 and a JSON body (accepted here).
    virtual Fail post(size_t len, const BodyWriter &body, Sink &sink, int &httpStatus) = 0;
};

class Hooks {
  public:
    virtual ~Hooks() = default;
    virtual bool exitRequested() = 0;   // stop, reconnect, shutdown, settings change
    virtual void nodeAnswered() = 0;    // the watchdog's sign of life
    virtual uint64_t nowMs() = 0;
    virtual void sleepMs(uint32_t ms) = 0;
    // a new job for the pipeline; `clean` on a new block; networkDiff of the template;
    // fetchMs: how long the template took to read (0 for the empty job)
    virtual void job(const Work &w, uint32_t jobId, bool clean, double networkDiff, uint32_t fetchMs) = 0;
    // waitfornewblock (true) or polling getbestblockhash (false)
    virtual void pollMode(bool longPoll) { (void) longPoll; }
    virtual void log(int level, const char *fmt, ...) = 0; // 0 error, 1 warn, 2 info
};

// One connection's state: the payout, the extranonce1 and the recent works by job ID (a
// share may arrive for an older one).
struct Session {
    std::mutex mutex;
    std::vector<uint8_t> payout;
    std::vector<uint8_t> extranonce1;
    std::string tag = "/NerdQX/";
    std::deque<std::pair<uint32_t, std::shared_ptr<Work>>> works;
    uint32_t nextId = 1;
    bool hasTip = false;
    Hash tip{};
    bool fetched = false;
    uint64_t fetchedMs = 0;

    void reset(const std::vector<uint8_t> &payoutScript, const std::vector<uint8_t> &en1, const std::string &tag);
    std::shared_ptr<Work> find(uint32_t jobId);
    std::shared_ptr<Work> newest();
};

// What the last error was (for the log and the UI)
struct FailInfo {
    Fail fail = Fail::None;
    int http = 0;
    std::string message;
};

// small RPC calls
Fail bestBlockHash(Rpc &rpc, Hash &out, FailInfo &fi);
Fail waitForNewBlock(Rpc &rpc, const Hash &current, uint32_t timeoutMs, Hash &out, FailInfo &fi);
Fail nextBlock(Rpc &rpc, uint32_t &height, uint32_t &bits, uint32_t &halving, FailInfo &fi);
// the full template, read as it arrives
Fail fetchTemplate(Rpc &rpc, Template &t, FailInfo &fi);

// The loop of a connection; returns why it ended (Fail::None: exit requested).
Fail run(Rpc &rpc, Hooks &hooks, Session &session, FailInfo &fi);

// What became of a share.
enum class Submitted : uint8_t { NoBlock, Accepted, Rejected, Unknown, Error };
struct SubmitResult {
    Submitted what = Submitted::Unknown;
    std::string blockHash; // display order hex, when it was a block
    std::string reason;    // the node's reason for a rejected block, or the error
    Hash hash{};           // header hash (internal order)
};

// A share of `jobId`. Cheap unless the share is a block: then the block is streamed to
// the node with submitblock (seconds on mainnet; run it off the ASIC result task).
SubmitResult checkShare(Session &s, const char *jobId, const char *extranonce2Hex, uint32_t ntime, uint32_t nonce,
                        uint32_t version, std::shared_ptr<Work> &work, std::vector<uint8_t> &head);
SubmitResult submitBlock(Rpc &rpc, const Work &work, const std::vector<uint8_t> &head, const Hash &hash);

} // namespace gbt
