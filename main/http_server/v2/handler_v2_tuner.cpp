#include "handler_v2_tuner.h"

#include "esp_http_server.h"

#include "ArduinoJson.h"
#include "global_state.h"
#include "http_cors.h"
#include "http_utils.h"
#include "psram_allocator.h"
#include "tuner/auto_tuner.h"

// GET /api/v2/tuner
// Auto-tuner status: state, running point, per-chip stability from the last window,
// the last proven point and the most recent decisions (newest first).
esp_err_t GET_V2_tuner(httpd_req_t *req)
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

    PSRAMAllocator allocator;
    JsonDocument doc(&allocator);
    AUTO_TUNER.statusJson(doc.to<JsonObject>());
    AUTO_TUNER.boardLimitsJson(doc["board"].to<JsonObject>());
    return sendJsonResponse(req, doc);
}

// POST /api/v2/tuner/reset
// Forget the last proven point and plateau; the tuner keeps running from where it is.
esp_err_t POST_V2_tuner_reset(httpd_req_t *req)
{
    ConGuard g(http_server, req);

    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    if (set_cors_headers(req) != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    AUTO_TUNER.forgetLearned();
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}
