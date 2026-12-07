#pragma once

#include <stdint.h>

#include "ArduinoJson.h"
#include "freertos/FreeRTOS.h"

// Lightweight share-path timing for the web UI.
//
//   job latency     : stratum line received (mining.notify) -> first job sent to the ASICs
//   nonce -> submit : ASIC result dequeued -> mining.submit written to the socket
//   submit -> accept: mining.submit written -> pool result received. Stratum V1 pairs
//                     the result with its submit by JSON-RPC id; V2 acks come back in
//                     submit order, so V2 pairs with the oldest open submit.
//
// Each metric keeps the last value and an EWMA (alpha 1/8). Writers are the stratum,
// create_jobs and asic_result tasks; the HTTP handler only reads, so a spinlock per
// update is enough.
class ShareMetrics {
  public:
    static constexpr int MAX_POOLS = 2;
    static constexpr int MAX_ASICS = 16;
    static constexpr int FIFO_LEN = 16;

    struct Stat {
        float last = 0.0f;
        float avg = 0.0f;
        uint32_t count = 0;
        void add(float v)
        {
            last = v;
            avg = count ? avg + (v - avg) / 8.0f : v;
            count++;
        }
    };

    // stratum task: a JSON-RPC line arrived from the pool
    void lineReceived(int pool);
    // stratum manager: that line was a mining.notify
    void notifyReceived(int pool);
    // create_jobs task: work from a new notify went out to the ASICs
    void jobSent(int pool);

    // asic_result task
    void nonceSubmitted(int64_t resultUs);
    void asicShare(int asic, double diff);

    // stratum manager
    // id: the mining.submit JSON-RPC id (V1), or -1 to pair in order (V2)
    void submitSent(int pool, int id);
    // returns the submit -> response time in ms, or -1 when the matching submit isn't known
    float shareResponse(int pool, int id, bool accepted);
    void poolReconnected(int pool);

    void toJson(JsonObject obj, int asicCount);
    // per-pool stratum response time (mining.submit -> result), what AxeOS calls "response time"
    void poolResponseJson(int pool, JsonObject obj);
    float getResponseAvgMs(int pool);
    // esp_timer time of the last accepted share (0 = none yet), for the LCD
    int64_t getLastAcceptUs();
    double getAsicBestDiff(int asic);

  private:
    portMUX_TYPE m_lock = portMUX_INITIALIZER_UNLOCKED;

    int64_t m_lineRxUs[MAX_POOLS] = {};
    int64_t m_notifyRxUs[MAX_POOLS] = {};

    struct Pending {
        int32_t id = 0;
        int64_t us = 0; // 0 = free slot
    };
    Pending m_pending[MAX_POOLS][FIFO_LEN] = {};

    int64_t m_lastAcceptUs = 0;
    int64_t m_lastRejectUs = 0;

    double m_asicBest[MAX_ASICS] = {};

    Stat m_job, m_nonce, m_submit;
    Stat m_submitPool[MAX_POOLS];
};

extern ShareMetrics SHARE_METRICS;
