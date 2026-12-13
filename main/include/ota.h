#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

esp_err_t ota_handle_upload(httpd_req_t *request);
esp_err_t ota_confirm_running_image(void);