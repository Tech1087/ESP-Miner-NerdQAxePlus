#include "auto_tuner.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"

#include "boards/board.h"
#include "global_state.h"
#include "nvs_config.h"

static const char *TAG = "tuner";

AutoTuner AUTO_TUNER;

namespace {
struct Guard {
    pthread_mutex_t &m;
    explicit Guard(pthread_mutex_t &mm) : m(mm) { pthread_mutex_lock(&m); }
    ~Guard() { pthread_mutex_unlock(&m); }
};
} // namespace

void AutoTuner::init(Board *board)
{
    m_board = board;
    loadConfig();
}

tuner::Limits AutoTuner::limits()
{
    tuner::Limits l;
    l.absMaxFreq = m_board->getAbsMaxAsicFrequency() > 0 ? m_board->getAbsMaxAsicFrequency() : 1000;
    l.absMinMv = m_board->getAbsMinAsicVoltageMillis() > 0 ? m_board->getAbsMinAsicVoltageMillis() : 1000;
    l.absMaxMv = m_board->getAbsMaxAsicVoltageMillis() > 0 ? m_board->getAbsMaxAsicVoltageMillis() : 1300;
    l.vrTripA = m_board->getVrCurrentLimitA();
    // VR shutdown temperature (fan channel 1 overheat setting) minus a 5 °C margin
    uint16_t vrShutdown = POWER_MANAGEMENT_MODULE.getFanController().getOverheatTemp(1);
    l.vrTempLimit = (uint8_t) ((vrShutdown > 40 ? vrShutdown : 75) - 5);
    Asic *a = m_board->getAsics();
    l.smallCores = a ? a->getSmallCoreCount() : 2040;
    return l;
}

void AutoTuner::loadConfig()
{
    if (!m_board) return;
    Guard g(m_mutex);
    tuner::Config c;
    c.enabled = Config::getTunerU16(NVS_CONFIG_TUNER_ENABLED, 0) != 0;
    c.mode = (uint8_t) Config::getTunerU16(NVS_CONFIG_TUNER_MODE, tuner::MODE_HASHRATE);
    c.freqMin = Config::getTunerU16(NVS_CONFIG_TUNER_FREQ_MIN, 700);
    c.freqMax = Config::getTunerU16(NVS_CONFIG_TUNER_FREQ_MAX, 900);
    c.voltMin = Config::getTunerU16(NVS_CONFIG_TUNER_VOLT_MIN, 1080);
    c.voltMax = Config::getTunerU16(NVS_CONFIG_TUNER_VOLT_MAX, 1250);
    c.fanCap = (uint8_t) Config::getTunerU16(NVS_CONFIG_TUNER_FAN_CAP, 60);
    c.tempLimit = (uint8_t) Config::getTunerU16(NVS_CONFIG_TUNER_TEMP, 70);
    c.powerCap = Config::getTunerU16(NVS_CONFIG_TUNER_POWER, 200);

    const bool wasEnabled = m_core.config().enabled;
    m_core.configure(c, limits());
    if (c.enabled && !wasEnabled) {
        m_owns = true;
        m_begun = false; // begin() on the next tick, once the chips are up
        ESP_LOGI(TAG, "enabled: %s, %u-%u MHz, %u-%u mV, fan cap %u%%, chip limit %u C, power cap %u W",
                 c.mode == tuner::MODE_HASHRATE ? "max hashrate" : "efficiency", c.freqMin, c.freqMax, c.voltMin, c.voltMax,
                 c.fanCap, c.tempLimit, c.powerCap);
    }
    if (!c.enabled && !m_core.wantsRelease()) {
        m_owns = false;
    }
}

tuner::Point AutoTuner::running()
{
    tuner::Point p;
    p.base = (float) m_board->getAsicFrequency();
    p.mv = (uint16_t) m_board->getAsicVoltageMillis();
    for (int i = 0; i < m_board->getAsicCount() && i < tuner::MAX_CHIPS; i++) {
        p.trim[i] = m_board->getChipFrequency(i) - p.base;
    }
    return p;
}

tuner::Point AutoTuner::loadGood()
{
    tuner::Point p;
    char *s = Config::getTunerGood();
    if (s && s[0]) {
        char *save = nullptr;
        char *tok = strtok_r(s, ",", &save);
        int k = 0;
        while (tok) {
            float v = strtof(tok, nullptr);
            if (k == 0) p.base = v;
            else if (k == 1) p.mv = (uint16_t) v;
            else if (k - 2 < tuner::MAX_CHIPS) p.trim[k - 2] = v;
            k++;
            tok = strtok_r(nullptr, ",", &save);
        }
        if (k < 2) p = tuner::Point{};
    }
    free(s);
    return p;
}

void AutoTuner::saveGood(const tuner::Point &p)
{
    char buf[128];
    if (!p.valid()) {
        Config::setTunerGood("");
        return;
    }
    int off = snprintf(buf, sizeof(buf), "%.2f,%u", p.base, p.mv);
    for (int i = 0; i < m_board->getAsicCount() && i < tuner::MAX_CHIPS && off < (int) sizeof(buf) - 10; i++) {
        off += snprintf(buf + off, sizeof(buf) - off, ",%.2f", p.trim[i]);
    }
    Config::setTunerGood(buf);
    ESP_LOGI(TAG, "saved proven point %s", buf);
}

bool AutoTuner::apply(const tuner::Point &target, tuner::Point &actual)
{
    Asic *asic = m_board->getAsics();
    const tuner::Point cur = m_core.current();
    actual = cur;
    if (!asic) return false;

    const int n = m_board->getAsicCount() < tuner::MAX_CHIPS ? m_board->getAsicCount() : tuner::MAX_CHIPS;
    const float absMax = (float) m_board->getAbsMaxAsicFrequency();
    bool clocksChange = false;
    for (int i = 0; i < n; i++) {
        if (fabsf(target.base + target.trim[i] - asic->getChipFrequency(i)) > 0.01f) clocksChange = true;
    }

    // 1. voltage up before any clock goes up (also a re-assert when nothing else changes)
    if (target.mv > cur.mv || (target.mv == cur.mv && !clocksChange)) {
        if (!m_board->setVoltage((float) target.mv / 1000.0f)) {
            ESP_LOGE(TAG, "voltage write %u mV failed: clocks left unchanged", target.mv);
            return false;
        }
        actual.mv = target.mv;
    }

    // 2. clocks, one chip at a time (each ramps in 6.25 MHz steps)
    bool clocksOk = true;
    for (int i = 0; i < n; i++) {
        float f = target.base + target.trim[i];
        if (absMax > 0 && f > absMax) f = absMax;
        if (fabsf(f - asic->getChipFrequency(i)) > 0.01f && !asic->setChipFrequency((uint8_t) i, f)) {
            ESP_LOGE(TAG, "chip %d clock write %.2f MHz failed", i, f);
            clocksOk = false;
        }
    }
    actual.base = target.base;
    for (int i = 0; i < n; i++) actual.trim[i] = asic->getChipFrequency(i) - target.base;

    // 3. voltage down only after every clock came down
    bool ok = clocksOk;
    if (target.mv < cur.mv) {
        if (!clocksOk) {
            ESP_LOGE(TAG, "keeping %u mV: not every clock write landed", cur.mv);
        } else if (m_board->setVoltage((float) target.mv / 1000.0f)) {
            actual.mv = target.mv;
        } else {
            ESP_LOGE(TAG, "voltage write %u mV failed", target.mv);
            ok = false;
        }
    }
    m_board->setRuntimeClocks((int) lroundf(actual.base), actual.mv);
    return ok;
}

void AutoTuner::release()
{
    // back to the manual settings: clocks per chip (ramped), voltage ordered like any other step
    m_board->loadSettings();
    tuner::Point manual;
    manual.base = (float) m_board->getAsicFrequency();
    manual.mv = (uint16_t) m_board->getAsicVoltageMillis();
    tuner::Point actual;
    apply(manual, actual);
    if (Asic *a = m_board->getAsics()) a->syncBroadcastFrequency(manual.base);
    POWER_MANAGEMENT_MODULE.markApplied((uint16_t) manual.base, manual.mv);
    m_board->setRuntimeClocks((int) manual.base, manual.mv);
    m_owns = false;
    m_begun = false;
    ESP_LOGI(TAG, "released: manual %.0f MHz / %u mV", manual.base, manual.mv);
}

void AutoTuner::forgetLearned()
{
    Guard g(m_mutex);
    m_core.forgetLearned();
    saveGood(tuner::Point{});
    m_core.clearLastGoodDirty();
    m_core.log((float) (esp_timer_get_time() / 1000000), "learned point cleared");
}

void AutoTuner::tick()
{
    if (!m_board) return;
    Guard g(m_mutex);

    if (m_core.wantsRelease()) {
        release();
        m_core.released();
        if (m_core.autoDisabled()) Config::setTunerU16(NVS_CONFIG_TUNER_ENABLED, 0);
        return;
    }
    if (!m_owns) return;
    if (!m_board->isInitialized()) return;

    if (!m_begun) {
        m_core.configure(m_core.config(), limits()); // fan overheat settings are loaded by now
        m_core.begin(running(), loadGood());
        m_begun = true;
    }

    const int64_t nowUs = esp_timer_get_time();
    tuner::Sample s;
    s.t = (float) (nowUs / 1000) / 1000.0f;
    s.nChips = m_board->getAsicCount() < tuner::MAX_CHIPS ? m_board->getAsicCount() : tuner::MAX_CHIPS;
    float total = 0;
    for (int i = 0; i < s.nChips; i++) {
        s.hash[i] = HASHRATE_MONITOR.getChipHashrate(i);
        s.err[i] = HASHRATE_MONITOR.getChipErrorRate(i);
        total += s.hash[i];
    }
    // An overheat or regulator fault cuts the rail without setting the shutdown flag, and the
    // per-chip hashrates keep their last values: any board error means hands off, no writes.
    s.hashing = !POWER_MANAGEMENT_MODULE.isShutdown() && SYSTEM_MODULE.getBoardError() == Board::Error::NONE && total > 0.0f;
    s.chipTempMax = POWER_MANAGEMENT_MODULE.getChipTempMax();
    s.vrTemp = POWER_MANAGEMENT_MODULE.getVRTemp();
    float fan = 0;
    for (int ch = 0; ch < m_board->getNumFans() && ch < 2; ch++) {
        float f = (float) POWER_MANAGEMENT_MODULE.getFanPerc(ch);
        if (f > fan) fan = f;
    }
    s.fanPct = fan;
    s.pin = POWER_MANAGEMENT_MODULE.getPower();
    s.iout = m_board->getIout();
    s.vout = m_board->getVout();

    const int seqBefore = m_core.eventSeq();
    tuner::Point target;
    if (m_core.tick(s, target)) {
        tuner::Point actual;
        bool ok = apply(target, actual);
        m_core.applied(actual, ok, s.t);
    }
    // print what the core decided
    const int seqAfter = m_core.eventSeq();
    for (int k = seqAfter - seqBefore - 1; k >= 0; k--) {
        if (k < m_core.eventCount()) ESP_LOGI(TAG, "%s", m_core.event(k).text);
    }
    if (m_core.wantsRelease()) return; // handled next tick

    const tuner::Point &cur = m_core.current();
    m_board->setRuntimeClocks((int) lroundf(cur.base), cur.mv);

    // persist the last proven point, at most every 10 minutes
    if (m_core.lastGoodDirty() && (m_lastPersistUs == 0 || nowUs - m_lastPersistUs > 600LL * 1000000)) {
        saveGood(m_core.lastGood());
        m_core.clearLastGoodDirty();
        m_lastPersistUs = nowUs;
    }
}

void AutoTuner::settingsJson(JsonObject o)
{
    Guard g(m_mutex);
    const tuner::Config &c = m_core.config();
    o["enabled"] = c.enabled;
    o["mode"] = c.mode;
    o["freqMin"] = c.freqMin;
    o["freqMax"] = c.freqMax;
    o["voltMin"] = c.voltMin;
    o["voltMax"] = c.voltMax;
    o["fanCap"] = c.fanCap;
    o["tempLimit"] = c.tempLimit;
    o["powerCap"] = c.powerCap;
}

void AutoTuner::boardLimitsJson(JsonObject o)
{
    if (!m_board) return;
    o["absMaxFrequency"] = m_board->getAbsMaxAsicFrequency();
    o["absMinCoreVoltage"] = m_board->getAbsMinAsicVoltageMillis();
    o["absMaxCoreVoltage"] = m_board->getAbsMaxAsicVoltageMillis();
    o["vrTripA"] = m_board->getVrCurrentLimitA();
    o["maxPowerW"] = m_board->getMaxPin();
    o["asicCount"] = m_board->getAsicCount();
    Asic *a = m_board->getAsics();
    o["smallCoreCount"] = a ? a->getSmallCoreCount() : 0;
    // measured power model: core W = k * mean clock (MHz) * V^2
    float fsum = 0;
    for (int i = 0; i < m_board->getAsicCount(); i++) fsum += m_board->getChipFrequency(i);
    const float fm = m_board->getAsicCount() ? fsum / m_board->getAsicCount() : 0;
    const float v = m_board->getVout(), pout = m_board->getPout();
    o["powerK"] = (fm > 0 && v > 0.5f && pout > 1) ? pout / (fm * v * v) : 0;
    o["inputOverheadW"] = POWER_MANAGEMENT_MODULE.getPower() - pout;
}

AutoTuner::Summary AutoTuner::summary()
{
    Guard g(m_mutex);
    Summary s;
    s.enabled = m_core.config().enabled && m_core.state() != tuner::ST_OFF;
    s.state = tuner::stateName(m_core.state());
    s.base = m_core.current().base;
    s.mv = m_core.current().mv;
    s.blocker = m_core.blocker() ? m_core.blocker() : "";
    return s;
}

void AutoTuner::lcdStatus(LcdStatus &o)
{
    Guard g(m_mutex);
    const float t = (float) (esp_timer_get_time() / 1000) / 1000.0f;
    const tuner::Config &c = m_core.config();
    o.enabled = c.enabled && m_core.state() != tuner::ST_OFF;
    o.autoDisabled = m_core.autoDisabled();
    o.mode = c.mode;
    o.state = tuner::stateName(m_core.state());
    o.phaseLeftSec = (int) m_core.phaseRemaining(t);
    const tuner::Point &cur = m_core.current();
    o.base = cur.base;
    o.mv = cur.mv;
    o.mvMeasured = (int) lroundf(m_board ? m_board->getVout() * 1000.0f : 0);
    const tuner::Point &good = m_core.lastGood();
    o.goodValid = good.valid();
    o.goodBase = good.base;
    o.goodMv = good.mv;
    o.blocker = m_core.blocker() ? m_core.blocker() : "";
    o.wFan = m_core.lastWindowFan();
    o.wPin = m_core.lastWindowPin();
    o.wTemp = m_core.lastWindowTemp();
    o.freqMin = c.freqMin;
    o.freqMax = c.freqMax;
    o.voltMin = c.voltMin;
    o.voltMax = c.voltMax;
    o.tempLimit = c.tempLimit;
    o.vrTempLimit = m_core.limits().vrTempLimit;
    o.eventCount = m_core.eventCount() < LcdStatus::MAX_EVENTS ? m_core.eventCount() : LcdStatus::MAX_EVENTS;
    for (int k = 0; k < o.eventCount; k++) {
        const float ago = t - (float) m_core.event(k).t;
        o.ev[k].agoSec = ago > 0 ? (uint32_t) ago : 0;
        snprintf(o.ev[k].text, sizeof(o.ev[k].text), "%s", m_core.event(k).text);
    }
}

void AutoTuner::statusJson(JsonObject o)
{
    Guard g(m_mutex);
    const float t = (float) (esp_timer_get_time() / 1000) / 1000.0f;
    const tuner::Config &c = m_core.config();
    o["enabled"] = c.enabled;
    o["mode"] = c.mode;
    o["state"] = tuner::stateName(m_core.state());
    o["phaseRemainingSec"] = (int) m_core.phaseRemaining(t);
    const tuner::Point &cur = m_core.current();
    o["base"] = cur.base;
    o["voltage"] = cur.mv;
    o["voltageMeasured"] = (int) lroundf(m_board ? m_board->getVout() * 1000.0f : 0);
    o["holds"] = m_core.holds();
    o["plateau"] = m_core.plateau();
    o["railLimited"] = m_core.railLimited();
    o["blocker"] = m_core.blocker();
    o["autoDisabled"] = m_core.autoDisabled();
    JsonObject w = o["window"].to<JsonObject>();
    w["fan"] = m_core.lastWindowFan();
    w["power"] = m_core.lastWindowPin();
    w["temp"] = m_core.lastWindowTemp();
    JsonArray chips = o["chips"].to<JsonArray>();
    for (int i = 0; i < m_core.nChips(); i++) {
        const tuner::ChipStat &cs = m_core.chip(i);
        JsonObject ch = chips.add<JsonObject>();
        ch["freq"] = m_board ? m_board->getChipFrequency(i) : cur.base + cur.trim[i];
        ch["trim"] = cur.trim[i];
        ch["ratio"] = cs.ratio;
        ch["errPct"] = cs.errPct;
        ch["status"] = cs.status;
    }
    const tuner::Point &good = m_core.lastGood();
    if (good.valid()) {
        JsonObject gj = o["lastGood"].to<JsonObject>();
        gj["base"] = good.base;
        gj["voltage"] = good.mv;
        JsonArray tr = gj["trims"].to<JsonArray>();
        for (int i = 0; i < m_core.nChips(); i++) tr.add(good.trim[i]);
    }
    JsonArray ev = o["events"].to<JsonArray>();
    for (int k = 0; k < m_core.eventCount(); k++) {
        JsonObject e = ev.add<JsonObject>();
        e["ago"] = (int) (t - (float) m_core.event(k).t);
        // cast: ArduinoJson treats a const char[N] as a literal (stored by pointer, all N-1 bytes)
        e["text"] = (const char *) m_core.event(k).text;
    }
    JsonObject th = o["thresholds"].to<JsonObject>();
    th["settleSec"] = (int) tuner::Core::SETTLE_S;
    th["measureSec"] = (int) tuner::Core::MEASURE_S;
    th["unstableRatio"] = tuner::Core::UNSTABLE_RATIO;
    th["unstableErrPct"] = tuner::Core::UNSTABLE_ERR;
    th["marginalRatio"] = tuner::Core::MARGINAL_RATIO;
    th["marginalErrPct"] = tuner::Core::MARGINAL_ERR;
    th["trimMin"] = tuner::Core::TRIM_MIN;
    th["trimMax"] = tuner::Core::TRIM_MAX;
}
