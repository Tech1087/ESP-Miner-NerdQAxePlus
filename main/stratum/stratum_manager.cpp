#include <ctype.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>

#include "esp_log.h"
#include "esp_sntp.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "global_state.h"
#include "lwip/dns.h"

#include "asic_jobs.h"
#include "boards/board.h"
#include "connect.h"
#include "create_jobs_task.h"
#include "global_state.h"
#include "macros.h"
#include "nvs_config.h"
#include "psram_allocator.h"
#include "stratum_task.h"
#include "system.h"

#include "stratum_config.h"
#include "stratum_manager.h"
#include "stratum_task_v2.h"
#include "stratum_task_gbt.h"
#include "gbt_core.h"
#include "utils.h"
#include "share_metrics.h"

// ------------  stratum manager
StratumManager::StratumManager(PoolMode poolmode) : m_poolmode(poolmode)
{
    m_stratumTasks[0] = nullptr;
    m_stratumTasks[1] = nullptr;

    m_stratumConfig[0] = new StratumConfig(0);
    m_stratumConfig[1] = new StratumConfig(1);

    suffixString(0, m_totalBestDiffString, DIFF_STRING_SIZE, 0);
    suffixString(0, m_bestSessionDiffString, DIFF_STRING_SIZE, 0);
}

void StratumManager::connect(int index)
{
    m_stratumTasks[index]->connect();
}

void StratumManager::disconnect(int index)
{
    m_stratumTasks[index]->disconnect();
}

bool StratumManager::isConnected(int index)
{
    return m_stratumTasks[index] && m_stratumTasks[index]->isConnected();
}

bool StratumManager::isAnyConnected()
{
    return isConnected(PRIMARY) || isConnected(SECONDARY);
}

int StratumManager::getNumConnectedPools()
{
    return !!isConnected(PRIMARY) + !!isConnected(SECONDARY);
}

// This static wrapper converts the void* parameter into a StratumManager pointer
// and calls the member function.
void StratumManager::taskWrapper(void *pvParameters)
{
    StratumManager *manager = static_cast<StratumManager *>(pvParameters);
    manager->task();
}

StratumTaskBase* StratumManager::createTask(int index)
{
    // the task type is fixed until a restart (a protocol change asks for one)
    if (m_stratumConfig[index]->isSV2()) {
        m_taskIsGbt[index] = false;
        return new StratumTaskV2(this, index);
    }
    if (m_stratumConfig[index]->isGBT()) {
        m_taskIsGbt[index] = true;
        return new StratumTaskGbt(this, index);
    }
    m_taskIsGbt[index] = false;
    return new StratumTaskV1(this, index);
}

void StratumManager::task()
{
    System *system = &SYSTEM_MODULE;

    ESP_LOGI("StratumManager", "Subscribing to task watchdog.");
    if (esp_task_wdt_add(NULL) != ESP_OK) {
        ESP_LOGE("StratumManager", "Failed to add task to watchdog!");
    }

    ESP_LOGI("StratumManager", "%s mode enabled", m_poolmode == PoolMode::DUAL ? "Dual Pool" : "Failover");

    // Create the Stratum tasks for both pools
    for (int i = 0; i < 2; i++) {
        m_stratumTasks[i] = createTask(i);
        xTaskCreatePSRAM(m_stratumTasks[i]->taskWrapper, (i == 0) ? "stratum task (pri)" : "stratum task (sec)", 8192,
                         (void *) m_stratumTasks[i], 5, NULL);

        m_pingTasks[i] = new PingTask(this, i);
        xTaskCreatePSRAM(m_pingTasks[i]->ping_task_wrapper, (i == 0) ? "ping task (pri)" : "ping task (sec)", 4096,
                         (void *) m_pingTasks[i], 1, NULL);
    }

    if (m_poolmode == PoolMode::DUAL) {
        connect(PRIMARY);
        connect(SECONDARY);
    } else {
        connect(PRIMARY);
    }

    m_initialized = true;

    // Watchdog Task Loop (optional, if needed)
    while (1) {
        if (POWER_MANAGEMENT_MODULE.isShutdown()) {
            // remove watchdog
            esp_err_t err = esp_task_wdt_delete(NULL);
            if (err != ESP_OK) {
                ESP_LOGE(m_tag, "Couldn't remove watchdog");
            }
            ESP_LOGW(m_tag, "suspended");
            vTaskSuspend(NULL);
        }
        vTaskDelay(pdMS_TO_TICKS(30000));

        // Reset watchdog if there was a submit response within the last hour
        if (m_lastSubmitResponseTimestamp && ((esp_timer_get_time() - m_lastSubmitResponseTimestamp) / 1000000) < 3600) {
            esp_task_wdt_reset();
        }
    }
}

void StratumManager::freeStratumV1Message(StratumApiV1Message *message)
{
    if (!message) {
        return;
    }
    StratumApi::freeMiningNotify(message->mining_notification);
    safe_free(message->mining_notification);
    safe_free(message->extranonce_str);
}

void StratumManager::dispatch(int pool, JsonDocument &doc)
{
    // ensure consistent use of m_stratum_api_v1_message
    PThreadGuard lock(m_mutex);

    if (!acceptsNotifyFrom(pool)) {
        return;
    }

    StratumTaskBase *selected = m_stratumTasks[pool];

    if (!selected) {
        ESP_LOGE(m_tag, "stratum task is null");
        return;
    }

    const char *tag = selected->getTag();

    // we keep the m_stratum_api_v1_message in the class
    // to not have the struct on the stack
    memset(&m_stratum_api_v1_message, 0, sizeof(StratumApiV1Message));

    if (!StratumApi::parse(&m_stratum_api_v1_message, doc)) {
        ESP_LOGE(m_tag, "error in stratum");
        if (m_stratum_api_v1_message.method == STRATUM_RESULT_SUBSCRIBE) {
            ESP_LOGE(tag, "invalid mining.subscribe response, reconnecting ...");
            selected->m_setupFailed = true;
        }
        // free memory
        freeStratumV1Message(&m_stratum_api_v1_message);
        return;
    }

    switch (m_stratum_api_v1_message.method) {
    case MINING_NOTIFY: {
        SHARE_METRICS.notifyReceived(pool);
        setNetworkDifficulty(pool, m_stratum_api_v1_message.mining_notification->target);
        processCoinbase(pool, m_stratum_api_v1_message.mining_notification);
        create_job_mining_notify(pool, m_stratum_api_v1_message.mining_notification,
                                 m_stratum_api_v1_message.should_abandon_work || selected->m_firstJob);

        if (m_stratum_api_v1_message.mining_notification->ntime) {
            m_stratumTasks[pool]->m_validNotify = true;
        }

        selected->m_firstJob = false;
        break;
    }

    case MINING_SET_DIFFICULTY: {
        setPoolDifficulty(pool, m_stratum_api_v1_message.new_difficulty);
        if (create_job_set_difficulty(pool, m_stratum_api_v1_message.new_difficulty)) {
            ESP_LOGI(tag, "Set stratum difficulty: %ld", m_stratum_api_v1_message.new_difficulty);
        }
        break;
    }

    case MINING_SET_VERSION_MASK:
    case STRATUM_RESULT_VERSION_MASK: {
        ESP_LOGI(tag, "Set version mask: %08lx", m_stratum_api_v1_message.version_mask);
        create_job_set_version_mask(pool, m_stratum_api_v1_message.version_mask);
        break;
    }

    case MINING_SET_EXTRANONCE: {
        // the new extranonce gets active with the next mining.notify
        ESP_LOGI(tag, "Set next enonce %s enonce2-len: %d", m_stratum_api_v1_message.extranonce_str,
                 m_stratum_api_v1_message.extranonce_2_len);
        storeExtranonce(pool, m_stratum_api_v1_message.extranonce_str, m_stratum_api_v1_message.extranonce_2_len);
        set_next_enonce(pool, m_stratum_api_v1_message.extranonce_str, m_stratum_api_v1_message.extranonce_2_len);
        break;
    }

    case STRATUM_RESULT_SUBSCRIBE: {
        ESP_LOGI(tag, "Set enonce %s enonce2-len: %d", m_stratum_api_v1_message.extranonce_str,
                 m_stratum_api_v1_message.extranonce_2_len);
        storeExtranonce(pool, m_stratum_api_v1_message.extranonce_str, m_stratum_api_v1_message.extranonce_2_len);
        create_job_set_enonce(pool, m_stratum_api_v1_message.extranonce_str, m_stratum_api_v1_message.extranonce_2_len);
        break;
    }

    case CLIENT_RECONNECT: {
        ESP_LOGE(tag, "Pool requested client reconnect ...");
        break;
    }

    case STRATUM_RESULT: {
        if (m_stratum_api_v1_message.response_success) {
            float ms = SHARE_METRICS.shareResponse(pool, (int) m_stratum_api_v1_message.message_id, true);
            if (ms >= 0) ESP_LOGI(tag, "message result accepted (%.1f ms)", ms);
            else ESP_LOGI(tag, "message result accepted");
            acceptedShare(pool);
        } else {
            float ms = SHARE_METRICS.shareResponse(pool, (int) m_stratum_api_v1_message.message_id, false);
            if (ms >= 0) ESP_LOGW(tag, "message result rejected (%.1f ms)", ms);
            else ESP_LOGW(tag, "message result rejected");
            rejectedShare(pool);
        }
        m_lastSubmitResponseTimestamp = esp_timer_get_time();
        break;
    }

    case STRATUM_RESULT_SETUP: {
        if (m_stratum_api_v1_message.response_success) {
            ESP_LOGI(tag, "setup message accepted");
        } else {
            ESP_LOGE(tag, "setup message rejected");
        }
        break;
    }

    default: {
        // NOP
    }
    }

    // free memory
    freeStratumV1Message(&m_stratum_api_v1_message);
}

void StratumManager::submitShare(int pool, const char *jobid, const char *extranonce_2, const uint32_t ntime, const uint32_t nonce,
                                 const uint32_t version_rolled, const uint32_t version_base)
{
    if (!m_stratumTasks[pool]) {
        ESP_LOGE(m_tag, "stratum task is null");
        return;
    }
    // send to the selected pool
    if (!m_stratumTasks[pool]->m_isConnected) {
        ESP_LOGE(m_tag, "selected pool not connected");
        return;
    }
    // the task records the submit time (keyed by message id) once it was written to the socket
    m_stratumTasks[pool]->submitShare(jobid, extranonce_2, ntime, nonce, version_rolled, version_base);
}

// --- stratum config related; mutexed
void StratumManager::copyConfigInto(int pool, StratumConfig *dst) {
    PThreadGuard lock(m_mutex);
    if (!m_stratumConfig[pool]) {
        ESP_LOGE(m_tag, "config is null!");
        return;
    }
    m_stratumConfig[pool]->copyInto(dst);
}

void StratumManager::loadSettings(bool reconnect)
{
    m_totalBestDiff = Config::getBestDiff();
    m_totalFoundBlocks = Config::getTotalFoundBlocks();

    suffixString(m_totalBestDiff, m_totalBestDiffString, DIFF_STRING_SIZE, 0);

    // init with the reconnect flag from the child class
    bool requiresReconnect[2] = {reconnect, reconnect};

    // load and compare config
    for (int i=0; i<2; i++) {
        bool changed = m_stratumConfig[i]->reload();
        if (changed) {
            requiresReconnect[i] = true;
        }
    }

    // reconnect the pools with changed configs
    for (int i=0;i<2;i++) {
        if (!requiresReconnect[i]) {
            continue;
        }
        // trigger a reconnect
        if (m_stratumTasks[i]) {
            m_stratumTasks[i]->triggerReconnect();
        }

        // reset session stats for this pool
        resetPoolSessionStats(i);

        // reset verification stats and unblock pool on reconnect
        // NOTE: do NOT call resetVerificationStats() here — loadSettings() is always
        // called while m_mutex is already held (by the Fallback/DualPool overrides),
        // so re-entering PThreadGuard on the same non-recursive mutex would deadlock.
        m_verificationCheckCount[i] = 0;
        m_verificationFailCount[i] = 0;
        clearVerifyBlocked(i);

        // reset ping stats
        if (m_pingTasks[i]) {
            m_pingTasks[i]->reset();
        }
    }
}

void StratumManager::reconnectAll() {
    for (int i=0;i<2;i++) {
        // trigger a reconnect
        if (m_stratumTasks[i]) {
            m_stratumTasks[i]->triggerReconnect();
        }

        // reset ping stats
        if (m_pingTasks[i]) {
            m_pingTasks[i]->reset();
        }
    }
}

void StratumManager::saveSettings(const JsonDocument &doc) {
    if (doc["poolMode"].is<uint16_t>()) {
        Config::setPoolMode(doc["poolMode"].as<uint16_t>());
    }
    if (doc["stratumURL"].is<const char*>()) {
        Config::setStratumURL(doc["stratumURL"].as<const char*>());
    }
    if (doc["stratumUser"].is<const char*>()) {
        Config::setStratumUser(doc["stratumUser"].as<const char*>());
    }
    if (doc["stratumPassword"].is<const char*>()) {
        Config::setStratumPass(doc["stratumPassword"].as<const char*>());
    }
    if (doc["stratumPort"].is<uint16_t>()) {
        Config::setStratumPortNumber(doc["stratumPort"].as<uint16_t>());
    }
    if (doc["stratumEnonceSubscribe"].is<bool>()) {
        Config::setStratumEnonceSubscribe(doc["stratumEnonceSubscribe"].as<bool>());
    }
    if (doc["stratumTLS"].is<bool>()) {
        Config::setStratumTLS(doc["stratumTLS"].as<bool>());
    }
    if (doc["fallbackStratumURL"].is<const char*>()) {
        Config::setStratumFallbackURL(doc["fallbackStratumURL"].as<const char*>());
    }
    if (doc["fallbackStratumUser"].is<const char*>()) {
        Config::setStratumFallbackUser(doc["fallbackStratumUser"].as<const char*>());
    }
    if (doc["fallbackStratumPassword"].is<const char*>()) {
        Config::setStratumFallbackPass(doc["fallbackStratumPassword"].as<const char*>());
    }
    if (doc["fallbackStratumPort"].is<uint16_t>()) {
        Config::setStratumFallbackPortNumber(doc["fallbackStratumPort"].as<uint16_t>());
    }
    if (doc["fallbackStratumEnonceSubscribe"].is<bool>()) {
        Config::setStratumFallbackEnonceSubscribe(doc["fallbackStratumEnonceSubscribe"].as<bool>());
    }
    if (doc["fallbackStratumTLS"].is<bool>()) {
        Config::setStratumFallbackTLS(doc["fallbackStratumTLS"].as<bool>());
    }
    // SV2 settings
    if (doc["stratumProtocol"].is<uint16_t>()) {
        Config::setStratumProtocol(doc["stratumProtocol"].as<uint16_t>());
    }
    if (doc["fallbackStratumProtocol"].is<uint16_t>()) {
        Config::setFallbackStratumProtocol(doc["fallbackStratumProtocol"].as<uint16_t>());
    }
    if (doc["sv2AuthorityPubkey"].is<const char*>()) {
        Config::setSV2AuthorityPubkey(doc["sv2AuthorityPubkey"].as<const char*>());
    }
    if (doc["fallbackSv2AuthorityPubkey"].is<const char*>()) {
        Config::setFallbackSV2AuthorityPubkey(doc["fallbackSv2AuthorityPubkey"].as<const char*>());
    }
    if (doc["sv2ChannelType"].is<uint16_t>()) {
        Config::setSV2ChannelType(doc["sv2ChannelType"].as<uint16_t>());
    }
    if (doc["fallbackSv2ChannelType"].is<uint16_t>()) {
        Config::setFallbackSV2ChannelType(doc["fallbackSv2ChannelType"].as<uint16_t>());
    }
}

void StratumManager::resetAllTimeStats()
{
    PThreadGuard lock(m_mutex);
    m_totalBestDiff = 0;
    m_totalFoundBlocks = 0;
    suffixString(0, m_totalBestDiffString, DIFF_STRING_SIZE, 0);
    Config::setBestDiff(0);
    Config::setTotalFoundBlocks(0);
}

// ---

void StratumManager::checkForBestDiff(int pool, double diff, uint32_t nbits)
{
    if ((uint64_t) diff <= m_totalBestDiff) {
        return;
    }
    m_totalBestDiff = (uint64_t) diff;
    suffixString((uint64_t) diff, m_totalBestDiffString, DIFF_STRING_SIZE, 0);

    Config::setBestDiff(m_totalBestDiff);
}

void StratumManager::storeExtranonce(int pool, const char *extranonce, int extranonce2_len)
{
    if (pool < 0 || pool > 1) return;
    free(m_extranonce1[pool]);
    m_extranonce1[pool] = extranonce ? strdup(extranonce) : nullptr;
    m_extranonce2_len[pool] = extranonce2_len;
}

static void extractUserAddress(const char *user, char *out, size_t out_len)
{
    if (!user) { out[0] = '\0'; return; }
    strncpy(out, user, out_len - 1);
    out[out_len - 1] = '\0';
    char *dot = strchr(out, '.');
    if (dot) *dot = '\0';
    // Do NOT lowercase here: coinbase matching is done by raw scriptPubKey bytes
    // now, and Base58Check (P2PKH/P2SH) addresses are case-sensitive. bech32
    // case-insensitivity is handled inside the decoder.
}

void StratumManager::processCoinbase(int pool, const mining_notify *notify)
{
    if (!notify || !notify->coinbase_1 || !notify->coinbase_2) return;
    if (pool < 0 || pool > 1 || !m_extranonce1[pool]) return;
    // SV2 pools use the hex-string overload via enqueueExtendedJob — skip V1 path
    if (m_stratumConfig[pool] && m_stratumConfig[pool]->isSV2()) return;

    char user_address[128] = {};
    const char *user = m_stratumConfig[pool] ? m_stratumConfig[pool]->getUser() : nullptr;
    extractUserAddress(user, user_address, sizeof(user_address));
    coinbase_result_t result{};
    esp_err_t err = coinbase_process(
        notify->coinbase_1,
        notify->coinbase_2,
        notify->version,
        notify->target,
        m_extranonce1[pool],
        m_extranonce2_len[pool],
        user ? user_address : nullptr,
        &result
    );

    if (err == ESP_OK) {
/*
        ESP_LOGW("stratum_manager", "SV2 coinbase ok: height=%lu total=%llu user=%llu addr=%s",
                 (unsigned long)result.block_height,
                 (unsigned long long)result.total_value_satoshis,
                 (unsigned long long)result.user_value_satoshis,
                 user_address);
*/
        noteMergedMining(pool & 1, result);
        checkChain(pool & 1, result);
        m_coinbaseResult[pool & 1] = result;
        runVerification(pool & 1);
    } else {
        ESP_LOGE("stratum_manager", "SV2 coinbase parse failed");
    }
}

void StratumManager::processCoinbase(int pool, const char *coinbase_1_hex, const char *coinbase_2_hex,
                                     uint32_t version, uint32_t nbits,
                                     const char *extranonce1_hex, int extranonce2_len)
{
    if (!coinbase_1_hex || !coinbase_2_hex || !extranonce1_hex) return;
    if (pool < 0 || pool > 1) return;

    char user_address[128] = {};
    const char *user = m_stratumConfig[pool] ? m_stratumConfig[pool]->getUser() : nullptr;
    extractUserAddress(user, user_address, sizeof(user_address));

    coinbase_result_t result{};
    esp_err_t err = coinbase_process(
        coinbase_1_hex,
        coinbase_2_hex,
        version,
        nbits,
        extranonce1_hex,
        extranonce2_len,
        user ? user_address : nullptr,
        &result
    );

    if (err == ESP_OK) {
/*
        ESP_LOGW("stratum_manager", "SV2 coinbase ok: height=%lu total=%llu user=%llu addr=%s",
                 (unsigned long)result.block_height,
                 (unsigned long long)result.total_value_satoshis,
                 (unsigned long long)result.user_value_satoshis,
                 user_address);
*/
        noteMergedMining(pool & 1, result);
        checkChain(pool & 1, result);
        m_coinbaseResult[pool & 1] = result;
        runVerification(pool & 1);
    } else {
        ESP_LOGE("stratum_manager", "SV2 coinbase parse failed");
    }
}

void StratumManager::runVerification(int pool)
{
    const coinbase_result_t &cb = m_coinbaseResult[pool];

    uint16_t mode = Config::getCoinbaseVerifyMode(pool);

    // mode 0 = disabled, mode 1 = basic, mode 2 = extended
    if (mode == 0) {
        m_verificationOk[pool] = false;
        return;
    }

    // Basic (mode >= 1): user address must appear in coinbase
    bool ok = cb.user_value_satoshis > 0;

    // Extended (mode >= 2): additionally check pool fee does not exceed configured max
    if (ok && mode >= 2 && cb.total_value_satoshis > 0) {
        uint64_t pool_take = cb.total_value_satoshis - cb.user_value_satoshis;
        uint32_t fee_pct_x100 = (uint32_t)((pool_take * 10000ULL) / cb.total_value_satoshis);
        uint32_t max_fee_x100 = (uint32_t)Config::getCoinbaseMaxFee(pool) * 10;
        ok = fee_pct_x100 <= max_fee_x100;
    }

    m_verificationCheckCount[pool]++;
    if (!ok) m_verificationFailCount[pool]++;
    // ESP_LOGE("runverify", "check count: %d, failed: %d, pool: %d", (int) m_verificationCheckCount[pool], (int) m_verificationFailCount[pool], (int) pool);

    m_verificationOk[pool] = ok;

    // Force mode: block this pool and check if any pool is still usable
    // Only act if we have actual coinbase data — skip if cache is empty (e.g. after settings save for new pool)
    if (Config::getCoinbaseVerifyForce(pool) && cb.block_height > 0) {
        if (!ok && !isVerifyBlocked(pool)) {
            const char *reason = (cb.user_value_satoshis == 0) ? "address_not_found" : "fee_exceeded";
            ESP_LOGW("stratum_manager", "Coinbase verification failed for pool %d (%s) - blocking", pool, reason);
            m_verifyBlockedReason[pool] = reason;
            if (m_stratumTasks[pool]) m_stratumTasks[pool]->triggerReconnect();
        } else if (ok && isVerifyBlocked(pool)) {
            m_verifyBlockedReason[pool] = nullptr;
        }

        // If all *configured* pools are verify-blocked, raise the fault flag so
        // the display shows an error. ASICs keep running on stale jobs until the
        // next block; no work will be submitted to a blocked pool.
        // (an unconfigured pool has no host and must not count as "usable")
        bool anyUsable = false;
        for (int i = 0; i < 2; i++) {
            bool configured = m_stratumConfig[i] && strlen(m_stratumConfig[i]->getHost()) > 0;
            if (configured && !isVerifyBlocked(i)) { anyUsable = true; break; }
        }
        if (!anyUsable) {
            ESP_LOGW("stratum_manager", "All pools blocked by verification - raising fault flag");
            SYSTEM_MODULE.setBoardError(Board::Error::COINBASE_VERIFY_FAULT, 0);
        } else if (SYSTEM_MODULE.getBoardError() == Board::Error::COINBASE_VERIFY_FAULT) {
            SYSTEM_MODULE.clearBoardError();
        }
    }
}

void StratumManager::getManagerInfoJson(JsonObject &obj, bool /*verbose*/)
{
    obj["poolMode"] = Config::getPoolMode();
    obj["activePoolMode"] = getPoolMode();

    // this belongs to dual pool but we need it here for the web UI
    // running at pri/fb mode and switching to dual pool wouldn't
    // return the config value until next boot
    obj["poolBalance"] = Config::getPoolBalance();

    obj["totalBestDiff"] = m_totalBestDiff;
}

void StratumManager::checkForFoundBlock(int pool, double diff, uint32_t nbits)
{
    double networkDiff = calculateNetworkDifficulty(nbits);
/*
    ESP_LOGI(m_tag, "(%s) block check: nonce_diff=%.2e network_diff=%.2e nBits=0x%08lX",
             pool ? "Sec" : "Pri", diff, networkDiff, (unsigned long)nbits);
*/
    if (diff <= networkDiff) {
        return;
    }

    ESP_LOGI(m_tag, "FOUND BLOCK!!! %f > %f", diff, networkDiff);

    // increase total found blocks counter
    m_foundBlocks++;
    m_totalFoundBlocks++;
    Config::setTotalFoundBlocks(m_totalFoundBlocks);
    recordFoundBlock(pool, diff, networkDiff);

}

void StratumManager::gbtJob(int pool, const gbt::Work &w, uint32_t jobId, bool clean, double networkDiff)
{
    PThreadGuard lock(m_mutex);
    if (pool < 0 || pool > 1 || !acceptsNotifyFrom(pool)) {
        return;
    }
    StratumTaskBase *task = m_stratumTasks[pool];
    if (!task) {
        return;
    }
    if (w.branches.size() > MAX_MERKLE_BRANCHES) {
        ESP_LOGE(m_tag, "GBT: %u merkle branches, more than %d", (unsigned) w.branches.size(), MAX_MERKLE_BRANCHES);
        return;
    }

    // the extranonce and the version-rolling bits, once per connection (a pool sends them
    // with its subscribe / configure answers)
    if (task->m_firstJob) {
        std::string en1 = gbt::toHex(w.extranonce1.data(), w.extranonce1.size());
        storeExtranonce(pool, en1.c_str(), (int) gbt::EXTRANONCE2_LEN);
        create_job_set_enonce(pool, (char *) en1.c_str(), (int) gbt::EXTRANONCE2_LEN);
        create_job_set_version_mask(pool, 0x1fffe000); // BIP 320 general purpose bits
    }

    // the pool difficulty is the network difficulty: only shares that may be blocks come to
    // submitShare(). The suggested difficulty is the floor (regtest/testnet: otherwise
    // almost every share would be a block attempt).
    uint32_t diff = networkDiff >= 4294967295.0 ? UINT32_MAX : (uint32_t) networkDiff;
    uint32_t floor = Config::getStratumDifficulty();
    if (diff < floor) diff = floor;
    if (!diff) diff = 1;
    setPoolDifficulty(pool, diff);
    create_job_set_difficulty(pool, diff);

    mining_notify *n = (mining_notify *) CALLOC(1, sizeof(mining_notify));
    if (!n) {
        ESP_LOGE(m_tag, "GBT: no memory for the job");
        return;
    }
    char id[12];
    snprintf(id, sizeof(id), "%lu", (unsigned long) jobId);
    n->job_id = strdup(id);
    w.prevHashStratum(n->_prev_block_hash);
    std::string c1 = w.coinb1Hex(), c2 = w.coinb2Hex();
    n->coinbase_1 = strdup(c1.c_str());
    n->coinbase_2 = strdup(c2.c_str());
    n->n_merkle_branches = w.branches.size();
    for (size_t i = 0; i < w.branches.size(); i++) {
        memcpy(n->_merkle_branches[i], w.branches[i].data(), HASH_SIZE);
    }
    n->version = w.tpl->version;
    n->target = w.tpl->bits;
    n->ntime = w.tpl->curtime;

    SHARE_METRICS.notifyReceived(pool);
    setNetworkDifficulty(pool, n->target);
    processCoinbase(pool, n); // chain check and payout verification, as for a pool
    create_job_mining_notify(pool, n, clean || task->m_firstJob);
    task->m_validNotify = true;
    task->m_firstJob = false;

    StratumApi::freeMiningNotify(n);
    safe_free(n);
}

bool StratumManager::getGbtStatus(int pool, StratumTaskGbt::Status &out)
{
    // only a task created as Bitcoin Core (the config may already say otherwise until the restart)
    if (pool < 0 || pool > 1 || !m_taskIsGbt[pool] || !m_stratumTasks[pool]) {
        return false;
    }
    out = static_cast<StratumTaskGbt *>(m_stratumTasks[pool])->getStatus();
    return true;
}

void StratumManager::gbtStatusJson(int pool, JsonObject &obj)
{
    StratumTaskGbt::Status s;
    if (!getGbtStatus(pool, s)) {
        return;
    }
    int64_t now = esp_timer_get_time();
    JsonObject g = obj["gbt"].to<JsonObject>();
    g["active"] = s.active;
    g["longPoll"] = s.longPoll;
    g["emptyJob"] = s.emptyJob;
    g["height"] = s.height;
    g["txCount"] = s.txCount;
    g["fees"] = s.fees;
    g["coinbaseValue"] = s.coinbaseValue;
    g["templateKb"] = s.templateKb;
    g["fetchMs"] = s.fetchMs;
    g["templateAgeS"] = s.templateUs ? (int) ((now - s.templateUs) / 1000000) : -1;
    g["nodeAgeS"] = s.nodeUs ? (int) ((now - s.nodeUs) / 1000000) : -1;
    g["blocksSubmitted"] = s.blocksSubmitted;
    g["blocksAccepted"] = s.blocksAccepted;
    g["lastBlock"] = (const char *) s.lastBlock;
    g["lastResult"] = (const char *) s.lastResult;
    g["lastError"] = (const char *) s.lastError;
    g["payout"] = (const char *) s.payout;
}

const char *StratumManager::getResolvedIpForPool(int pool) const
{
    if (!m_stratumTasks[pool]) {
        return nullptr;
    }
    return m_stratumTasks[pool]->getResolvedIp();
}



double get_last_ping_rtt()
{
    if (!STRATUM_MANAGER) {
        return 0.0;
    }
    int idx = STRATUM_MANAGER->getCompatPingPoolIndex();
    PingTask *task = STRATUM_MANAGER->getPingTask(idx); // kleiner Getter
    return task ? task->get_last_ping_rtt() : 0.0;
}

double get_recent_ping_loss()
{
    if (!STRATUM_MANAGER) {
        return 0.0;
    }
    int idx = STRATUM_MANAGER->getCompatPingPoolIndex();
    PingTask *task = STRATUM_MANAGER->getPingTask(idx);
    return task ? task->get_recent_ping_loss() : 0.0;
}


// ---------------------------------------------------------------------------
// Merged mining detection
// ---------------------------------------------------------------------------
void StratumManager::mergedMiningSummary(const coinbase_result_t &r, char *out, size_t len)
{
    if (!out || !len) return;
    out[0] = '\0';
    size_t o = 0;
    auto add = [&](const char *txt) {
        if (o && o + 3 < len) o += snprintf(out + o, len - o, " + ");
        if (o < len) o += snprintf(out + o, len - o, "%s", txt);
    };
    char buf[48];
    if (r.auxpow_where) {
        if (r.auxpow_merkle_size) snprintf(buf, sizeof(buf), "AuxPoW (%lu aux slot%s)", (unsigned long) r.auxpow_merkle_size, r.auxpow_merkle_size == 1 ? "" : "s");
        else snprintf(buf, sizeof(buf), "AuxPoW");
        add(buf);
    }
    for (int i = 0; i < r.num_commitments && i < CB_MAX_COMMITMENTS; i++) {
        const cb_commitment_t &cm = r.commitments[i];
        switch (cm.type) {
        case CB_COMMIT_RSK: add("RSK"); break;
        case CB_COMMIT_CORE: add("Core DAO"); break;
        case CB_COMMIT_OTHER:
            // keep the label stable from job to job: a 4-byte text magic if there is one, else the size
            if (strlen(cm.tag) >= 4) snprintf(buf, sizeof(buf), "OP_RETURN \"%.4s\"", cm.tag);
            else snprintf(buf, sizeof(buf), "OP_RETURN (%u bytes)", (unsigned) cm.data_len);
            add(buf);
            break;
        default: break; // witness commitment (normal), AuxPoW already covered above
        }
    }
}

void StratumManager::noteMergedMining(int pool, const coinbase_result_t &result)
{
    if (pool < 0 || pool > 1) return;
    char now[sizeof(m_mergedSummary[0])];
    mergedMiningSummary(result, now, sizeof(now));
    const char *tag = pool ? "Sec" : "Pri";
    if (!m_coinbaseSeen[pool] || strcmp(now, m_mergedSummary[pool]) != 0) {
        if (now[0]) {
            ESP_LOGW(m_tag, "(%s) coinbase also commits to: %s", tag, now);
        } else if (m_coinbaseSeen[pool]) {
            ESP_LOGI(m_tag, "(%s) coinbase no longer carries merged-mining commitments", tag);
        }
        strlcpy(m_mergedSummary[pool], now, sizeof(m_mergedSummary[pool]));
        m_coinbaseSeen[pool] = true;
    }
}

// ---------------------------------------------------------------------------
// Found-block record (newest first, last 8 kept in NVS)
// ---------------------------------------------------------------------------
void StratumManager::recordFoundBlock(int pool, double diff, double networkDiff)
{
    char host[96] = {};
    uint32_t height = 0;
    bool sv2 = false, gbtProto = false;
    char merged[sizeof(m_mergedSummary[0])] = {};
    uint8_t chain = CHAIN_UNKNOWN;
    {
        PThreadGuard lock(m_mutex);
        if (pool >= 0 && pool < 2) {
            if (m_stratumConfig[pool]) {
                const char *h = m_stratumConfig[pool]->getHost();
                strlcpy(host, h ? h : "", sizeof(host));
                sv2 = m_stratumConfig[pool]->isSV2();
                gbtProto = m_stratumConfig[pool]->isGBT();
            }
            height = m_coinbaseResult[pool].block_height;
            strlcpy(merged, m_mergedSummary[pool], sizeof(merged));
            chain = m_chain[pool].status;
        }
    }

    time_t t = time(NULL);
    PSRAMAllocator allocator;
    JsonDocument old(&allocator), doc(&allocator);
    char *prev = Config::getFoundBlockLog();
    if (prev && deserializeJson(old, prev) != DeserializationError::Ok) old.clear();
    free(prev);

    JsonArray arr = doc.to<JsonArray>();
    JsonObject e = arr.add<JsonObject>();
    e["time"]      = t > 1600000000 ? (int64_t) t : 0;   // 0 if the clock was not set yet
    e["uptime"]    = (int64_t) ((esp_timer_get_time() - SYSTEM_MODULE.getStartTime()) / 1000000);
    e["height"]    = height;
    e["netDiff"]   = networkDiff;
    e["shareDiff"] = diff;
    e["pool"]      = host;
    e["protocol"]  = gbtProto ? "Bitcoin Core" : (sv2 ? "V2" : "V1");
    e["merged"]    = merged;
    static const char *chainNames[] = {"unknown", "bitcoin", "plausible", "mismatch"};
    e["chain"]     = chainNames[chain < 4 ? chain : 0];
    if (old.is<JsonArray>()) {
        int kept = 1;
        for (JsonVariant v : old.as<JsonArray>()) {
            if (kept++ >= 8) break;
            arr.add(v);
        }
    }
    size_t n = measureJson(doc) + 1;
    char *out = (char *) malloc(n);
    if (out) {
        serializeJson(doc, out, n);
        Config::setFoundBlockLog(out);
        free(out);
        Config::flush();
    }
    ESP_LOGW(m_tag, "found block recorded: height %lu, network difficulty %.3g, pool %s", (unsigned long) height, networkDiff, host);
}

void StratumManager::resetFoundBlocks()
{
    {
        PThreadGuard lock(m_mutex);
        m_foundBlocks = 0;
        m_totalFoundBlocks = 0;
    }
    Config::setFoundBlockLog("[]");
    Config::setTotalFoundBlocks(0); // flushes
    ESP_LOGI(m_tag, "found-block counter and record cleared");
}

// ---------------------------------------------------------------------------
// Chain check: is this job for Bitcoin mainnet?
// ---------------------------------------------------------------------------
void StratumManager::evaluateChain(uint32_t jobHeight, double jobDiff, uint32_t tip, double btcDiff, ChainCheck &c, uint32_t tipAgeSec)
{
    c = ChainCheck{};
    c.jobHeight = jobHeight;
    c.jobDiff = jobDiff;
    c.tip = tip;
    c.btcDiff = btcDiff;
    bool compared = false, bad = false;

    if (tip && jobHeight) {
        compared = true;
        c.heightDelta = (int32_t) jobHeight - (int32_t) (tip + 1);
        // blocks found since the tip was fetched push the job height up: one extra block of slack per 2 minutes of age
        const int32_t slack = CHAIN_HEIGHT_SLACK + (int32_t) (tipAgeSec / 120);
        if (c.heightDelta < -CHAIN_HEIGHT_SLACK || c.heightDelta > slack) {
            bad = true;
            snprintf(c.reason, sizeof(c.reason), "job height %lu, Bitcoin tip %lu", (unsigned long) jobHeight, (unsigned long) tip);
        }
    }
    if (!bad && btcDiff > 0.0 && jobDiff > 0.0) {
        compared = true;
        double ratio = jobDiff / btcDiff;
        if (ratio < 0.5 || ratio > 2.0) { // a retarget moves difficulty by far less than 2x
            bad = true;
            snprintf(c.reason, sizeof(c.reason), "job difficulty %.3g, Bitcoin %.3g", jobDiff, btcDiff);
        }
    }
    if (!bad && jobDiff > 0.0 && jobDiff < BTC_MAINNET_MIN_DIFF) {
        bad = true;
        snprintf(c.reason, sizeof(c.reason), "job difficulty %.3g is far below Bitcoin mainnet", jobDiff);
    }
    c.status = bad ? CHAIN_MISMATCH : compared ? CHAIN_MATCH : (jobDiff > 0.0 ? CHAIN_PLAUSIBLE : CHAIN_UNKNOWN);
}

void StratumManager::checkChain(int pool, const coinbase_result_t &r)
{
    if (pool < 0 || pool > 1) return;
    // only use what actually arrived recently: a failed tip fetch must not pass as fresh
    const int64_t now = esp_timer_get_time();
    const int64_t tipUs = APIs_FETCHER.getTipUpdateUs(), diffUs = APIs_FETCHER.getDiffUpdateUs();
    const int64_t tipAge = tipUs ? (now - tipUs) / 1000000 : -1;
    const bool tipFresh = tipUs && tipAge < CHAIN_TIP_MAX_AGE_S;
    const bool diffFresh = diffUs && (now - diffUs) / 1000000 < CHAIN_DIFF_MAX_AGE_S;
    ChainCheck c;
    evaluateChain(r.block_height, r.network_difficulty, tipFresh ? APIs_FETCHER.getBlockHeight() : 0,
                  diffFresh ? APIs_FETCHER.getNetDifficultyRaw() : 0.0, c, tipFresh ? (uint32_t) tipAge : 0);

    const char *tag = pool ? "Sec" : "Pri";
    const uint8_t was = m_chain[pool].status;
    if (c.status == CHAIN_MISMATCH && was != CHAIN_MISMATCH) {
        ESP_LOGW(m_tag, "(%s) job is not for Bitcoin mainnet: %s", tag, c.reason);
    } else if (was == CHAIN_MISMATCH && c.status != CHAIN_MISMATCH) {
        ESP_LOGI(m_tag, "(%s) job matches Bitcoin again (height %lu)", tag, (unsigned long) c.jobHeight);
    }
    m_chain[pool] = c;
}
