#pragma once
#include "esp_http_server.h"

esp_err_t GET_coredump(httpd_req_t *req);
esp_err_t GET_coredump_summary(httpd_req_t *req);
esp_err_t DELETE_coredump(httpd_req_t *req);
