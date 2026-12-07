#include "share_metrics.h"

#include <math.h>

#include "esp_timer.h"

ShareMetrics SHARE_METRICS;

static inline bool poolOk(int pool)
{
    return pool >= 0 && pool < ShareMetrics::MAX_POOLS;
}

void ShareMetrics::lineReceived(int pool)
{
    if (!poolOk(pool)) return;
    m_lineRxUs[pool] = esp_timer_get_time();
}

void ShareMetrics::notifyReceived(int pool)
{
    if (!poolOk(pool)) return;
    portENTER_CRITICAL(&m_lock);
    m_notifyRxUs[pool] = m_lineRxUs[pool];
    portEXIT_CRITICAL(&m_lock);
}

void ShareMetrics::jobSent(int pool)
{
    if (!poolOk(pool)) return;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&m_lock);
    int64_t rx = m_notifyRxUs[pool];
    m_notifyRxUs[pool] = 0; // count each notify once
    // ignore stale stamps (e.g. a notify that never produced a job before a reconnect)
    if (rx && now > rx && (now - rx) < 5000000) {
        m_job.add((now - rx) / 1000.0f);
    }
    portEXIT_CRITICAL(&m_lock);
}

void ShareMetrics::nonceSubmitted(int64_t resultUs)
{
    int64_t now = esp_timer_get_time();
    if (now <= resultUs) return;
    portENTER_CRITICAL(&m_lock);
    m_nonce.add((now - resultUs) / 1000.0f);
    portEXIT_CRITICAL(&m_lock);
}

void ShareMetrics::asicShare(int asic, double diff)
{
    if (asic < 0 || asic >= MAX_ASICS) return;
    portENTER_CRITICAL(&m_lock);
    if (diff > m_asicBest[asic]) m_asicBest[asic] = diff;
    portEXIT_CRITICAL(&m_lock);
}

void ShareMetrics::submitSent(int pool, int id)
{
    if (!poolOk(pool)) return;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&m_lock);
    // free slot, else overwrite the oldest so timings stay current
    int slot = 0;
    for (int k = 0; k < FIFO_LEN; k++) {
        if (!m_pending[pool][k].us) { slot = k; break; }
        if (m_pending[pool][k].us < m_pending[pool][slot].us) slot = k;
    }
    m_pending[pool][slot].id = id;
    m_pending[pool][slot].us = now;
    portEXIT_CRITICAL(&m_lock);
}

float ShareMetrics::shareResponse(int pool, int id, bool accepted)
{
    if (!poolOk(pool)) return -1.0f;
    int64_t now = esp_timer_get_time();
    float ms = -1.0f;
    portENTER_CRITICAL(&m_lock);
    if (accepted) m_lastAcceptUs = now; else m_lastRejectUs = now;
    // V1: the submit with this id. V2 (id < 0): the oldest open submit.
    int hit = -1;
    for (int k = 0; k < FIFO_LEN; k++) {
        const Pending &e = m_pending[pool][k];
        if (!e.us) continue;
        if (id >= 0 ? e.id == id : (hit < 0 || e.us < m_pending[pool][hit].us)) {
            hit = k;
            if (id >= 0) break;
        }
    }
    if (hit >= 0) {
        int64_t sent = m_pending[pool][hit].us;
        m_pending[pool][hit].us = 0;
        if (now > sent && (now - sent) < 30000000) {
            ms = (now - sent) / 1000.0f;
            m_submit.add(ms);
            m_submitPool[pool].add(ms);
        }
    }
    // drop submits that never got an answer (older than 30 s) so they can't linger
    for (int k = 0; k < FIFO_LEN; k++) {
        if (m_pending[pool][k].us && now - m_pending[pool][k].us > 30000000) m_pending[pool][k].us = 0;
    }
    portEXIT_CRITICAL(&m_lock);
    return ms;
}

void ShareMetrics::poolResponseJson(int pool, JsonObject o)
{
    if (!poolOk(pool)) return;
    portENTER_CRITICAL(&m_lock);
    Stat st = m_submitPool[pool];
    portEXIT_CRITICAL(&m_lock);
    if (!st.count) return; // empty until the first share comes back
    o["last"] = roundf(st.last * 10.0f) / 10.0f;
    o["avg"] = roundf(st.avg * 10.0f) / 10.0f;
    o["count"] = st.count;
}

int64_t ShareMetrics::getLastAcceptUs()
{
    portENTER_CRITICAL(&m_lock);
    const int64_t v = m_lastAcceptUs;
    portEXIT_CRITICAL(&m_lock);
    return v;
}

float ShareMetrics::getResponseAvgMs(int pool)
{
    if (!poolOk(pool)) return 0.0f;
    portENTER_CRITICAL(&m_lock);
    float v = m_submitPool[pool].count ? m_submitPool[pool].avg : 0.0f;
    portEXIT_CRITICAL(&m_lock);
    return v;
}

void ShareMetrics::poolReconnected(int pool)
{
    if (!poolOk(pool)) return;
    portENTER_CRITICAL(&m_lock);
    for (int k = 0; k < FIFO_LEN; k++) m_pending[pool][k].us = 0;
    m_notifyRxUs[pool] = 0;
    portEXIT_CRITICAL(&m_lock);
}

double ShareMetrics::getAsicBestDiff(int asic)
{
    if (asic < 0 || asic >= MAX_ASICS) return 0.0;
    return m_asicBest[asic];
}

void ShareMetrics::toJson(JsonObject obj, int asicCount)
{
    Stat job, nonce, submit;
    int64_t lastAccept, lastReject;
    portENTER_CRITICAL(&m_lock);
    job = m_job;
    nonce = m_nonce;
    submit = m_submit;
    lastAccept = m_lastAcceptUs;
    lastReject = m_lastRejectUs;
    portEXIT_CRITICAL(&m_lock);

    int64_t now = esp_timer_get_time();
    auto put = [](JsonObject o, const Stat &s) {
        if (!s.count) return; // leave the object empty until there is a sample
        o["last"] = roundf(s.last * 10.0f) / 10.0f;
        o["avg"] = roundf(s.avg * 10.0f) / 10.0f;
        o["count"] = s.count;
    };
    put(obj["jobLatencyMs"].to<JsonObject>(), job);
    put(obj["nonceToSubmitMs"].to<JsonObject>(), nonce);
    put(obj["submitToAcceptMs"].to<JsonObject>(), submit);
    obj["lastAcceptAgeSec"] = lastAccept ? (int32_t) ((now - lastAccept) / 1000000) : -1;
    obj["lastRejectAgeSec"] = lastReject ? (int32_t) ((now - lastReject) / 1000000) : -1;
}
