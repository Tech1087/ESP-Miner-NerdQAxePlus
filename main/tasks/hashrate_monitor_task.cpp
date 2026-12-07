#include "global_state.h"
#include "hashrate_monitor_task.h"
#include "boards/board.h"
#include "esp_log.h"
#include <math.h>
#include "history.h"
#include "macros.h"
#include "mining.h"
#include "utils.h"

static const char *HR_TAG = "hashrate_monitor";
static constexpr uint8_t REG_NONCE_TOTAL_CNT = 0x90;
static constexpr uint8_t REG_HW_ERROR_CNT    = 0x4C;

HashrateMonitor::HashrateMonitor()
{}

bool HashrateMonitor::start(Board *board, Asic *asic)
{
    m_board = board;
    m_asic = asic;
    m_period_ms = HR_INTERVAL;

    if (!m_board || !m_asic) {
        ESP_LOGE(HR_TAG, "start(): missing dependencies (board=%p, asic=%p)", (void *) m_board, (void *) m_asic);
        return false;
    }

    m_asicCount = board->getAsicCount();

    m_chipHashrate = new float[m_asicCount]();

    m_prevResponse = new int64_t[m_asicCount]();
    m_prevCounter = new uint32_t[m_asicCount]();

    m_window = new float[m_asicCount * WINDOW]();
    m_wnorm = new float[m_asicCount * WINDOW]();
    m_fsec = new double[m_asicCount]();
    m_health = new ChipHealth[m_asicCount]();
    m_chipErrorRate = new float[m_asicCount]();
    m_prevErrorResponse = new int64_t[m_asicCount]();
    m_prevErrorCounter = new uint32_t[m_asicCount]();


    xTaskCreatePSRAM(&HashrateMonitor::taskWrapper, "hr_monitor", 6144, (void *) this, 10, NULL);
    ESP_LOGI(HR_TAG, "started (period=%lums)", m_period_ms);
    return true;
}

void HashrateMonitor::setChipHashrate(int nr, float temp) {
    if (nr < 0 || nr >= m_asicCount) {
        return;
    }
    m_chipHashrate[nr] = temp;
}

float HashrateMonitor::getChipHashrate(int nr) {
    if (nr < 0 || nr >= m_asicCount) {
        return 0.0f;
    }
    return m_chipHashrate[nr];
}

void HashrateMonitor::setChipErrorRate(int nr, float ghs) {
    if (nr < 0 || nr >= m_asicCount) {
        return;
    }
    m_chipErrorRate[nr] = ghs;
}

float HashrateMonitor::getChipErrorRate(int nr) {
    if (nr < 0 || nr >= m_asicCount) {
        return 0.0f;
    }
    return m_chipErrorRate[nr];
}

float HashrateMonitor::getTotalChipHashrate() {
    float total = 0.0f;
    for (int i=0;i < m_asicCount; i++) {
        total += m_chipHashrate[i];
    }
    return total;
}

void HashrateMonitor::taskWrapper(void *pv)
{
    auto *self = static_cast<HashrateMonitor *>(pv);
    self->taskLoop();
}

void HashrateMonitor::publishTotalIfComplete()
{
    size_t offset = 0;

    Board* board = SYSTEM_MODULE.getBoard();

    // Iterate through each ASIC and append its count to the log message
    for (int i = 0; i < board->getAsicCount(); i++) {
        offset += snprintf(m_logBuffer + offset, sizeof(m_logBuffer) - offset, "%.2fGH/s / ", getChipHashrate(i));
    }
    if (offset >= 2) {
        m_logBuffer[offset - 2] = 0; // remove trailing slash
    }

    // apply slight 3 tap median filter to remove weird outliers
    m_hashrate = m_median.update(getTotalChipHashrate());

    ESP_LOGI(HR_TAG, "chip hashrates: %s (total: %.3fGH/s)", m_logBuffer, m_hashrate);

    updateHealth();
}

void HashrateMonitor::updateHealth()
{
    if (!m_window || !m_health || m_asicCount <= 0) {
        return;
    }
    const int n = m_asicCount;

    // expected per-chip rate from each chip's own clock (the auto-tuner may trim chips): MHz x small cores / 1000 = GH/s
    float expected[ShareCap] = {};
    float freq[ShareCap] = {};
    const float cores = (m_board && m_board->getAsics()) ? (float) m_board->getAsics()->getSmallCoreCount() : 0.0f;
    for (int i = 0; i < n && i < ShareCap; i++) {
        freq[i] = m_board ? m_board->getChipFrequency(i) : 0.0f;
        expected[i] = freq[i] * cores / 1000.0f;
    }

    History *history = SYSTEM_MODULE.getHistory();
    uint32_t shares[ShareCap] = {};
    uint64_t totalShares = 0;
    for (int i = 0; i < n && i < ShareCap; i++) {
        shares[i] = history ? history->getAsicShares(i) : 0;
        totalShares += shares[i];
    }

    PThreadGuard g(m_mutex);

    // push this cycle's sample for every chip (a chip whose register reply was missed keeps its last value)
    double fsum = 0.0;
    for (int i = 0; i < n; i++) {
        m_window[i * WINDOW + m_winPos] = m_chipHashrate[i];
        m_wnorm[i * WINDOW + m_winPos] = (i < ShareCap && expected[i] > 0.0f) ? m_chipHashrate[i] / expected[i] : 0.0f;
        if (i < ShareCap) m_fsec[i] += (double) freq[i] * (double) m_period_ms / 1000.0;
        fsum += m_fsec[i];
    }
    m_winPos = (m_winPos + 1) % WINDOW;
    if (m_winFill < WINDOW) m_winFill++;

    float avg[ShareCap] = {}, norm[ShareCap] = {};
    float normSum = 0.0f;
    for (int i = 0; i < n && i < ShareCap; i++) {
        float s = 0.0f, r = 0.0f;
        for (int k = 0; k < m_winFill; k++) {
            s += m_window[i * WINDOW + k];
            r += m_wnorm[i * WINDOW + k];
        }
        avg[i] = m_winFill ? s / (float) m_winFill : 0.0f;
        norm[i] = m_winFill ? r / (float) m_winFill : 0.0f;
        normSum += norm[i];
    }

    for (int i = 0; i < n && i < ShareCap; i++) {
        ChipHealth &hl = m_health[i];
        hl.avg10m = avg[i];
        hl.samples = (uint16_t) m_winFill;
        hl.freq = freq[i];
        hl.vsExpectedPct = expected[i] > 0.0f ? (norm[i] - 1.0f) * 100.0f : 0.0f;

        // compare against the other chips at equal clocks: each chip's hashrate over what its clock should give
        float ref = n > 1 ? (normSum - norm[i]) / (float) (n - 1) : 1.0f;
        hl.vsPeersPct = ref > 0.0f ? (norm[i] / ref - 1.0f) * 100.0f : 0.0f;

        // share split weighted by each chip's clock over time (an even split while all clocks match)
        const float p = fsum > 0.0 ? (float) (m_fsec[i] / fsum) : (n ? 1.0f / (float) n : 0.0f);
        const float e = (float) totalShares * p;
        const float sd = sqrtf((float) totalShares * p * (1.0f - p));
        hl.shareExpPct = p * 100.0f;
        hl.sharesZ = (e >= SHARE_MIN_EXPECTED && sd > 0.0f) ? ((float) shares[i] - e) / sd : 0.0f;

        uint8_t hrLevel = 0, shLevel = 0;
        // ref <= 0: the board is not hashing (no job yet, shutdown) - nothing to compare
        if (m_winFill >= WINDOW_MIN && ref > 0.0f) {
            if (hl.vsPeersPct <= HR_CRIT_PCT) hrLevel = 2;
            else if (hl.vsPeersPct <= HR_WARN_PCT) hrLevel = 1;
        }
        if (hl.sharesZ <= SHARE_CRIT_Z) shLevel = 2;
        else if (hl.sharesZ <= SHARE_WARN_Z) shLevel = 1;

        uint8_t level = hrLevel > shLevel ? hrLevel : shLevel;
        uint8_t reason = level == 0 ? REASON_NONE : (hrLevel >= shLevel ? REASON_HASHRATE : REASON_SHARES);

        if (level != hl.level) {
            static const char *names[] = {"ok", "drift", "check"};
            if (level > hl.level) {
                ESP_LOGW(HR_TAG, "ASIC %d %s: 10-min hashrate %.1f GH/s (%+.1f%% vs other chips), shares %lu (z %.1f)",
                         i, names[level], hl.avg10m, hl.vsPeersPct, (unsigned long) shares[i], hl.sharesZ);
            } else {
                ESP_LOGI(HR_TAG, "ASIC %d back to %s (%+.1f%% vs other chips, z %.1f)", i, names[level], hl.vsPeersPct, hl.sharesZ);
            }
        }
        hl.level = level;
        hl.reason = reason;
    }
}

bool HashrateMonitor::getChipHealth(int nr, ChipHealth &out)
{
    if (!m_health || nr < 0 || nr >= m_asicCount) {
        return false;
    }
    PThreadGuard g(m_mutex);
    out = m_health[nr];
    return true;
}

void HashrateMonitor::taskLoop()
{
    // Small startup delay
    vTaskDelay(pdMS_TO_TICKS(4000));

    // Send broadcast RESET for counter register once
    m_asic->resetCounter(REG_NONCE_TOTAL_CNT);

    TickType_t lastWake = xTaskGetTickCount();
    while (1) {
        if (POWER_MANAGEMENT_MODULE.isShutdown()) {
            ESP_LOGW(HR_TAG, "suspended");
            vTaskSuspend(NULL);
        }

        if (!m_board || !m_asic) {
            vTaskDelay(pdMS_TO_TICKS(m_period_ms));
            continue;
        }

        // Read the counters one at a time. Two READ_ALL bursts must NOT overlap:
        // a second READ_ALL sent while the first is still streaming truncates the
        // remaining replies (only chip 0 survives). Give each its own settle window.
        m_asic->readCounter(REG_NONCE_TOTAL_CNT);
        vTaskDelay(pdMS_TO_TICKS(500));

        m_asic->readCounter(REG_HW_ERROR_CNT);
        vTaskDelay(pdMS_TO_TICKS(500));

        publishTotalIfComplete();

        // apply a slight smoothing
        if (!m_smoothedHashrate) {
            m_smoothedHashrate = m_hashrate;
        }

        m_smoothedHashrate = 0.5f * m_smoothedHashrate + 0.5f * m_hashrate;

        vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(m_period_ms));
    }
}

void HashrateMonitor::onRegisterReply(uint8_t asic_idx, uint32_t counterNow)
{
    if (asic_idx >= m_asicCount) {
        ESP_LOGE(HR_TAG, "respnse for invalid asic %d", (int) asic_idx);
        return;
    }

    int64_t now = esp_timer_get_time();

    // first response
    if (!m_prevResponse[asic_idx]) {
        m_prevResponse[asic_idx] = now;
        m_prevCounter[asic_idx] = counterNow;
        return;
    }

    int64_t timeDelta = now - m_prevResponse[asic_idx];
    uint32_t counterDelta = counterNow - m_prevCounter[asic_idx];

    double chip_ghs = (double) counterDelta * (double) 0x100000000uLL / (double) timeDelta / 1000.0;
//    ESP_LOGE("XXX", "m_prevResponse[%d]=%lld now=%lld m_prevCounter[%d]=%lu counterNow=%lu timeDelta=%llu counterDelta=%lu chip_ghs=%.3f",
//        (int) asic_idx, m_prevResponse[asic_idx], now, (int) asic_idx, m_prevCounter[asic_idx], counterNow, timeDelta, counterDelta, chip_ghs);

    setChipHashrate(asic_idx, chip_ghs);

    m_prevCounter[asic_idx] = counterNow;
    m_prevResponse[asic_idx] = now;
}

void HashrateMonitor::onErrorReply(uint8_t asic_idx, uint32_t counterNow)
{
    if (asic_idx >= m_asicCount) {
        ESP_LOGE(HR_TAG, "error response for invalid asic %d", (int) asic_idx);
        return;
    }

    int64_t now = esp_timer_get_time();

    // first response: establish baseline (the 0x4C error counter is cumulative
    // and not reset, so the first delta is taken from here on)
    if (!m_prevErrorResponse[asic_idx]) {
        m_prevErrorResponse[asic_idx] = now;
        m_prevErrorCounter[asic_idx] = counterNow;
        return;
    }

    int64_t timeDelta = now - m_prevErrorResponse[asic_idx];       // microseconds
    uint32_t counterDelta = counterNow - m_prevErrorCounter[asic_idx]; // wraparound-safe

    // The 0x4C error counter increments in the same 2^32-hashes-per-count unit
    // as the 0x90 nonce counter, so we convert it to a hashrate with the exact
    // same formula used for the valid hashrate. The result is the real "error
    // hashrate" in GH/s, comparable to getChipHashrate(): total = valid + error.
    double err_ghs = (timeDelta > 0)
        ? ((double) counterDelta * (double) 0x100000000uLL / (double) timeDelta / 1000.0)
        : 0.0;
    setChipErrorRate(asic_idx, (float) err_ghs);

    m_prevErrorCounter[asic_idx] = counterNow;
    m_prevErrorResponse[asic_idx] = now;
}
