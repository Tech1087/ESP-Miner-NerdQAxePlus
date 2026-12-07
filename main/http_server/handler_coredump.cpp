// Remote access to the core dump partition, for units without a USB monitor.
//
//   GET    /api/system/coredump/summary  -> JSON: task, PC, exception cause, backtrace addresses
//   GET    /api/system/coredump          -> raw core dump image (decode with idf.py coredump-info)
//   DELETE /api/system/coredump          -> erase the stored dump
//
// Requires CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y and CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF=y.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "sdkconfig.h"

#include "global_state.h"
#include "http_cors.h"
#include "http_utils.h"
#include "handler_coredump.h"

#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
#include "esp_core_dump.h"
#include "esp_flash.h"
#endif

static const char *TAG = "http_coredump";

#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH

static bool coredump_available(size_t *addr, size_t *size)
{
    if (esp_core_dump_image_check() != ESP_OK) {
        return false;
    }
    if (esp_core_dump_image_get(addr, size) != ESP_OK || *size == 0) {
        return false;
    }
    return true;
}

esp_err_t GET_coredump(httpd_req_t *req)
{
    ConGuard g(http_server, req);

    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    size_t addr = 0, size = 0;
    if (!coredump_available(&addr, &size)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no core dump stored");
    }

    const size_t CHUNK = 4096;
    uint8_t *buf = (uint8_t *) malloc(CHUNK);
    if (!buf) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
    }

    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"coredump.bin\"");

    esp_err_t ret = ESP_OK;
    for (size_t off = 0; off < size; off += CHUNK) {
        size_t n = (size - off) < CHUNK ? (size - off) : CHUNK;
        ret = esp_flash_read(NULL, buf, addr + off, n);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "flash read failed at 0x%x: %s", (unsigned) (addr + off), esp_err_to_name(ret));
            break;
        }
        ret = httpd_resp_send_chunk(req, (const char *) buf, n);
        if (ret != ESP_OK) {
            break;
        }
    }
    free(buf);

    if (ret == ESP_OK) {
        ret = httpd_resp_send_chunk(req, NULL, 0);
    }
    return ret;
}

esp_err_t GET_coredump_summary(httpd_req_t *req)
{
    ConGuard g(http_server, req);

    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }

    httpd_resp_set_type(req, "application/json");

    size_t addr = 0, size = 0;
    if (!coredump_available(&addr, &size)) {
        return httpd_resp_sendstr(req, "{\"available\":false}");
    }

#if CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
    esp_core_dump_summary_t *s = (esp_core_dump_summary_t *) calloc(1, sizeof(esp_core_dump_summary_t));
    if (!s) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
    }
    esp_err_t err = esp_core_dump_get_summary(s);
    if (err != ESP_OK) {
        free(s);
        char msg[96];
        snprintf(msg, sizeof(msg), "{\"available\":true,\"size\":%u,\"summary_error\":\"%s\"}", (unsigned) size,
                 esp_err_to_name(err));
        return httpd_resp_sendstr(req, msg);
    }

    char out[1024];
    int o = snprintf(out, sizeof(out),
                     "{\"available\":true,\"size\":%u,\"task\":\"%s\",\"pc\":\"0x%08lx\","
                     "\"exc_cause\":%lu,\"exc_vaddr\":\"0x%08lx\",\"bt_corrupted\":%s,\"backtrace\":\"",
                     (unsigned) size, s->exc_task, (unsigned long) s->exc_pc,
                     (unsigned long) s->ex_info.exc_cause, (unsigned long) s->ex_info.exc_vaddr,
                     s->exc_bt_info.corrupted ? "true" : "false");
    for (uint32_t i = 0; i < s->exc_bt_info.depth && o < (int) sizeof(out) - 16; i++) {
        o += snprintf(out + o, sizeof(out) - o, "%s0x%08lx", i ? " " : "", (unsigned long) s->exc_bt_info.bt[i]);
    }
    snprintf(out + o, sizeof(out) - o, "\"}");
    free(s);
    return httpd_resp_sendstr(req, out);
#else
    char msg[64];
    snprintf(msg, sizeof(msg), "{\"available\":true,\"size\":%u}", (unsigned) size);
    return httpd_resp_sendstr(req, msg);
#endif
}

esp_err_t DELETE_coredump(httpd_req_t *req)
{
    ConGuard g(http_server, req);

    if (is_network_allowed(req) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    }
    esp_err_t err = esp_core_dump_image_erase();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, err == ESP_OK ? "{\"erased\":true}" : "{\"erased\":false}");
}

#else // !CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH

esp_err_t GET_coredump(httpd_req_t *req)
{
    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "core dump to flash not enabled in this build");
}
esp_err_t GET_coredump_summary(httpd_req_t *req)
{
    return GET_coredump(req);
}
esp_err_t DELETE_coredump(httpd_req_t *req)
{
    return GET_coredump(req);
}

#endif
