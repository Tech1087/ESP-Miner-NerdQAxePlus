#include "esp_log.h"
#include <strings.h>

#include "ArduinoJson.h"
#include "esp_err.h"

#include "http_utils.h"
#include "macros.h"

static const char *TAG = "http_utils";




struct HttpdChunkHeapWriter {
    httpd_req_t* m_req = nullptr;
    bool m_failed = false;

    uint8_t* m_buf = nullptr;
    size_t m_cap = 0;
    size_t m_pos = 0;

    explicit HttpdChunkHeapWriter(httpd_req_t* req, size_t capacity)
        : m_req(req), m_cap(capacity) {
        m_buf = static_cast<uint8_t*>(MALLOC(m_cap));
        if (!m_buf) {
            m_failed = true;
            m_cap = 0;
        }
    }

    ~HttpdChunkHeapWriter() {
        if (m_buf) {
            FREE(m_buf);
            m_buf = nullptr;
        }
    }

    size_t write(uint8_t c) {
        if (m_failed) return 0;
        if (m_pos >= m_cap) {
            flush();
            if (m_failed) return 0;
        }
        m_buf[m_pos++] = c;
        return 1;
    }

    size_t write(const uint8_t* data, size_t len) {
        if (m_failed) return 0;

        size_t written = 0;
        while (len > 0 && !m_failed) {
            const size_t space = m_cap - m_pos;
            if (space == 0) {
                flush();
                continue;
            }

            const size_t n = (len < space) ? len : space;
            memcpy(&m_buf[m_pos], data, n);
            m_pos += n;

            data += n;
            len -= n;
            written += n;

            if (m_pos == m_cap) {
                flush();
            }
        }
        return written;
    }

    void flush() {
        if (m_failed || m_pos == 0) return;

        const esp_err_t err = httpd_resp_send_chunk(
            m_req,
            reinterpret_cast<const char*>(m_buf),
            m_pos
        );
        if (err != ESP_OK) {
            m_failed = true;
            return;
        }
        m_pos = 0;
    }

    esp_err_t finish() {
        flush();
        if (m_failed) return ESP_FAIL;
        return httpd_resp_send_chunk(m_req, nullptr, 0);
    }
};

esp_err_t sendJsonResponse(httpd_req_t* req, JsonDocument& doc)
{
    HttpdChunkHeapWriter w(req, 2048);
    if (w.m_failed) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    serializeJson(doc, w);
    return w.finish();
}

esp_err_t getPostData(httpd_req_t *req)
{
    char *buf = ((rest_server_context_t *) (req->user_ctx))->scratch;
    int received = 0;

    // check the unsigned length first: as an int, >= 2^31 would be negative and
    // pass the check, and buf[total_len] would then write before the buffer
    if (req->content_len >= SCRATCH_BUFSIZE) {
        /* Respond with 500 Internal Server Error */
        ESP_LOGE(TAG, "content too long");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "content too long");
        return ESP_FAIL;
    }

    int total_len = (int) req->content_len;
    int cur_len = 0;

    while (cur_len < total_len) {
        int remaining = total_len - cur_len;
        received = httpd_req_recv(req, buf + cur_len, remaining);
        if (received <= 0) {
            /* Respond with 500 Internal Server Error */
            ESP_LOGE(TAG, "error receiving data");
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "error receiving data");
            return ESP_FAIL;
        }
        cur_len += received;
    }
    buf[total_len] = '\0';
    return ESP_OK;
}

esp_err_t getJsonData(httpd_req_t *req, JsonDocument &doc)
{
    esp_err_t err = getPostData(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = ((rest_server_context_t *) (req->user_ctx))->scratch;

    // Parse the JSON payload
    DeserializationError error = deserializeJson(doc, buf);
    if (error) {
        ESP_LOGE(TAG, "JSON parsing failed: %s", error.c_str());
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }
    return ESP_OK;
}

