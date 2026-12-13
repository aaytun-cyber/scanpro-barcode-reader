#include <stdio.h>
#include "app_config.h"
#include "usb_keyboard.h"
#include "ota.h"
#include "web_server.h"
#include "wifi_manager.h"
#include "esp_err.h"
#include "esp_log.h"
#include "nvs_flash.h"

static const char *TAG = "scanpro";

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS layout changed; recovering NVS partition");
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    err = usb_keyboard_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB keyboard init failed: %s; Wi-Fi panel stays available",
                 esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "%s firmware v%s starting", APP_NAME, APP_VERSION);
    ESP_ERROR_CHECK(wifi_manager_init());
    ESP_ERROR_CHECK(web_server_start_http());
    ESP_ERROR_CHECK(wifi_manager_start());

    /* The HTTP setup portal is available even before home Wi-Fi is configured. */
    ESP_ERROR_CHECK(ota_confirm_running_image());
    ESP_LOGI(TAG, "Ready; setup portal: http://192.168.4.1/; normal panel: https://scanpro.local/");
}
