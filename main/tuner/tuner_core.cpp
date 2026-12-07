#include "tuner_core.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace tuner {

const char *stateName(State s)
{
    switch (s) {
    case ST_OFF: return "off";
    case ST_WAITING: return "waiting";
    case ST_WARMUP: return "warmup";
    case ST_SETTLE: return "settling";
    case ST_MEASURE: return "measuring";
    case ST_PAUSED: return "paused";
    }
    return "?";
}

static float maxf(float a, float b) { return a > b ? a : b; }

void Core::log(float t, const char *fmt, ...)
{
    Event &e = m_ev[m_evHead];
    e.t = (uint32_t) (t > 0 ? t : 0);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e.text, sizeof(e.text), fmt, ap);
    va_end(ap);
    m_evHead = (m_evHead + 1) % (int) (sizeof(m_ev) / sizeof(m_ev[0]));
    if (m_evN < (int) (sizeof(m_ev) / sizeof(m_ev[0]))) m_evN++;
    m_evSeq++;
}

const Event &Core::event(int k) const
{
    const int cap = (int) (sizeof(m_ev) / sizeof(m_ev[0]));
    int idx = (m_evHead - 1 - k + cap * 2) % cap;
    return m_ev[idx];
}

void Core::configure(const Config &cfg, const Limits &lim)
{
    Config c = cfg;
    if (c.freqMax > lim.absMaxFreq) c.freqMax = lim.absMaxFreq;
    if (c.freqMin > c.freqMax) c.freqMin = c.freqMax;
    if (c.voltMin < lim.absMinMv) c.voltMin = lim.absMinMv;
    if (c.voltMax > lim.absMaxMv) c.voltMax = lim.absMaxMv;
    if (c.voltMin > c.voltMax) c.voltMin = c.voltMax;
    if (c.fanCap < 25) c.fanCap = 25;
    if (c.fanCap > 100) c.fanCap = 100;
    const bool wasOn = m_cfg.enabled && m_state != ST_OFF;
    const bool modeChanged = c.mode != m_cfg.mode;
    m_cfg = c;
    m_lim = lim;
    if (!c.enabled) {
        if (wasOn) {
            m_release = true;
            log(0, "disabled: restoring manual settings");
        }
        m_state = ST_OFF;
        m_started = false;
        return;
    }
    if (modeChanged && wasOn) {
        m_plateau = 0;
        m_holds = 0;
        m_floorT = -1e9f;
        m_ceilT = -1e9f;
        m_wantVoltage = false;
    }
}

void Core::begin(const Point &running, const Point &lastGood)
{
    m_cur = running;
    m_good = Point{};
    if (lastGood.valid() && lastGood.base >= m_cfg.freqMin && lastGood.base <= m_cfg.freqMax &&
        lastGood.mv >= m_cfg.voltMin && lastGood.mv <= m_cfg.voltMax) {
        m_good = lastGood;
    }
    m_state = m_cfg.enabled ? ST_WAITING : ST_OFF;
    m_started = false;
    m_holds = 0;
    m_plateau = m_good.valid() ? m_good.base : 0;
    m_last = ACT_NONE;
    m_railLimited = m_railReasserted = false;
    m_wantVoltage = false;
    for (float &tm : m_trimMv) tm = 0;
}

void Core::forgetLearned()
{
    m_good = Point{};
    m_goodDirty = true;
    m_plateau = 0;
    m_floorT = -1e9f;
    m_ceilT = -1e9f;
}

float Core::phaseRemaining(float t) const
{
    float len = 0;
    switch (m_state) {
    case ST_WARMUP: len = WARMUP_S; break;
    case ST_SETTLE: len = SETTLE_S; break;
    case ST_MEASURE: len = MEASURE_S; break;
    case ST_PAUSED: return maxf(0, m_pauseUntil - t);
    default: return 0;
    }
    return maxf(0, len - (t - m_phaseStart));
}

void Core::resetWindow()
{
    m_wN = 0;
    for (int i = 0; i < MAX_CHIPS; i++) m_aHash[i] = m_aErr[i] = 0;
    m_aFan = m_aPin = m_aTemp = m_aVr = m_aVout = 0;
    m_mTemp = m_mVr = m_mIout = 0;
}

void Core::enter(State s, float t)
{
    m_state = s;
    m_phaseStart = t;
    if (s == ST_MEASURE || s == ST_SETTLE || s == ST_WARMUP) resetWindow();
}

float Core::chipFreq(const Point &p, int i) const { return p.base + p.trim[i]; }

float Core::floorMemory() const
{
    // 1 h after the first failed cut at a base, then 2 h, 4 h, capped at 8 h
    float m = FLOOR_MEMORY_S;
    for (int k = 1; k < m_floorFails && m < 8 * 3600; k++) m *= 2;
    return m > 8 * 3600 ? 8 * 3600 : m;
}

float Core::clampBase(float b) const
{
    if (b < m_cfg.freqMin) b = m_cfg.freqMin;
    if (b > m_cfg.freqMax) b = m_cfg.freqMax;
    return b;
}

uint16_t Core::clampMv(int mv) const
{
    if (mv < m_cfg.voltMin) mv = m_cfg.voltMin;
    if (mv > m_cfg.voltMax) mv = m_cfg.voltMax;
    return (uint16_t) mv;
}

static bool samePoint(const Point &a, const Point &b, int n)
{
    if (fabsf(a.base - b.base) > 0.01f || a.mv != b.mv) return false;
    for (int i = 0; i < n; i++)
        if (fabsf(a.trim[i] - b.trim[i]) > 0.01f) return false;
    return true;
}

bool Core::propose(const Point &in, LastAct act, float t, Point &target, const char *what)
{
    Point p = in;
    p.base = clampBase(p.base);
    p.mv = clampMv(p.mv);
    for (int i = 0; i < m_n; i++) {
        if (p.trim[i] < TRIM_MIN) p.trim[i] = TRIM_MIN;
        if (p.trim[i] > TRIM_MAX) p.trim[i] = TRIM_MAX;
        // no chip above the firmware ceiling, none below 100 MHz
        if (p.base + p.trim[i] > m_lim.absMaxFreq) p.trim[i] = m_lim.absMaxFreq - p.base;
        if (p.base + p.trim[i] < 100) p.trim[i] = 100 - p.base;
    }
    if (act != ACT_RESTORE && samePoint(p, m_cur, m_n)) return false;
    // any move other than the cut itself or a trim made during it ends a voltage-cut test
    if (act != ACT_MV_DOWN && act != ACT_TRIM_DOWN) m_inWalk = false;
    target = p;
    m_last = act;
    m_holds = 0;
    log(t, "%s", what);
    return true;
}

void Core::applied(const Point &actual, bool ok, float t)
{
    if (!ok) {
        log(t, "write failed: running %.2f MHz / %u mV", actual.base, actual.mv);
    }
    m_cur = actual;
    if (m_pauseAfterApply) {
        m_pauseAfterApply = false;
        m_pauseUntil = t + PAUSE_S;
        enter(ST_PAUSED, t);
    } else {
        enter(ST_SETTLE, t);
    }
}

bool Core::tick(const Sample &s, Point &target)
{
    if (m_state == ST_OFF || !m_cfg.enabled) return false;
    m_n = s.nChips < 0 ? 0 : (s.nChips > MAX_CHIPS ? MAX_CHIPS : s.nChips);
    const float t = s.t;

    if (!s.hashing) {
        if (m_state != ST_WAITING && m_state != ST_PAUSED) {
            m_state = ST_WAITING;
            resetWindow();
        }
        return false;
    }

    if (m_state == ST_WAITING) {
        enter(ST_WARMUP, t);
        if (!m_started) {
            m_started = true;
            if (m_good.valid()) {
                return propose(m_good, ACT_RESTORE, t, target, "start: restoring the last proven point") || false;
            }
            log(t, "start: %.2f MHz / %u mV, mode %s", m_cur.base, m_cur.mv,
                m_cfg.mode == MODE_HASHRATE ? "max hashrate" : "efficiency");
        }
    }

    if (m_state == ST_PAUSED) {
        if (t < m_pauseUntil) return false;
        log(t, "pause over, resuming");
        enter(ST_SETTLE, t);
    }

    // range changes take effect at once
    if (m_cur.base < m_cfg.freqMin - 0.01f || m_cur.base > m_cfg.freqMax + 0.01f || m_cur.mv < m_cfg.voltMin ||
        m_cur.mv > m_cfg.voltMax) {
        Point p = m_cur;
        p.base = clampBase(p.base);
        p.mv = clampMv(p.mv);
        if (propose(p, ACT_RESTORE, t, target, "range changed: clamping to the new limits")) return true;
    }

    // fast guard: well past a limit, step down now instead of at the end of the window
    const bool hot = s.chipTempMax >= m_cfg.tempLimit + 3;
    const bool vrHot = s.vrTemp >= m_lim.vrTempLimit + 2;
    const bool power = s.pin >= m_cfg.powerCap * 1.10f;
    const bool amps = m_lim.vrTripA > 0 && s.iout >= 0.92f * m_lim.vrTripA;
    if ((hot || vrHot || power || amps) && t - m_lastFastGuard >= 20) {
        m_lastFastGuard = t;
        Point p = m_cur;
        char what[80];
        const char *why = hot ? "chip temp" : vrHot ? "VR temp" : power ? "input power" : "regulator current";
        if (p.base - 2 * STEP_BASE >= m_cfg.freqMin) {
            p.base -= 2 * STEP_BASE;
            snprintf(what, sizeof(what), "guard (%s): base -> %.2f MHz", why, p.base);
            if (propose(p, ACT_BASE_DOWN, t, target, what)) return true;
        } else if (p.mv - STEP_MV_UP >= m_cfg.voltMin) {
            p.mv -= STEP_MV_UP;
            snprintf(what, sizeof(what), "guard (%s): at frequency floor, %u mV", why, p.mv);
            if (propose(p, ACT_MV_DOWN, t, target, what)) return true;
        }
    }

    switch (m_state) {
    case ST_WARMUP:
        if (t - m_phaseStart >= WARMUP_S) enter(ST_MEASURE, t);
        return false;
    case ST_SETTLE:
        if (t - m_phaseStart >= SETTLE_S) enter(ST_MEASURE, t);
        return false;
    case ST_MEASURE:
        break;
    default:
        return false;
    }

    // accumulate
    m_wN++;
    for (int i = 0; i < m_n; i++) {
        m_aHash[i] += s.hash[i];
        m_aErr[i] += s.err[i];
    }
    m_aFan += s.fanPct;
    m_aPin += s.pin;
    m_aTemp += s.chipTempMax;
    m_aVr += s.vrTemp;
    m_aVout += s.vout;
    m_mTemp = maxf(m_mTemp, s.chipTempMax);
    m_mVr = maxf(m_mVr, s.vrTemp);
    m_mIout = maxf(m_mIout, s.iout);

    if (t - m_phaseStart < MEASURE_S || m_wN < 10) return false;

    if (decide(t, target)) return true;
    if (m_state == ST_OFF) return false; // turned itself off
    // hold: start the next window right away
    enter(ST_MEASURE, t);
    return false;
}

bool Core::decide(float t, Point &target)
{
    const float n = (float) m_wN;
    float sumHash = 0, sumExp = 0;
    int unstable[MAX_CHIPS], nu = 0, nMarginal = 0;
    for (int i = 0; i < m_n; i++) {
        ChipStat &c = m_stat[i];
        c.freq = chipFreq(m_cur, i);
        c.hash = (float) (m_aHash[i] / n);
        const float e = (float) (m_aErr[i] / n);
        const float exp = c.freq * m_lim.smallCores / 1000.0f;
        c.ratio = exp > 0 ? c.hash / exp : 0;
        c.errPct = (c.hash + e) > 0 ? e / (c.hash + e) * 100.0f : 0;
        if (c.ratio < UNSTABLE_RATIO || c.errPct > UNSTABLE_ERR) c.status = 2;
        else if (c.ratio < MARGINAL_RATIO || c.errPct > MARGINAL_ERR) c.status = 1;
        else c.status = 0;
        if (c.status == 2) unstable[nu++] = i;
        if (c.status == 1) nMarginal++;
        sumHash += c.hash;
        sumExp += exp;
    }
    const float boardRatio = sumExp > 0 ? sumHash / sumExp : 0;
    const float fan = (float) (m_aFan / n), pin = (float) (m_aPin / n), temp = (float) (m_aTemp / n);
    const float voutMv = (float) (m_aVout / n) * 1000.0f;
    m_wFan = fan;
    m_wPin = pin;
    m_wTemp = temp;

    Point p = m_cur;
    char what[80];

    // 1. emergency: the board as a whole lost a lot of hashrate
    if (boardRatio < EMERGENCY_RATIO) {
        if (t - m_lastEmergencyT < 7200) {
            log(t, "second emergency within 2 h (board at %.0f%%): tuner off, manual settings restored", boardRatio * 100);
            m_autoDisabled = true;
            m_release = true;
            m_state = ST_OFF;
            m_cfg.enabled = false;
            m_blocker = "turned off after repeated emergencies";
            return false;
        }
        m_lastEmergencyT = t;
        m_inWalk = false;
        if (m_good.valid() && !samePoint(m_good, m_cur, m_n)) {
            p = m_good;
            snprintf(what, sizeof(what), "emergency: board at %.0f%% of expected, back to the last proven point", boardRatio * 100);
        } else {
            p.base = m_cur.base - 4 * STEP_BASE;
            for (int i = 0; i < m_n; i++) p.trim[i] = 0;
            snprintf(what, sizeof(what), "emergency: board at %.0f%% of expected, base -50 MHz", boardRatio * 100);
        }
        m_pauseAfterApply = true;
        m_blocker = "paused after an emergency revert";
        return propose(p, ACT_RESTORE, t, target, what);
    }

    // 2. delivered voltage: a clamped or reset rail makes every other measurement misleading
    if (voutMv > 0 && voutMv < m_cur.mv - RAIL_TOL_MV) {
        if (!m_railReasserted) {
            m_railReasserted = true;
            snprintf(what, sizeof(what), "rail at %.0f mV for %u mV commanded: writing it again", voutMv, m_cur.mv);
            return propose(m_cur, ACT_RESTORE, t, target, what);
        }
        if (!m_railLimited) log(t, "rail still %.0f mV below command: no further climbs", m_cur.mv - voutMv);
        m_railLimited = true;
    } else if (voutMv > 0) {
        m_railLimited = false;
        m_railReasserted = false;
    }

    // 3. limits
    const float trip = m_lim.vrTripA;
    const bool overTemp = m_mTemp > m_cfg.tempLimit;
    const bool overFan = fan > m_cfg.fanCap;
    const bool overVr = m_mVr > m_lim.vrTempLimit;
    const bool overPwr = pin > m_cfg.powerCap;
    const bool overCur = trip > 0 && m_mIout > 0.85f * trip;
    const bool pwrRoom = pin <= 0.92f * m_cfg.powerCap && (trip <= 0 || m_mIout <= 0.80f * trip);
    const bool thermRoom = fan <= m_cfg.fanCap - 5 && temp <= m_cfg.tempLimit - 2 && m_mVr <= m_lim.vrTempLimit - 5;
    const bool headroom = pwrRoom && thermRoom && !m_railLimited;
    if (overTemp || overFan || overVr || overPwr || overCur) {
        const char *why = overTemp ? "chip temperature" : overFan ? "fan cap" : overVr ? "VR temperature" : overPwr ? "power cap" : "regulator current";
        m_blocker = why;
        if (p.base - STEP_BASE >= m_cfg.freqMin) {
            p.base -= STEP_BASE;
            snprintf(what, sizeof(what), "over %s: base -> %.2f MHz", why, p.base);
            return propose(p, ACT_BASE_DOWN, t, target, what);
        }
        if (p.mv - STEP_MV_UP >= m_cfg.voltMin) {
            p.mv -= STEP_MV_UP;
            snprintf(what, sizeof(what), "over %s at the frequency floor: %u mV", why, p.mv);
            return propose(p, ACT_MV_DOWN, t, target, what);
        }
        m_holds++;
        return false;
    }

    // 4. instability
    if (nu > 0) {
        const int u = unstable[0];
        if (m_inWalk) {
            // a voltage cut is being tested. Efficiency mode lets one weak chip give a little clock
            // (-6.25 MHz on one chip is ~0.2% of board hashrate at the same J/TH, +5 mV is ~0.9% more
            // core power); anything more and the cut failed: back to the point before it, trims included.
            if (m_cfg.mode == MODE_EFFICIENCY && nu == 1 && m_cur.trim[u] - STEP_TRIM >= EFF_TRIM_MIN) {
                p.trim[u] -= STEP_TRIM;
                m_trimMv[u] = m_cur.mv;
                m_lastTrimChip = u;
                snprintf(what, sizeof(what), "ASIC %d unstable at %u mV: trim %+.2f MHz instead of more voltage", u, m_cur.mv, p.trim[u]);
                return propose(p, ACT_TRIM_DOWN, t, target, what);
            }
            m_inWalk = false;
            m_floorFails = (fabsf(m_floorBase - m_walkSnap.base) < 0.01f && fabsf(m_floorMv - m_cur.mv) < 0.5f) ? m_floorFails + 1 : 1;
            m_floorMv = m_cur.mv;
            m_floorBase = m_walkSnap.base;
            m_floorT = t;
            p = m_walkSnap;
            snprintf(what, sizeof(what), "%u mV too low (ASIC %d unstable): back to %u mV, next try in %.0f h", m_cur.mv, u,
                     p.mv, floorMemory() / 3600);
            return propose(p, ACT_MV_UP, t, target, what);
        }
        if (m_last == ACT_TRIM_UP && m_lastTrimChip >= 0 && m_stat[m_lastTrimChip].status == 2) {
            const int c = m_lastTrimChip;
            p.trim[c] -= STEP_TRIM;
            m_trimMv[c] = m_cur.mv;
            snprintf(what, sizeof(what), "ASIC %d unstable after trim-up: trim %+.2f MHz", c, p.trim[c]);
            m_lastTrimChip = c;
            return propose(p, ACT_TRIM_DOWN, t, target, what);
        }
        if (nu == 1 && m_cur.trim[u] - STEP_TRIM >= TRIM_MIN) {
            p.trim[u] -= STEP_TRIM;
            m_trimMv[u] = m_cur.mv;
            m_lastTrimChip = u;
            snprintf(what, sizeof(what), "ASIC %d unstable (%.1f%% of expected, %.2f%% errors): trim %+.2f MHz", u,
                     m_stat[u].ratio * 100, m_stat[u].errPct, p.trim[u]);
            return propose(p, ACT_TRIM_DOWN, t, target, what);
        }
        if (m_last == ACT_BASE_UP) {
            p.base -= STEP_BASE;
            m_ceilBase = m_cur.base;
            m_ceilMv = m_cur.mv;
            m_ceilT = t;
            if (m_cur.mv + STEP_MV_UP <= m_cfg.voltMax) m_wantVoltage = true;
            snprintf(what, sizeof(what), "%d chip(s) unstable after the climb: base -> %.2f MHz", nu, p.base);
            return propose(p, ACT_BASE_DOWN, t, target, what);
        }
        if (m_cur.mv + STEP_MV_UP <= m_cfg.voltMax && pwrRoom && !m_railLimited) {
            p.mv = m_cur.mv + STEP_MV_UP;
            snprintf(what, sizeof(what), "%d chip(s) unstable: %u mV", nu, p.mv);
            return propose(p, ACT_MV_UP, t, target, what);
        }
        if (p.base - STEP_BASE >= m_cfg.freqMin) {
            p.base -= STEP_BASE;
            snprintf(what, sizeof(what), "%d chip(s) unstable, no voltage headroom: base -> %.2f MHz", nu, p.base);
            return propose(p, ACT_BASE_DOWN, t, target, what);
        }
        m_blocker = "unstable at the bottom of the ranges";
        m_holds++;
        return false;
    }

    // 5. everything stable or marginal: bookkeeping
    const bool allStable = nMarginal == 0;
    if (m_inWalk && allStable) m_inWalk = false; // the voltage cut held
    if (m_inWalk && m_cfg.mode == MODE_HASHRATE) {
        // max hashrate mode does not keep a cut that leaves chips near their limit
        m_inWalk = false;
        m_floorFails = (fabsf(m_floorBase - m_walkSnap.base) < 0.01f && fabsf(m_floorMv - m_cur.mv) < 0.5f) ? m_floorFails + 1 : 1;
        m_floorMv = m_cur.mv;
        m_floorBase = m_walkSnap.base;
        m_floorT = t;
        snprintf(what, sizeof(what), "%u mV leaves chips near their limit: back to %u mV", m_cur.mv, m_walkSnap.mv);
        return propose(m_walkSnap, ACT_MV_UP, t, target, what);
    }
    if (allStable && m_holds + 1 >= HOLDS_GOOD && !m_railLimited) {
        if (!samePoint(m_good, m_cur, m_n)) {
            m_good = m_cur;
            m_goodDirty = true;
            log(t, "proven: %.2f MHz / %u mV", m_cur.base, m_cur.mv);
        }
        if (m_cur.base > m_plateau) m_plateau = m_cur.base;
    }
    const bool floorActive = fabsf(m_floorBase - m_cur.base) < 0.01f && t - m_floorT < floorMemory();
    const int walkMv = m_cur.mv - STEP_MV_DOWN;
    const bool canWalkDown = walkMv >= m_cfg.voltMin && (!floorActive || walkMv > m_floorMv);

    // a chip trimmed down earlier can come back once the rail is higher than when it failed
    for (int i = 0; i < m_n; i++) {
        if (m_cur.trim[i] < 0 && m_stat[i].status == 0 && m_cur.mv >= m_trimMv[i] + STEP_MV_UP && headroom) {
            p.trim[i] += STEP_TRIM;
            m_lastTrimChip = i;
            snprintf(what, sizeof(what), "ASIC %d stable at %u mV: trim back to %+.2f MHz", i, m_cur.mv, p.trim[i]);
            return propose(p, ACT_TRIM_UP, t, target, what);
        }
    }

    const bool atTop = m_cur.base + STEP_BASE > m_cfg.freqMax;
    const bool proving = m_plateau > 0 && m_cur.base + STEP_BASE > m_plateau && m_holds < 1;
    const bool ceilBlocked = t - m_ceilT < FLOOR_MEMORY_S && m_cur.base + STEP_BASE >= m_ceilBase - 0.01f &&
                             m_cur.mv <= m_ceilMv;
    const bool eff = m_cfg.mode == MODE_EFFICIENCY;

    if (m_wantVoltage && headroom && !atTop && m_cur.mv + STEP_MV_UP <= m_cfg.voltMax) {
        m_wantVoltage = false;
        p.mv = m_cur.mv + STEP_MV_UP;
        snprintf(what, sizeof(what), "more voltage before the next climb: %u mV", p.mv);
        return propose(p, ACT_MV_UP, t, target, what);
    }
    if (!allStable) {
        // on the way up a chip near its limit gets more voltage; efficiency mode at the top accepts it
        if (!(eff && atTop) && headroom && m_cur.mv + STEP_MV_UP <= m_cfg.voltMax) {
            p.mv = m_cur.mv + STEP_MV_UP;
            snprintf(what, sizeof(what), "%d chip(s) near their limit: %u mV", nMarginal, p.mv);
            return propose(p, ACT_MV_UP, t, target, what);
        }
        m_blocker = m_cur.mv + STEP_MV_UP > m_cfg.voltMax ? "voltage range max" : "chips near their limit";
        m_holds++;
        return false;
    }
    if (headroom && !atTop && !proving && !ceilBlocked) {
        p.base = m_cur.base + STEP_BASE;
        snprintf(what, sizeof(what), "climb: base -> %.2f MHz (fan %.0f%%, %.0f W)", p.base, fan, pin);
        return propose(p, ACT_BASE_UP, t, target, what);
    }
    if (!eff && headroom && atTop) {
        // range max reached: let the strongest chip run ahead of the base
        int best = -1;
        for (int i = 0; i < m_n; i++) {
            const ChipStat &c = m_stat[i];
            if (c.ratio >= STRONG_RATIO && c.errPct <= STRONG_ERR && m_cur.trim[i] >= 0 &&
                m_cur.trim[i] + STEP_TRIM <= TRIM_MAX && (best < 0 || c.errPct < m_stat[best].errPct))
                best = i;
        }
        if (best >= 0 && !(m_last == ACT_TRIM_DOWN && m_lastTrimChip == best)) {
            p.trim[best] += STEP_TRIM;
            m_lastTrimChip = best;
            snprintf(what, sizeof(what), "ASIC %d has margin: trim %+.2f MHz", best, p.trim[best]);
            return propose(p, ACT_TRIM_UP, t, target, what);
        }
    }
    // try a little less voltage: efficiency mode once the clock can't go higher, hashrate mode
    // only after the top has held for a while
    const bool walkTime = eff ? m_holds >= 1 : m_holds + 1 >= HOLDS_EFF_WALK;
    if ((atTop || !headroom || ceilBlocked) && walkTime && canWalkDown && !m_inWalk) {
        m_walkSnap = m_cur;
        m_inWalk = true;
        p.mv = walkMv;
        snprintf(what, sizeof(what), "stable: trying %u mV", p.mv);
        return propose(p, ACT_MV_DOWN, t, target, what);
    }
    m_blocker = proving ? "proving the current point"
              : (eff && atTop && !canWalkDown) ? "lowest stable voltage found"
              : ceilBlocked ? "next clock failed at this voltage"
              : atTop ? "frequency range max"
              : !pwrRoom ? "power or current headroom" : m_railLimited ? "voltage rail below command"
              : fan > m_cfg.fanCap - 5 ? "fan cap" : "temperature headroom";
    m_holds++;
    return false;
}

} // namespace tuner
