#include "stratum_task_gbt.h"

#include <stdarg.h>
#include <string.h>

#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"

#include "boards/board.h"
#include "global_state.h"
#include "macros.h"
#include "stratum_manager.h"
#include "utils.h"

// ---------------------------------------------------------------- HTTP to the node

namespace {

// The node's JSON-RPC over plain HTTP (esp_http_client), one request per call.
class HttpRpc : public gbt::Rpc {
  public:
    HttpRpc(const char *ip, uint16_t port, const std::string &credentials)
    {
        snprintf(m_url, sizeof(m_url), strchr(ip, ':') ? "http://[%s]:%u/" : "http://%s:%u/", ip, (unsigned) port);
        m_auth = gbt::basicAuth(credentials);
    }

    gbt::Fail post(size_t len, const gbt::BodyWriter &body, gbt::Sink &sink, int &status) override
    {
        status = 0;
        esp_http_client_config_t cfg = {};
        cfg.url = m_url;
        cfg.method = HTTP_METHOD_POST;
        cfg.timeout_ms = 30000;
        cfg.disable_auto_redirect = true;
        cfg.buffer_size = 4096;
        cfg.buffer_size_tx = 1024;
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (!c) return gbt::Fail::Connect;
        esp_http_client_set_header(c, "Authorization", m_auth.c_str());
        esp_http_client_set_header(c, "Content-Type", "application/json");
        gbt::Fail result = gbt::Fail::None;
        if (esp_http_client_open(c, (int) len) != ESP_OK) {
            result = gbt::Fail::Connect;
        } else if (!body([&](const char *p, size_t n) {
                       while (n) {
                           int w = esp_http_client_write(c, p, (int) n);
                           if (w <= 0) return false;
                           p += w;
                           n -= (size_t) w;
                       }
                       return true;
                   })) {
            result = gbt::Fail::Connect;
        } else {
            int64_t contentLength = esp_http_client_fetch_headers(c);
            status = esp_http_client_get_status_code(c);
            if (contentLength < 0) {
                result = gbt::Fail::Read;
            } else if (status != 200 && status != 500) {
                // 401: wrong rpcuser:rpcpassword; 403: rpcallowip / rpcwhitelist
                result = gbt::Fail::Http;
            } else {
                sink.begin((size_t) contentLength);
                // a PSRAM buffer: 4 KB per read keeps the task stack small
                char *buf = (char *) MALLOC(4096);
                if (!buf) {
                    result = gbt::Fail::Memory;
                } else {
                    while (true) {
                        int n = esp_http_client_read(c, buf, 4096);
                        if (n < 0) { result = gbt::Fail::Read; break; }
                        if (n == 0) {
                            if (!esp_http_client_is_complete_data_received(c)) result = gbt::Fail::Read;
                            break;
                        }
                        if (!sink.data((const uint8_t *) buf, (size_t) n)) { result = gbt::Fail::Answer; break; }
                    }
                    FREE(buf);
                }
            }
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        return result;
    }

  private:
    char m_url[80];
    std::string m_auth;
};

struct SubmitJob {
    std::shared_ptr<gbt::Work> work;
    std::vector<uint8_t> head;
    gbt::Hash hash;
};

// extranonce1 of a Bitcoin Core connection: the last three MAC bytes and the pool, so
// miners mining to the same address (or both pools of one miner) never hash the same coinbase
std::vector<uint8_t> extranonce1(int pool)
{
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    return {mac[3], mac[4], mac[5], (uint8_t) pool};
}

} // namespace

bool StratumTaskGbt::NodeAddress::connect(const char *, const char *ipStr, uint16_t p)
{
    snprintf(ip, sizeof(ip), "%s", ipStr ? ipStr : "");
    port = p;
    return ip[0] != 0;
}

// ---------------------------------------------------------------- the pool-manager side

class StratumTaskGbt::Hooks : public gbt::Hooks {
  public:
    explicit Hooks(StratumTaskGbt &t) : m_t(t) {}

    bool exitRequested() override
    {
        return m_t.m_reconnect || m_t.m_stopFlag || POWER_MANAGEMENT_MODULE.isShutdown();
    }

    void nodeAnswered() override
    {
        int64_t now = esp_timer_get_time();
        // the stratum watchdog's sign of life (a pool's share answers do that otherwise)
        m_t.m_manager->m_lastSubmitResponseTimestamp = now;
        std::lock_guard<std::mutex> g(m_t.m_statusMutex);
        m_t.m_status.nodeUs = now;
    }

    uint64_t nowMs() override { return (uint64_t) (esp_timer_get_time() / 1000); }
    void sleepMs(uint32_t ms) override { vTaskDelay(pdMS_TO_TICKS(ms)); }

    void pollMode(bool longPoll) override
    {
        std::lock_guard<std::mutex> g(m_t.m_statusMutex);
        m_t.m_status.longPoll = longPoll;
    }

    void job(const gbt::Work &w, uint32_t jobId, bool clean, double networkDiff, uint32_t fetchMs) override
    {
        m_t.m_manager->gbtJob(m_t.m_index, w, jobId, clean, networkDiff);
        {
            std::lock_guard<std::mutex> g(m_t.m_statusMutex);
            Status &s = m_t.m_status;
            s.emptyJob = fetchMs == 0;
            s.height = w.tpl->height;
            s.txCount = (uint32_t) w.tpl->txCount();
            s.fees = w.tpl->fees();
            s.coinbaseValue = w.tpl->coinbaseValue;
            s.templateKb = (uint32_t) (w.tpl->dataLen() / 1024);
            s.templateUs = esp_timer_get_time();
            if (fetchMs) s.fetchMs = fetchMs;
        }
        // connected from the first work, as a pool is from its first mining.notify
        if (!m_t.m_isConnected) {
            m_t.connectedCallback();
            m_t.m_isConnected = true;
        }
    }

    void log(int level, const char *fmt, ...) override
    {
        char buf[200];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (level == 0) ESP_LOGE(m_t.m_tag, "%s", buf);
        else if (level == 1) ESP_LOGW(m_t.m_tag, "%s", buf);
        else ESP_LOGI(m_t.m_tag, "%s", buf);
    }

  private:
    StratumTaskGbt &m_t;
};

// ---------------------------------------------------------------- task

StratumTaskGbt::StratumTaskGbt(StratumManager *manager, int index) : StratumTaskBase(manager, index) {}

StratumTaskGbt::Status StratumTaskGbt::getStatus()
{
    std::lock_guard<std::mutex> g(m_statusMutex);
    return m_status;
}

void StratumTaskGbt::protocolLoop()
{
    m_firstJob = true;
    m_validNotify = false;

    if (!m_config->isGBT()) {
        // the protocol was changed in the settings: the task type changes with the restart
        std::lock_guard<std::mutex> g(m_statusMutex);
        m_status.active = false;
        snprintf(m_status.lastError, sizeof(m_status.lastError), "protocol changed: restart to apply");
        vTaskDelay(pdMS_TO_TICKS(5000));
        return;
    }

    std::string user = m_config->getUser() ? m_config->getUser() : "";
    std::string address = gbt::payoutAddress(user);
    std::vector<uint8_t> payout = gbt::payoutScript(address);
    m_credentials = m_config->getPassword() ? m_config->getPassword() : "";
    {
        std::lock_guard<std::mutex> g(m_statusMutex);
        m_status = Status();
        snprintf(m_status.payout, sizeof(m_status.payout), "%s", address.c_str());
    }
    if (payout.empty()) {
        ESP_LOGE(m_tag, "GBT: '%s' is not a Bitcoin payout address (user field)", address.c_str());
        std::lock_guard<std::mutex> g(m_statusMutex);
        snprintf(m_status.lastError, sizeof(m_status.lastError), "not a payout address: %s", address.c_str());
        vTaskDelay(pdMS_TO_TICKS(20000));
        return;
    }
    if (m_credentials.find(':') == std::string::npos) {
        ESP_LOGE(m_tag, "GBT: the password must be rpcuser:rpcpassword");
        std::lock_guard<std::mutex> g(m_statusMutex);
        snprintf(m_status.lastError, sizeof(m_status.lastError), "password must be rpcuser:rpcpassword");
        vTaskDelay(pdMS_TO_TICKS(20000));
        return;
    }

    // one submitter per pool, created once: a block (megabytes) is streamed to the node
    // off the ASIC result task
    if (!m_submitQueue) {
        m_submitQueue = xQueueCreate(2, sizeof(SubmitJob *));
        xTaskCreatePSRAM(submitterWrapper, m_index ? "gbt submit (sec)" : "gbt submit (pri)", 12288, this, 5, NULL);
    }

    Board *board = SYSTEM_MODULE.getBoard();
    std::string tag = std::string("/") + (board ? board->getDeviceModel() : "NerdQX") + "/";
    m_session.reset(payout, extranonce1(m_index), tag);

    {
        std::lock_guard<std::mutex> g(m_statusMutex);
        m_status.active = true;
    }
    ESP_LOGI(m_tag, "GBT: solo mining to %s via Bitcoin Core at %s:%u", address.c_str(), m_node.ip, (unsigned) m_node.port);

    HttpRpc rpc(m_node.ip, m_node.port, m_credentials);
    Hooks hooks(*this);
    gbt::FailInfo fi;
    gbt::Fail f = gbt::run(rpc, hooks, m_session, fi);

    {
        std::lock_guard<std::mutex> g(m_statusMutex);
        m_status.active = false;
        if (f != gbt::Fail::None) {
            if (fi.fail == gbt::Fail::Http && fi.http == 401) snprintf(m_status.lastError, sizeof(m_status.lastError), "401: wrong rpcuser:rpcpassword");
            else if (fi.fail == gbt::Fail::Http && fi.http == 403) snprintf(m_status.lastError, sizeof(m_status.lastError), "403: call not allowed (rpcwhitelist)");
            else snprintf(m_status.lastError, sizeof(m_status.lastError), "%s%s%s", gbt::failName(fi.fail), fi.message.empty() ? "" : ": ", fi.message.c_str());
        }
    }
    if (f != gbt::Fail::None) {
        ESP_LOGE(m_tag, "GBT: %s (HTTP %d) %s", gbt::failName(fi.fail), fi.http, fi.message.c_str());
    }
    // the templates take megabytes: drop them now (a block being submitted keeps its own)
    m_session.reset(payout, extranonce1(m_index), tag);
}

void StratumTaskGbt::submitShare(const char *jobid, const char *extranonce_2, const uint32_t ntime, const uint32_t nonce,
                                 const uint32_t version_rolled, const uint32_t version_base)
{
    (void) version_base;
    std::shared_ptr<gbt::Work> work;
    SubmitJob *job = new SubmitJob();
    gbt::SubmitResult r = gbt::checkShare(m_session, jobid, extranonce_2, ntime, nonce, version_rolled, work, job->head);
    if (r.what == gbt::Submitted::Unknown) {
        ESP_LOGW(m_tag, "GBT: share for job %s not known any more (older than the templates kept)", jobid ? jobid : "?");
        delete job;
        return;
    }
    if (r.what == gbt::Submitted::NoBlock) {
        // above the pool difficulty but not a block (only the network target counts here)
        delete job;
        return;
    }
    ESP_LOGW(m_tag, "GBT: BLOCK FOUND %s at height %u, submitting to the node", r.blockHash.c_str(), (unsigned) work->tpl->height);
    job->work = work;
    job->hash = r.hash;
    if (!m_submitQueue || xQueueSend(m_submitQueue, &job, 0) != pdTRUE) {
        ESP_LOGE(m_tag, "GBT: submitter busy, block %s dropped", r.blockHash.c_str());
        delete job;
    }
}

void StratumTaskGbt::submitterWrapper(void *p)
{
    static_cast<StratumTaskGbt *>(p)->submitter();
}

void StratumTaskGbt::submitter()
{
    while (true) {
        SubmitJob *job = nullptr;
        if (xQueueReceive(m_submitQueue, &job, portMAX_DELAY) != pdTRUE || !job) continue;
        int64_t t0 = esp_timer_get_time();
        HttpRpc rpc(m_node.ip, m_node.port, m_credentials);
        gbt::SubmitResult r = gbt::submitBlock(rpc, *job->work, job->head, job->hash);
        unsigned ms = (unsigned) ((esp_timer_get_time() - t0) / 1000);
        size_t bytes = job->work->blockLen(job->head);
        {
            std::lock_guard<std::mutex> g(m_statusMutex);
            m_status.blocksSubmitted++;
            if (r.what == gbt::Submitted::Accepted) m_status.blocksAccepted++;
            snprintf(m_status.lastBlock, sizeof(m_status.lastBlock), "%s", r.blockHash.c_str());
            snprintf(m_status.lastResult, sizeof(m_status.lastResult), "%s",
                     r.what == gbt::Submitted::Accepted ? "accepted" : r.reason.c_str());
        }
        if (r.what == gbt::Submitted::Accepted) {
            ESP_LOGW(m_tag, "GBT: block %s accepted by the node (%u bytes in %u ms)", r.blockHash.c_str(), (unsigned) bytes, ms);
        } else {
            ESP_LOGE(m_tag, "GBT: block %s not accepted: %s (%u ms)", r.blockHash.c_str(), r.reason.c_str(), ms);
        }
        delete job;
    }
}
