#pragma once
// Auto-tuner decision logic. Plain C++ with no ESP-IDF dependencies so it can be simulated on a host.
//
// The four BM1370s on the NerdQX share one core-voltage rail, so voltage is board-wide. Clocks can be
// set per chip, so the tuner runs a shared base frequency plus a per-chip trim (multiples of 6.25 MHz).
//
// One change per evaluation: base clock, core voltage or one chip's trim. After a change it waits
// SETTLE_S, then measures for MEASURE_S and judges the result:
//   - stability per chip: hardware-error share (ASIC register 0x4C) and valid hashrate vs what the
//     chip's own clock should give
//   - limits: hottest chip, VR temperature, fan duty (the noise cap), input power, regulator current
// Order rules: voltage is raised before a clock goes up and lowered only after clocks came down.

#include <stddef.h>
#include <stdint.h>

namespace tuner {

static constexpr int MAX_CHIPS = 8;

enum Mode : uint8_t { MODE_HASHRATE = 0, MODE_EFFICIENCY = 1 };

enum State : uint8_t {
    ST_OFF = 0,     // disabled
    ST_WAITING,     // enabled, waiting for the board to hash
    ST_WARMUP,      // hashing, letting temperatures settle before the first measurement
    ST_SETTLE,      // after a change
    ST_MEASURE,     // collecting a window
    ST_PAUSED,      // after an emergency revert
};

struct Config {
    bool enabled = false;
    uint8_t mode = MODE_HASHRATE;
    uint16_t freqMin = 700, freqMax = 900;   // base clock range (MHz)
    uint16_t voltMin = 1080, voltMax = 1250; // core voltage range (mV)
    uint8_t fanCap = 60;                     // % fan duty the tuner may push the fans to
    uint8_t tempLimit = 70;                  // °C, hottest chip (keep above the fan PID target)
    uint16_t powerCap = 200;                 // W input
};

struct Limits {
    uint16_t absMaxFreq = 1250;              // firmware ceiling for this board
    uint16_t absMinMv = 1050, absMaxMv = 1375;
    float vrTripA = 142.0f;                  // regulator over-current fault (0 = unknown)
    uint8_t vrTempLimit = 70;                // °C (VR shutdown setting - 5)
    uint16_t smallCores = 2040;              // per chip; GH/s = MHz * cores / 1000
};

struct Sample {
    float t = 0;            // seconds, monotonic
    bool hashing = false;   // chips initialised, not shut down, producing hashrate
    int nChips = 0;
    float chipTempMax = 0;  // °C
    float vrTemp = 0;       // °C
    float fanPct = 0;       // %, highest fan channel
    float pin = 0;          // W input
    float iout = 0;         // A regulator output
    float vout = 0;         // V measured core rail
    float hash[MAX_CHIPS] = {}; // GH/s valid (ASIC counter 0x90)
    float err[MAX_CHIPS] = {};  // GH/s hardware errors (ASIC counter 0x4C)
};

struct Point {
    float base = 0;                 // MHz
    uint16_t mv = 0;                // core voltage
    float trim[MAX_CHIPS] = {};     // MHz per chip, multiples of 6.25
    bool valid() const { return base > 0 && mv > 0; }
};

struct ChipStat {
    float freq = 0;     // MHz
    float hash = 0;     // GH/s window average
    float ratio = 0;    // hash / expected at this chip's clock
    float errPct = 0;   // hardware errors / (valid + errors) * 100
    uint8_t status = 0; // 0 stable, 1 marginal, 2 unstable
};

struct Event {
    uint32_t t = 0;
    char text[80] = {};
};

class Core {
  public:
    // thresholds (public so the API can report them)
    static constexpr float SETTLE_S = 60, MEASURE_S = 120, WARMUP_S = 120, PAUSE_S = 1800;
    static constexpr float STEP_BASE = 12.5f, STEP_TRIM = 6.25f, TRIM_MIN = -50.0f, TRIM_MAX = 25.0f;
    static constexpr int STEP_MV_UP = 10, STEP_MV_DOWN = 5, RAIL_TOL_MV = 20;
    static constexpr float EFF_TRIM_MIN = -12.5f; // efficiency mode: how far a chip may give way to a lower rail
    static constexpr float UNSTABLE_RATIO = 0.965f, MARGINAL_RATIO = 0.980f, STRONG_RATIO = 0.985f;
    static constexpr float UNSTABLE_ERR = 2.0f, MARGINAL_ERR = 1.0f, STRONG_ERR = 0.3f;
    static constexpr float EMERGENCY_RATIO = 0.85f;
    static constexpr int HOLDS_GOOD = 3;        // stable holds before a point counts as proven
    static constexpr int HOLDS_EFF_WALK = 6;    // hashrate mode: stable holds before trying -5 mV at the top
    static constexpr float FLOOR_MEMORY_S = 3600;

    void configure(const Config &cfg, const Limits &lim);
    // current running point (from the board) and the last proven point (from NVS, may be invalid)
    void begin(const Point &running, const Point &lastGood);

    // Called every tick. Returns true with `target` set when the clocks/voltage should change;
    // the caller applies it in a safe order and reports what landed with applied().
    bool tick(const Sample &s, Point &target);
    void applied(const Point &actual, bool ok, float t);

    // the point the manual settings restore on disable: caller handles the ramp
    bool wantsRelease() const { return m_release; }
    bool autoDisabled() const { return m_autoDisabled; } // turned itself off after repeated emergencies
    void released() { m_release = false; }

    // status
    State state() const { return m_state; }
    const Point &current() const { return m_cur; }
    const Point &lastGood() const { return m_good; }
    bool lastGoodDirty() const { return m_goodDirty; }
    void clearLastGoodDirty() { m_goodDirty = false; }
    void forgetLearned();
    float plateau() const { return m_plateau; }
    int holds() const { return m_holds; }
    bool railLimited() const { return m_railLimited; }
    float phaseRemaining(float t) const;
    const ChipStat &chip(int i) const { return m_stat[i]; }
    int nChips() const { return m_n; }
    const char *blocker() const { return m_blocker; }
    const Config &config() const { return m_cfg; }
    const Limits &limits() const { return m_lim; }
    float lastWindowFan() const { return m_wFan; }
    float lastWindowPin() const { return m_wPin; }
    float lastWindowTemp() const { return m_wTemp; }
    int eventCount() const { return m_evN; }
    int eventSeq() const { return m_evSeq; }   // increments with every logged event
    const Event &event(int k) const; // k = 0 newest
    void log(float t, const char *fmt, ...);

  private:
    Config m_cfg;
    Limits m_lim;
    State m_state = ST_OFF;
    Point m_cur, m_good, m_pending;
    bool m_havePending = false, m_goodDirty = false, m_release = false, m_started = false;
    float m_phaseStart = 0, m_pauseUntil = 0, m_lastFastGuard = -1e9f;
    int m_n = 0;
    int m_holds = 0;
    float m_plateau = 0;
    bool m_railLimited = false, m_railReasserted = false;
    bool m_wantVoltage = false;      // hashrate mode: a climb failed, raise voltage before retrying
    enum LastAct : uint8_t { ACT_NONE, ACT_BASE_UP, ACT_BASE_DOWN, ACT_MV_UP, ACT_MV_DOWN, ACT_TRIM_UP, ACT_TRIM_DOWN, ACT_RESTORE };
    LastAct m_last = ACT_NONE;
    int m_lastTrimChip = -1;
    float m_floorMv = 0, m_floorBase = 0, m_floorT = -1e9f; // lowest proven-unsafe voltage for a base
    float m_trimMv[MAX_CHIPS] = {};  // rail voltage when each chip was trimmed down
    bool m_pauseAfterApply = false;
    float m_ceilBase = 0, m_ceilMv = 0, m_ceilT = -1e9f; // a base that failed at <= this voltage
    Point m_walkSnap;                 // point before a voltage cut; restored if the cut fails
    bool m_inWalk = false;
    int m_floorFails = 0;             // repeated failed cuts at the same base: memory doubles each time
    float floorMemory() const;
    float m_lastEmergencyT = -1e9f;
    bool m_autoDisabled = false;
    const char *m_blocker = "";

    // window accumulators
    int m_wN = 0;
    double m_aHash[MAX_CHIPS] = {}, m_aErr[MAX_CHIPS] = {};
    double m_aFan = 0, m_aPin = 0, m_aTemp = 0, m_aVr = 0, m_aVout = 0;
    float m_mTemp = 0, m_mVr = 0, m_mIout = 0;
    float m_wFan = 0, m_wPin = 0, m_wTemp = 0;
    ChipStat m_stat[MAX_CHIPS];

    Event m_ev[24];
    int m_evHead = 0, m_evN = 0, m_evSeq = 0;

    void resetWindow();
    void enter(State s, float t);
    float chipFreq(const Point &p, int i) const;
    float clampBase(float b) const;
    uint16_t clampMv(int mv) const;
    bool decide(float t, Point &target);
    bool propose(const Point &p, LastAct act, float t, Point &target, const char *what);
};

const char *stateName(State s);

} // namespace tuner
