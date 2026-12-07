#pragma once
#include <stddef.h>
#include <stdint.h>
#include <pthread.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define HR_INTERVAL 5000

class Board;
class Asic;

template <size_t N> class Median {
    static_assert(N % 2 == 1, "Median requires odd window size");

    float m_buf[N]{};
    size_t m_idx = 0;

  public:
    explicit Median(float init = float{})
    {
        for (size_t i = 0; i < N; ++i)
            m_buf[i] = init;
    }

    float update(float value)
    {
        m_buf[m_idx] = value;
        m_idx = (m_idx + 1) % N;

        // copy to temp
        float tmp[N];
        for (size_t i = 0; i < N; ++i)
            tmp[i] = m_buf[i];

        // insertion sort (small N → fast)
        for (size_t i = 1; i < N; ++i) {
            float key = tmp[i];
            size_t j = i;
            while (j > 0 && tmp[j - 1] > key) {
                tmp[j] = tmp[j - 1];
                --j;
            }
            tmp[j] = key;
        }

        return tmp[N / 2];
    }
};


class HashrateMonitor {
  public:
    // Per-chip health, re-evaluated every HR_INTERVAL.
    //  - hashrate: 10-minute mean of the chip's nonce-counter rate against the mean of the
    //    OTHER chips (single-chip boards: against frequency x small cores). Per 5 s sample the
    //    rate swings about +-3%; over 120 samples the mean is good to about +-0.3%, so -3%
    //    is far outside noise.
    //  - shares: z-score of the chip's share count against an equal split since boot,
    //    z = (s - N/n) / sqrt(N * (1/n) * (1 - 1/n)). Only shortfalls are flagged.
    static constexpr int WINDOW = 120;          // samples (10 min at 5 s)
    static constexpr int ShareCap = 16;         // max ASICs evaluated
    static constexpr int WINDOW_MIN = 60;       // samples needed before the hashrate check applies
    static constexpr float HR_WARN_PCT = -3.0f;
    static constexpr float HR_CRIT_PCT = -5.0f;
    static constexpr float SHARE_WARN_Z = -3.5f; // checked continuously, so a little past 3 sigma
    static constexpr float SHARE_CRIT_Z = -5.0f;
    static constexpr float SHARE_MIN_EXPECTED = 50.0f; // per chip, before z is meaningful

    enum HealthReason : uint8_t { REASON_NONE = 0, REASON_HASHRATE = 1, REASON_SHARES = 2 };

    struct ChipHealth {
        float avg10m = 0.0f;        // GH/s, mean over the window
        uint16_t samples = 0;       // samples in the window
        float vsPeersPct = 0.0f;    // % vs the other chips' 10-min mean
        float vsExpectedPct = 0.0f; // % vs frequency x small cores
        float sharesZ = 0.0f;
        float shareExpPct = 0.0f;   // expected share of all shares (100/n unless chips run different clocks)
        float freq = 0.0f;          // MHz, this chip's clock
        uint8_t level = 0;          // 0 ok, 1 warn, 2 crit
        uint8_t reason = REASON_NONE;
    };

    bool getChipHealth(int nr, ChipHealth &out);

  private:
    // confirmed by long-term averages
    static constexpr double ERRATA_FACTOR = 1.046;
    char m_logBuffer[256] = {0};

    pthread_mutex_t m_mutex = PTHREAD_MUTEX_INITIALIZER;

    // Task + config
    uint32_t m_period_ms = 1000;

    int m_asicCount = 0;
    float *m_chipHashrate = nullptr;
    float m_smoothedHashrate = 0.0f;
    float m_hashrate = 0.0f;

    Median<5> m_median;

    int64_t *m_prevResponse = nullptr;
    uint32_t *m_prevCounter = nullptr;

    float *m_window = nullptr; // [m_asicCount][WINDOW] ring of per-chip samples
    float *m_wnorm = nullptr;  // same ring, each sample divided by what the chip's clock should give
    double *m_fsec = nullptr;  // per chip: integral of clock over time, weights the expected share split
    int m_winPos = 0;
    int m_winFill = 0;
    ChipHealth *m_health = nullptr;
    void updateHealth();
    // per-chip hardware error hashrate (GH/s), same delta mechanism as hashrate
    float *m_chipErrorRate = nullptr;
    int64_t *m_prevErrorResponse = nullptr;
    uint32_t *m_prevErrorCounter = nullptr;

    // Task plumbing
    static void taskWrapper(void *pv);
    void taskLoop();

    // Cycle helpers
    void publishTotalIfComplete();

    // Dependencies
    Board *m_board = nullptr;
    Asic *m_asic = nullptr;

    void setChipHashrate(int nr, float temp);
    void setChipErrorRate(int nr, float ghs);
    float getTotalChipHashrate();

  public:
    float getChipHashrate(int nr);
    HashrateMonitor();

    // Start the background task. period_ms = cadence of measurements,
    // window_ms = measurement window length before READ, settle_ms = RX settle time after READ.
    bool start(Board *board, Asic *asic);

    // Called from RX dispatcher for each register reply.
    // 'counterNow' is the 32-bit counter (host-endian).
    void onRegisterReply(uint8_t asic_idx, uint32_t counterNow);

    // Called from RX dispatcher for each 0x4C hardware-error-count reply.
    void onErrorReply(uint8_t asic_idx, uint32_t counterNow);

    // Per-chip accessor for the v2 dashboard (getChipHashrate is declared above).
    float getChipErrorRate(int nr);

    float getSmoothedTotalChipHashrate() {
      return m_smoothedHashrate;
    }

    float getHashrate() {
      return m_hashrate;
    }

    // CAN slave hashrate accumulator.
    // Master calls this whenever telemetry arrives from slaves.
    void setExternalHashrate(float ghs) {
        m_externalHashrate = ghs;
    }

    float getExternalHashrate() {
        return m_externalHashrate;
    }

  private:
    float m_externalHashrate = 0.0f;
};
