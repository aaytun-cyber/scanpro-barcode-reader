#include "ota.h"

#include <stdlib.h>
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ota";

static void restart_after_response(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1200));
    esp_restart();
}

esp_err_t ota_confirm_running_image(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (!running || esp_ota_get_state_partition(running, &state) != ESP_OK ||
        state != ESP_OTA_IMG_PENDING_VERIFY) {
        return ESP_OK;
    }
    ESP_LOGI(TAG, "Confirming new firmware image");
    return esp_ota_mark_app_valid_cancel_rollback();
}

esp_err_t ota_handle_upload(httpd_req_t *request)
{
    const esp_partition_t *update = esp_ota_get_next_update_partition(NULL);
    if (!update) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "No OTA partition is available");
    }
    if (request->content_len <= 0 ||
        (size_t)request->content_len > update->size) {
        return httpd_resp_send_err(request, HTTPD_413_CONTENT_TOO_LARGE,
                                   "Firmware file size is invalid");
    }

    esp_ota_handle_t handle = 0;
    esp_err_t err = esp_ota_begin(update, request->content_len, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(err));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not start update");
    }

    char buffer[1024];
    size_t remaining = request->content_len;
    unsigned timeout_count = 0;
    while (remaining > 0) {
        size_t wanted = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        int received = httpd_req_recv(request, buffer, wanted);
        if (received == HTTPD_SOCK_ERR_TIMEOUT && timeout_count++ < 5) continue;
        if (received <= 0) {
            esp_ota_abort(handle);
            return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                       "Firmware upload was interrupted");
        }
        timeout_count = 0;
        err = esp_ota_write(handle, buffer, (size_t)received);
        if (err != ESP_OK) {
            esp_ota_abort(handle);
            ESP_LOGE(TAG, "esp_ota_write failed: %s", esp_err_to_name(err));
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                       "Could not write firmware");
        }
        remaining -= (size_t)received;
    }

    err = esp_ota_end(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Image validation failed: %s", esp_err_to_name(err));
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Firmware image validation failed");
    }
    err = esp_ota_set_boot_partition(update);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not select new firmware: %s", esp_err_to_name(err));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not activate firmware");
    }

    httpd_resp_set_type(request, "application/json");
    esp_err_t send_err = httpd_resp_sendstr(request,
        "{\"ok\":true,\"message\":\"Update installed; device is restarting\"}");
    if (xTaskCreate(restart_after_response, "ota_restart", 2048, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Could not start restart task; restart the device manually");
    }
    return send_err;
}