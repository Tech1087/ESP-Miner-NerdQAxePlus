#include "handler_v2_dashboard.h"

#include <math.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "ArduinoJson.h"
#include "psram_allocator.h"
#include "global_state.h"
#include "tuner/auto_tuner.h"
#include "nvs_config.h"
#include "http_cors.h"
#include "http_utils.h"
#include "ping_task.h"
#include "share_metrics.h"
#include "tasks/can_master_task.h"

static const char *TAG = "http_v2_dashboard";

esp_err_t GET_V2_dashboard(httpd_req_t *req)
{
    ConGuard g(http_server, req);

    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    httpd_resp_set_type(req, "application/json");
    if (set_cors_headers(req) != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    // Parse optional history query params (same as /api/system/info)
    const uint64_t DEFAULT_HISTORY_SPAN_MS = 3600ULL * 1000ULL;
    const uint64_t MAX_HISTORY_SPAN_MS     = 3ULL * 3600ULL * 1000ULL;
    uint64_t start_timestamp   = 0;
    uint64_t current_timestamp = 0;
    uint32_t history_limit     = 0;
    bool     history_requested = false;
    uint64_t history_span_ms   = DEFAULT_HISTORY_SPAN_MS;
    char     query_str[128];
    if (httpd_req_get_url_query_str(req, query_str, sizeof(query_str)) == ESP_OK) {
        char param[64];
        if (httpd_query_key_value(query_str, "ts", param, sizeof(param)) == ESP_OK) {
            start_timestamp = strtoull(param, NULL, 10);
            if (start_timestamp) history_requested = true;
        }
        if (httpd_query_key_value(query_str, "limit", param, sizeof(param)) == ESP_OK) {
            history_limit = strtoul(param, NULL, 10);
            if (history_limit > 1000) history_limit = 1000;
        }
        if (httpd_query_key_value(query_str, "historySpan", param, sizeof(param)) == ESP_OK) {
            history_span_ms = strtoull(param, NULL, 10);
            if (history_span_ms > MAX_HISTORY_SPAN_MS) history_span_ms = MAX_HISTORY_SPAN_MS;
            if (history_span_ms == 0) history_span_ms = DEFAULT_HISTORY_SPAN_MS;
        }
        if (httpd_query_key_value(query_str, "cur", param, sizeof(param)) == ESP_OK) {
            current_timestamp = strtoull(param, NULL, 10);
        }
    }

    Board*   board   = SYSTEM_MODULE.getBoard();
    History* history = SYSTEM_MODULE.getHistory();
    bool     shutdown = POWER_MANAGEMENT_MODULE.isShutdown();

    PSRAMAllocator allocator;
    JsonDocument doc(&allocator);

    // --- system ---
    {
        JsonObject sys = doc["system"].to<JsonObject>();
        sys["uptime"]       = (esp_timer_get_time() - SYSTEM_MODULE.getStartTime()) / 1000000;
        sys["shutdown"]     = shutdown;
        sys["boardError"]   = (int) SYSTEM_MODULE.getBoardError();
        sys["overheatTemp"] = Config::getOverheatTemp();
        // VR shutdown runs on fan channel 1, so it only exists on boards with two channels
        // (same field as upstream 1.1.3)
        Board *vb = SYSTEM_MODULE.getBoard();
        sys["vrOverheatTemp"] = (vb && vb->getNumFans() > 1) ? Config::getFanOverheatTemp(1) : 0;
    }

    // --- performance ---
    {
        JsonObject perf = doc["performance"].to<JsonObject>();
        perf["hashRateTimestamp"] = history->getCurrentTimestamp();
        perf["hashRate"]     = !shutdown ? SYSTEM_MODULE.getCurrentHashrate()    : 0.0;
        perf["hashRate1m"]  = !shutdown ? history->getCurrentHashrate1m()       : 0.0;
        perf["hashRate10m"] = !shutdown ? history->getCurrentHashrate10m()      : 0.0;
        perf["hashRate1h"]  = !shutdown ? history->getCurrentHashrate1h()       : 0.0;
        perf["hashRate1d"]  = !shutdown ? history->getCurrentHashrate1d()       : 0.0;
        {
            // the hashRateXX values above ramp up while a window fills (for graphs);
            // these are the real averages over the time covered so far
            JsonArray wins = perf["windows"].to<JsonArray>();
            static const uint32_t spans[4] = {60, 600, 3600, 86400};
            for (int i = 0; i < 4; i++) {
                double gh = 0.0; uint32_t cov = 0; bool full = false;
                history->getWindow(i, gh, cov, full);
                JsonObject w = wins.add<JsonObject>();
                w["span"]       = spans[i];
                w["hashRate"]   = !shutdown ? roundf((float) gh * 10.0f) / 10.0f : 0.0f;
                w["coveredSec"] = cov > spans[i] ? spans[i] : cov;
                w["full"]       = full;
            }
        }
        perf["bestDiff"]        = STRATUM_MANAGER->getBestDiff();
        perf["bestSessionDiff"] = STRATUM_MANAGER->getBestSessionDiff();
        perf["sharesAccepted"]  = STRATUM_MANAGER->getSharesAccepted();
        perf["sharesRejected"]  = STRATUM_MANAGER->getSharesRejected();
        perf["foundBlocks"]     = STRATUM_MANAGER->getFoundBlocks();
        perf["totalFoundBlocks"] = STRATUM_MANAGER->getTotalFoundBlocks();
        perf["frequency"]       = board->getAsicFrequency();
        perf["asicCount"]       = board->getAsicCount();
        perf["smallCoreCount"]  = board->getAsics() ? board->getAsics()->getSmallCoreCount() : 0;
    }

    // --- power ---
    {
        JsonObject pwr = doc["power"].to<JsonObject>();
        pwr["watts"]             = POWER_MANAGEMENT_MODULE.getPower();
        pwr["min"]               = board->getMinPin();
        pwr["max"]               = board->getMaxPin();
        pwr["voltage"]           = POWER_MANAGEMENT_MODULE.getVoltage() / 1000.0f; // V
        pwr["voltageMin"]        = board->getMinVin();
        pwr["voltageMax"]        = board->getMaxVin();
        pwr["currentA"]          = POWER_MANAGEMENT_MODULE.getCurrent() / 1000.0f; // A
        pwr["currentAMin"]       = board->getMinCurrentA();
        pwr["currentAMax"]       = board->getMaxCurrentA();
        // smoothed (~10 s): the raw reading moves in 1.95 mV steps
        pwr["coreVoltageActual"] = POWER_MANAGEMENT_MODULE.getVoutSmoothed() > 0.1f ? POWER_MANAGEMENT_MODULE.getVoutSmoothed() : board->getVout(); // V
        pwr["coreVoltageRaw"] = board->getVout();                   // V, last reading
        pwr["coreVoltageSet"] = board->getAsicVoltageMillis();      // mV, commanded (tuner or manual)
    }

    // --- thermal ---
    {
        JsonObject therm = doc["thermal"].to<JsonObject>();
        therm["asicTemp"]  = POWER_MANAGEMENT_MODULE.getChipTempMax();
        therm["vrTemp"]    = POWER_MANAGEMENT_MODULE.getVRTemp();
        therm["vrTempInt"] = POWER_MANAGEMENT_MODULE.getVRTempInt();
        {
            JsonArray asic_temps = therm["asicTemps"].to<JsonArray>();
            for (int i = 0; i < board->getAsicCount(); i++) {
                asic_temps.add(board->getChipTemp(i));
            }
        }
        {
            JsonArray fans = therm["fans"].to<JsonArray>();
            for (int ch = 0; ch < board->getNumFans(); ch++) {
                JsonObject fan = fans.add<JsonObject>();
                fan["speed"] = POWER_MANAGEMENT_MODULE.getFanPerc(ch);
                fan["rpm"]   = POWER_MANAGEMENT_MODULE.getFanRPM(ch);
            }
        }
    }

    // --- found-block record (lifetime, newest first) ---
    {
        char *log = Config::getFoundBlockLog();
        JsonDocument fb(&allocator);
        if (log && deserializeJson(fb, log) == DeserializationError::Ok && fb.is<JsonArray>()) {
            doc["foundBlockLog"] = fb.as<JsonArray>();
        } else {
            doc["foundBlockLog"].to<JsonArray>();
        }
        free(log);
    }

    // --- per-ASIC ---
    {
        JsonArray asics = doc["asics"].to<JsonArray>();
        for (int i = 0; i < board->getAsicCount(); i++) {
            JsonObject a = asics.add<JsonObject>();
            a["temp"]     = board->getChipTemp(i);
            a["hashRate"] = !shutdown ? HASHRATE_MONITOR.getChipHashrate(i) : 0.0f; // GH/s
            a["shares"]   = history->getAsicShares(i);
            a["bestDiff"] = SHARE_METRICS.getAsicBestDiff(i);
            a["freq"]     = board->getChipFrequency(i); // MHz, differs per chip while the tuner trims
            if (board->getAsics()) a["vrFreq"] = board->getAsics()->getChipVrFrequency((uint8_t) i); // Hz, version rolling
            {
                // hardware errors from the chip's 0x4C counter, same unit as the hashrate (1.1.1)
                const float err = !shutdown ? HASHRATE_MONITOR.getChipErrorRate(i) : 0.0f;
                const float ok = !shutdown ? HASHRATE_MONITOR.getChipHashrate(i) : 0.0f;
                a["errorHashRate"] = roundf(err * 10.0f) / 10.0f;
                a["errPct"] = (ok + err) > 0.0f ? roundf(err / (ok + err) * 10000.0f) / 100.0f : 0.0f;
            }

            HashrateMonitor::ChipHealth hl;
            if (HASHRATE_MONITOR.getChipHealth(i, hl)) {
                static const char *reasons[] = {"", "hashrate", "shares"};
                a["hashRate10m"]   = roundf(hl.avg10m * 10.0f) / 10.0f;
                a["windowSamples"] = hl.samples;
                a["vsPeersPct"]    = roundf(hl.vsPeersPct * 100.0f) / 100.0f;
                a["vsExpectedPct"] = roundf(hl.vsExpectedPct * 100.0f) / 100.0f;
                a["sharesZ"]       = roundf(hl.sharesZ * 100.0f) / 100.0f;
                a["shareExpPct"]   = roundf(hl.shareExpPct * 100.0f) / 100.0f;
                a["health"]        = hl.level;
                a["healthReason"]  = reasons[hl.reason < 3 ? hl.reason : 0];
            }
        }
    }

    // --- auto-tuner summary (full status: /api/v2/tuner) ---
    {
        JsonDocument tj(&allocator);
        AUTO_TUNER.statusJson(tj.to<JsonObject>());
        JsonObject t = doc["tuner"].to<JsonObject>();
        t["enabled"] = tj["enabled"];
        t["mode"] = tj["mode"];
        t["state"] = tj["state"];
        t["blocker"] = tj["blocker"];
        t["base"] = tj["base"];
        t["voltage"] = tj["voltage"];
        t["phaseRemainingSec"] = tj["phaseRemainingSec"];
        if (tj["events"].size() > 0) t["lastEvent"] = tj["events"][0];
    }

    // --- share path timing ---
    SHARE_METRICS.toJson(doc["sharePath"].to<JsonObject>(), board->getAsicCount());

    // --- stratum ---
    {
        JsonObject stratum = doc["stratum"].to<JsonObject>();
        STRATUM_MANAGER->getManagerInfoJson(stratum, true);

        // Enrich each pool entry with host / port / user from NVS config
        char *urls[2]  = { Config::getStratumURL(), Config::getStratumFallbackURL() };
        char *users[2] = { Config::getStratumUser(), Config::getStratumFallbackUser() };
        int   ports[2] = { (int) Config::getStratumPortNumber(), (int) Config::getStratumFallbackPortNumber() };

        // the managers report both pools in config order (0 = primary,
        // 1 = fallback/secondary), so the array index is the config index
        JsonArray pools = stratum["pools"].as<JsonArray>();
        for (int i = 0; i < (int) pools.size() && i < 2; i++) {
            JsonObject pool = pools[i].as<JsonObject>();
            pool["host"] = urls[i];
            pool["port"] = ports[i];
            pool["user"] = users[i];
            // stratum response time: mining.submit -> pool result (network + pool processing)
            SHARE_METRICS.poolResponseJson(i, pool["stratumRttMs"].to<JsonObject>());
        }

        for (int i = 0; i < 2; i++) {
            if (urls[i])  free(urls[i]);
            if (users[i]) free(users[i]);
        }
    }

    // --- can ---
    {
        JsonObject can = doc["can"].to<JsonObject>();
        can["hasExtension"] = board->hasCanExtension();
        can["enabled"]      = Config::isCanEnabled();
    }

    // --- coinbase ---
    {
        JsonObject coinbase = doc["coinbase"].to<JsonObject>();

        JsonArray blockHeaders = coinbase["blockHeaders"].to<JsonArray>();
        for (int p = 0; p < 2; p++) {
            const coinbase_result_t cb = STRATUM_MANAGER->getCoinbaseResult(p);
            if (cb.block_height > 0) {
                JsonObject bh = blockHeaders.add<JsonObject>();
                bh["pool"]              = p;
                bh["blockHeight"]       = cb.block_height;
                bh["networkDifficulty"] = cb.network_difficulty;
                bh["scriptSig"]         = (const char *) cb.scriptsig; // cast: copy, not a pointer into this stack copy
                bh["outputs"]           = cb.num_outputs;
                bh["payouts"]           = cb.num_payouts;
                char merged[96];
                StratumManager::mergedMiningSummary(cb, merged, sizeof(merged));
                bh["mergedMining"]      = merged;   // "" when the coinbase only pays out
                if (cb.auxpow_where) {
                    JsonObject ax = bh["auxpow"].to<JsonObject>();
                    ax["in"]    = cb.auxpow_where == CB_AUXPOW_SCRIPTSIG ? "scriptSig" : "output";
                    ax["slots"] = cb.auxpow_merkle_size;
                }
                {
                    StratumManager::ChainCheck ch = STRATUM_MANAGER->getChainCheck(p);
                    static const char *chainNames[] = {"unknown", "bitcoin", "plausible", "mismatch"};
                    JsonObject cj = bh["chain"].to<JsonObject>();
                    cj["status"]            = chainNames[ch.status < 4 ? ch.status : 0];
                    cj["jobHeight"]         = ch.jobHeight;
                    cj["bitcoinTip"]        = ch.tip;
                    cj["heightDelta"]       = ch.heightDelta;
                    cj["jobDifficulty"]     = ch.jobDiff;
                    cj["bitcoinDifficulty"] = ch.btcDiff;
                    cj["reason"]            = ch.reason;
                }
                JsonArray cms = bh["commitments"].to<JsonArray>();
                static const char *ctype[] = {"", "witness", "auxpow", "rsk", "core", "other"};
                for (int i = 0; i < cb.num_commitments && i < CB_MAX_COMMITMENTS; i++) {
                    JsonObject cm = cms.add<JsonObject>();
                    cm["type"] = ctype[cb.commitments[i].type < 6 ? cb.commitments[i].type : 5];
                    cm["len"]  = cb.commitments[i].data_len;
                    cm["tag"]  = (const char *) cb.commitments[i].tag;
                    cm["hex"]  = (const char *) cb.commitments[i].hex;
                }
                if (Config::getCoinbaseVerifyMode(p) > 0) {
                    bh["coinbaseValueTotalSatoshis"] = cb.total_value_satoshis;
                    bh["coinbaseValueUserSatoshis"]  = cb.user_value_satoshis;
                    bh["verificationOk"]         = STRATUM_MANAGER->getVerificationOk(p);
                    bh["verificationFailCount"]  = STRATUM_MANAGER->getVerificationFailCount(p);
                    bh["verificationCheckCount"] = STRATUM_MANAGER->getVerificationCheckCount(p);
                }
            }
        }

        JsonArray cbPools = coinbase["pools"].to<JsonArray>();
        for (int p = 0; p < 2; p++) {
            JsonObject cp = cbPools.add<JsonObject>();
            cp["mode"]   = Config::getCoinbaseVerifyMode(p);
            cp["maxFee"] = Config::getCoinbaseMaxFee(p) / 10.0f;
            cp["force"]  = Config::getCoinbaseVerifyForce(p);
        }
    }

    // --- history (optional, same query params as /api/system/info) ---
    if (!shutdown && history_requested) {
        uint64_t end_timestamp = start_timestamp + history_span_ms;
        JsonObject json_history = doc["history"].to<JsonObject>();
        history->exportHistoryData(json_history, start_timestamp, end_timestamp, current_timestamp, history_limit);
    }

    return sendJsonResponse(req, doc);
}
