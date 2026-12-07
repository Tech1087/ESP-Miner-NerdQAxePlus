#include "handler_v2_network.h"

#include <string.h>

#include "esp_http_server.h"
#include "esp_timer.h"

#include "ArduinoJson.h"
#include "global_state.h"
#include "http_cors.h"
#include "http_utils.h"
#include "nvs_config.h"
#include "psram_allocator.h"

// GET /api/v2/network
//
// Bitcoin network data the miner already fetches from its mempool endpoint
// (price, tip height, network hashrate/difficulty, recommended fees). The LCD
// used to be the only consumer. The browser can enrich it from `mempoolUrl`.
esp_err_t GET_V2_network(httpd_req_t *req)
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

    // Without a button press on the display the fetcher only runs once at boot.
    // An open web UI keeps its 60 s refresh loop going.
    APIs_FETCHER.enableFetching();

    PSRAMAllocator allocator;
    JsonDocument doc(&allocator);

    int64_t last = APIs_FETCHER.getLastUpdateUs();
    doc["updatedAgeSec"]   = last ? (int32_t) ((esp_timer_get_time() - last) / 1000000) : -1;
    int64_t tip = APIs_FETCHER.getTipUpdateUs();
    doc["tipAgeSec"]       = tip ? (int32_t) ((esp_timer_get_time() - tip) / 1000000) : -1; // the chain check uses the tip only under 300 s
    doc["price"]           = APIs_FETCHER.getPrice();
    doc["blockHeight"]     = APIs_FETCHER.getBlockHeight();
    doc["blocksToHalving"] = APIs_FETCHER.getBlocksToHalving();
    doc["netHash"]         = APIs_FETCHER.getNetHashHs();          // H/s
    doc["netDifficulty"]   = APIs_FETCHER.getNetDifficultyRaw();
    doc["fastestFee"]      = APIs_FETCHER.getFastestFee();
    doc["halfHourFee"]     = APIs_FETCHER.getMidFee();
    doc["hourFee"]         = APIs_FETCHER.getLowestFee();

    char *url = Config::isMempoolCustom() ? Config::getMempoolUrl() : strdup(CONFIG_MEMPOOL_URL);
    doc["mempoolUrl"]    = url ? url : "";
    doc["mempoolCustom"] = Config::isMempoolCustom();
    free(url);

    return sendJsonResponse(req, doc);
}
