#include "wifi_manager.h"

#include <stdio.h>
#include <string.h>
#include "app_config.h"
#include "web_server.h"
#include "esp_event.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#define WIFI_GOT_IP_BIT BIT0
#define WIFI_DISCONNECTED_BIT BIT1
#define WIFI_CREDENTIALS_CHANGED_BIT BIT2

static const char *TAG = "wifi";
static EventGroupHandle_t wifi_events;
static esp_netif_t *sta_netif;
static esp_netif_t *ap_netif;
static bool wifi_started;
static volatile bool connected;
static volatile bool provisioning;
static volatile bool setup_ap_started;
static bool saved_credentials;
static bool mdns_started;
static bool https_started;
static char setup_ssid[33];
static char setup_password[24];
static char current_ip[16] = "0.0.0.0";
static TickType_t disconnected_since;

static esp_err_t load_credentials(char *ssid, size_t ssid_size,
                                  char *password, size_t password_size)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(WIFI_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) return err;
    size_t ssid_len = ssid_size;
    size_t password_len = password_size;
    err = nvs_get_str(handle, "ssid", ssid, &ssid_len);
    if (err == ESP_OK) err = nvs_get_str(handle, "wifi_pw", password, &password_len);
    nvs_close(handle);
    return err;
}

static void make_setup_credentials(void)
{
    if (setup_ssid[0]) return;
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(setup_ssid, sizeof(setup_ssid), "SCANPRO-SETUP-%02X%02X", mac[4], mac[5]);
    strlcpy(setup_password, SETUP_AP_PASSWORD, sizeof(setup_password));
}

static esp_err_t configure_setup_ap(void)
{
    make_setup_credentials();
    wifi_config_t ap_config = {0};
    strlcpy((char *)ap_config.ap.ssid, setup_ssid, sizeof(ap_config.ap.ssid));
    strlcpy((char *)ap_config.ap.password, setup_password, sizeof(ap_config.ap.password));
    ap_config.ap.ssid_len = strlen(setup_ssid);
    ap_config.ap.ssid_hidden = 0;
    ap_config.ap.channel = 1;
    ap_config.ap.max_connection = 2;
    ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;

    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &ap_config);
    if (err == ESP_OK && !wifi_started) {
        err = esp_wifi_start();
        if (err == ESP_OK) {
            wifi_started = true;
            esp_err_t power_err = esp_wifi_set_max_tx_power(78);
            if (power_err != ESP_OK) ESP_LOGW(TAG, "Could not set AP transmit power: %s", esp_err_to_name(power_err));
        }
    }
    if (err == ESP_OK) {
        setup_ap_started = true;
        provisioning = true;
        ESP_LOGW(TAG, "Setup network: %s", setup_ssid);
        ESP_LOGW(TAG, "Setup network password: %s", setup_password);
        ESP_LOGW(TAG, "Open http://192.168.4.1/ from the connected phone");
    }
    return err;
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) {
        ESP_LOGI(TAG, "SoftAP beacon started; setup SSID=%s, channel=1", setup_ssid);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *event = (wifi_event_sta_disconnected_t *)data;
        connected = false;
        snprintf(current_ip, sizeof(current_ip), "0.0.0.0");
        ESP_LOGW(TAG, "Station disconnected; reason=%u",
                 event ? event->reason : 0);
        xEventGroupSetBits(wifi_events, WIFI_DISCONNECTED_BIT);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        if (event) {
            snprintf(current_ip, sizeof(current_ip), IPSTR,
                     IP2STR(&event->ip_info.ip));
        }
        connected = true;
        ESP_LOGI(TAG, "Connected; DHCP address=%s", current_ip);
        xEventGroupSetBits(wifi_events, WIFI_GOT_IP_BIT);
    }
}

static void start_mdns_and_https(void)
{
    if (!mdns_started) {
        esp_err_t err = mdns_init();
        if (err == ESP_OK) {
            err = mdns_hostname_set("scanpro");
            if (err == ESP_OK) {
                err = mdns_instance_name_set("SCAN PRO Barcode Reader");
            }
            if (err == ESP_OK) {
                err = mdns_service_add(NULL, "https", "tcp", 443, NULL, 0);
            }
        }
        if (err == ESP_OK) {
            mdns_started = true;
            ESP_LOGI(TAG, "mDNS ready: scanpro.local");
        } else {
            ESP_LOGE(TAG, "mDNS startup failed: %s", esp_err_to_name(err));
        }
    }
    if (!https_started) {
        esp_err_t err = web_server_start_https();
        if (err == ESP_OK) {
            https_started = true;
            ESP_LOGI(TAG, "Secure panel: https://scanpro.local/");
            ESP_LOGI(TAG, "Barcode API: POST https://scanpro.local/api/scan");
        } else {
            ESP_LOGE(TAG, "HTTPS startup failed: %s", esp_err_to_name(err));
        }
    }
}

static void wifi_control_task(void *arg)
{
    (void)arg;
    disconnected_since = xTaskGetTickCount();
    uint32_t retry_delay_ms = 1000;

    for (;;) {
        EventBits_t bits = xEventGroupWaitBits(
            wifi_events,
            WIFI_GOT_IP_BIT | WIFI_DISCONNECTED_BIT | WIFI_CREDENTIALS_CHANGED_BIT,
            pdTRUE, pdFALSE, pdMS_TO_TICKS(1000));

        if (bits & WIFI_GOT_IP_BIT) {
            disconnected_since = xTaskGetTickCount();
            retry_delay_ms = 1000;
            if (setup_ap_started) {
                vTaskDelay(pdMS_TO_TICKS(1500));
                esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
                if (err == ESP_OK) {
                    setup_ap_started = false;
                    provisioning = false;
                    ESP_LOGI(TAG, "Home Wi-Fi connected; setup AP closed");
                } else {
                    ESP_LOGW(TAG, "Could not close setup AP: %s", esp_err_to_name(err));
                }
            }
            start_mdns_and_https();
        }

        if (bits & WIFI_DISCONNECTED_BIT) {
            if (connected) continue;
            if (disconnected_since == 0) disconnected_since = xTaskGetTickCount();
        }

        if (connected || !saved_credentials) continue;

        TickType_t now = xTaskGetTickCount();
        if (!setup_ap_started &&
            (now - disconnected_since) >= pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS)) {
            esp_err_t ap_err = configure_setup_ap();
            if (ap_err != ESP_OK) {
                ESP_LOGE(TAG, "Could not start setup AP: %s", esp_err_to_name(ap_err));
            }
        }

        vTaskDelay(pdMS_TO_TICKS(retry_delay_ms));
        if (!connected) {
            esp_err_t err = esp_wifi_connect();
            if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
                ESP_LOGW(TAG, "Reconnect request failed: %s", esp_err_to_name(err));
            }
            retry_delay_ms *= 2;
            if (retry_delay_ms > WIFI_RETRY_MAX_MS) retry_delay_ms = WIFI_RETRY_MAX_MS;
        }
    }
}

esp_err_t wifi_manager_init(void)
{
    wifi_events = xEventGroupCreate();
    if (!wifi_events) return ESP_ERR_NO_MEM;

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init failed");
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    sta_netif = esp_netif_create_default_wifi_sta();
    ap_netif = esp_netif_create_default_wifi_ap();
    if (!sta_netif || !ap_netif) return ESP_ERR_NO_MEM;

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_config), TAG, "Wi-Fi init failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                   wifi_event_handler, NULL),
                        TAG, "Wi-Fi event registration failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                   wifi_event_handler, NULL),
                        TAG, "IP event registration failed");
    return ESP_OK;
}

esp_err_t wifi_manager_start(void)
{
    if (xTaskCreate(wifi_control_task, "wifi_control", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    char ssid[WIFI_SSID_MAX_LEN + 1] = {0};
    char password[WIFI_PASSWORD_MAX_LEN + 1] = {0};
    esp_err_t load_err = load_credentials(ssid, sizeof(ssid), password, sizeof(password));
    saved_credentials = load_err == ESP_OK && ssid[0] != '\0';

    if (saved_credentials) {
        wifi_config_t config = {0};
        strlcpy((char *)config.sta.ssid, ssid, sizeof(config.sta.ssid));
        strlcpy((char *)config.sta.password, password, sizeof(config.sta.password));
        ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "STA mode failed");
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &config), TAG, "STA config failed");
        ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start failed");
        wifi_started = true;
        ESP_LOGI(TAG, "Connecting to saved Wi-Fi; waiting for DHCP");
        return esp_wifi_connect();
    }

    provisioning = true;
    ESP_LOGI(TAG, "No saved Wi-Fi; starting first-time setup network");
    return configure_setup_ap();
}

esp_err_t wifi_manager_save_credentials(const char *ssid, const char *password)
{
    if (!ssid || !ssid[0] || strlen(ssid) > WIFI_SSID_MAX_LEN ||
        !password || strlen(password) > WIFI_PASSWORD_MAX_LEN) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t handle;
    esp_err_t err = nvs_open(WIFI_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_set_str(handle, "ssid", ssid);
    if (err == ESP_OK) err = nvs_set_str(handle, "wifi_pw", password);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) return err;

    saved_credentials = true;
    provisioning = true;
    disconnected_since = xTaskGetTickCount();
    wifi_config_t config = {0};
    strlcpy((char *)config.sta.ssid, ssid, sizeof(config.sta.ssid));
    strlcpy((char *)config.sta.password, password, sizeof(config.sta.password));
    err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (err == ESP_OK) err = esp_wifi_connect();
    if (err == ESP_OK) {
        xEventGroupSetBits(wifi_events, WIFI_CREDENTIALS_CHANGED_BIT);
        ESP_LOGI(TAG, "Credentials saved; connecting to configured Wi-Fi");
    }
    return err;
}

bool wifi_manager_is_connected(void)
{
    return connected;
}

bool wifi_manager_is_provisioning(void)
{
    return provisioning;
}

void wifi_manager_get_ip(char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    snprintf(out, out_size, "%s", current_ip);
}
