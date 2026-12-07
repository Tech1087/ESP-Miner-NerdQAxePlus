#pragma once
// Snapshot of everything the LCD console shows. Filled by DisplayDriver from the firmware
// (same sources as /api/v2/dashboard) and consumed by ConsoleUi, which only needs LVGL.
// Plain data, so the screens can also be rendered on a host for layout checks.

#include <stdint.h>

struct ConsoleAsic {
    float ghs = 0;          // GH/s now (nonce counter)
    float ghsExpected = 0;  // GH/s this chip's clock should give
    float freq = 0;         // MHz
    float trim = 0;         // MHz vs the tuner's base clock
    float errPct = -1;      // hardware-error share in %, < 0 = unknown
    float vsPeersPct = 0;   // 10-min hashrate vs the other chips, %
    bool vsPeersValid = false;
    uint32_t shares = 0;
    float temp = 0;         // °C, 0 = no per-chip sensor
    uint8_t health = 0;     // 0 ok, 1 drift, 2 check
    float sharesDevPct = 0; // share count vs the split the clocks should give, %
    float sharesZ = 0;      // the same in standard deviations (colours the value)
    bool sharesZValid = false;
};

// a pool that mines from your own Bitcoin Core node (getblocktemplate)
struct ConsoleGbt {
    bool on = false;
    bool longPoll = false;          // waitfornewblock, else polling the best block hash
    bool emptyJob = false;          // mining the empty job while the template is read
    uint32_t height = 0, txCount = 0, templateKb = 0, fetchMs = 0;
    uint64_t fees = 0, reward = 0;  // sat
    int32_t templateAgeS = -1, nodeAgeS = -1;
    uint32_t submitted = 0, accepted = 0;
    char lastError[48] = "";
};

// one pool in dual-pool mode (both mine at once, each gets its split of the hashrate)
struct ConsolePool {
    bool connected = false;
    char host[48] = "";
    int port = 0;
    int split = 0;              // % of the hashrate this pool gets right now
    uint32_t diff = 0;
    uint64_t accepted = 0, rejected = 0;
    float pingMs = 0;           // ICMP round trip, 0 = none yet
    float pingLossPct = 0;
    float responseMs = 0;       // mining.submit -> result, 0 = none yet
    double best = 0;            // best share this session on this pool's jobs
    ConsoleGbt gbt;
};

// auto-tuner page
struct ConsoleTuner {
    static constexpr int MAX_EVENTS = 6;
    bool enabled = false;
    bool autoDisabled = false;  // turned itself off after repeated emergencies
    uint8_t mode = 0;           // 0 max hashrate, 1 efficiency
    char state[16] = "";
    int phaseLeftSec = 0;
    float base = 0;             // MHz running base clock
    int mv = 0, mvMeasured = 0;
    bool goodValid = false;     // last proven point
    float goodBase = 0;
    int goodMv = 0;
    char blocker[48] = "";
    float wFan = 0, wPin = 0, wTemp = 0; // last measurement window
    uint16_t freqMin = 0, freqMax = 0, voltMin = 0, voltMax = 0;
    uint8_t fanCap = 0, tempLimit = 0;
    uint16_t powerCap = 0;
    int eventCount = 0;
    struct Event {
        uint32_t agoSec = 0;
        char text[80] = "";
    } ev[MAX_EVENTS];           // newest first
};

struct ConsoleData {
    static constexpr int MAX_ASICS = 8;

    // status
    uint32_t uptimeSec = 0;
    bool shutdown = false;

    // pool (the one shown: active pool, or alternating in dual-pool mode)
    bool poolConnected = false;
    char poolHost[64] = "";
    int poolPort = 0;
    char worker[40] = "";
    int poolIndex = 0;          // 0 primary, 1 fallback / second pool
    bool dualPool = false;
    uint32_t poolDiff = 0;
    uint64_t accepted = 0, rejected = 0;
    double bestSession = 0, bestAll = 0;
    uint32_t blocksSession = 0, blocksTotal = 0;
    float responseMs = 0;       // mining.submit -> result, average
    float pingMs = 0;           // ICMP round trip to the pool shown
    float pingLossPct = 0;
    int32_t lastShareAgeSec = -1;
    ConsolePool pool[2];        // dual-pool mode: both pools
    ConsoleGbt gbt;             // the pool shown, when it is a Bitcoin Core node
    bool chainMismatch = false; // a pool's work isn't for Bitcoin mainnet (chain check)

    // hashrate, GH/s
    float hrNow = 0, hr10m = 0, hrExpected = 0;
    bool hr10mWarming = false;  // window not yet covered: hr10m is a shorter average

    // power & cooling
    float pin = 0, pinMax = 0;
    float vin = 0, vinMin = 0, vinMax = 0;
    float iin = 0, iinMax = 0;
    float vcoreMv = 0, vcoreSetMv = 0, vcoreMaxMv = 0;
    float chipTemp = 0; bool chipTempEstimated = true; float chipLimit = 70;
    float vrTemp = 0, vrLimit = 70;  // VR sensor and its shutdown temperature
    float vrTempInt = 0;             // regulator's own die sensor (faults far higher)
    float tunerVrCap = 0;            // tuner stops climbing here (VR shutdown - 5), 0 = tuner off
    float tunerChipCap = 0;          // tuner chip limit, 0 = tuner off
    int numFans = 0; int fanRpm[2] = {0, 0}; int fanPct[2] = {0, 0};

    // network
    char ip[24] = "";
    bool eth = false;
    bool can = false;
    int rssi = 0;
    char hostname[33] = "";

    // asics
    int asicCount = 0;
    ConsoleAsic asic[MAX_ASICS];

    // tuner / clocks
    ConsoleTuner tuner;
    bool tunerOn = false;
    char tunerState[16] = "";
    char tunerBlocker[48] = "";
    float baseFreq = 0;  // MHz running (tuner base or manual)
    int coreMv = 0;      // mV commanded

    // bitcoin network (mempool fetcher)
    uint32_t price = 0, blockHeight = 0, blocksToHalving = 0;
    double netHashHs = 0, netDiff = 0;
    uint32_t feeFast = 0, feeMid = 0, feeLow = 0;
};
