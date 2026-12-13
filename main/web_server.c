#include "web_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_config.h"
#include "usb_keyboard.h"
#include "ota.h"
#include "wifi_manager.h"
#include "cJSON.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

static const char *TAG = "web";
static httpd_handle_t http_server;
static httpd_handle_t https_server;
static char last_barcode[BARCODE_MAX_LEN + 1];
static portMUX_TYPE barcode_mux = portMUX_INITIALIZER_UNLOCKED;

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_end");
extern const uint8_t setup_html_start[] asm("_binary_setup_html_start");
extern const uint8_t setup_html_end[] asm("_binary_setup_html_end");
extern const uint8_t server_cert_pem_start[] asm("_binary_server_cert_pem_start");
extern const uint8_t server_cert_pem_end[] asm("_binary_server_cert_pem_end");
extern const uint8_t server_key_pem_start[] asm("_binary_server_key_pem_start");
extern const uint8_t server_key_pem_end[] asm("_binary_server_key_pem_end");

static esp_err_t redirect_to_https(httpd_req_t *request)
{
    httpd_resp_set_status(request, "302 Found");
    httpd_resp_set_hdr(request, "Location", "https://scanpro.local/");
    return httpd_resp_sendstr(request, "Open https://scanpro.local/");
}

static esp_err_t root_http(httpd_req_t *request)
{
    if (!wifi_manager_is_provisioning()) return redirect_to_https(request);
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    return httpd_resp_send(request, (const char *)setup_html_start,
                           setup_html_end - setup_html_start - 1);
}

static esp_err_t root_https(httpd_req_t *request)
{
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, (const char *)index_html_start,
                           index_html_end - index_html_start - 1);
}

static esp_err_t api_status(httpd_req_t *request)
{
    char ip[16];
    wifi_manager_get_ip(ip, sizeof(ip));
    cJSON *json = cJSON_CreateObject();
    if (!json) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                          "Out of memory");
    cJSON_AddStringToObject(json, "version", APP_VERSION);
    cJSON_AddBoolToObject(json, "wifi", wifi_manager_is_connected());
    cJSON_AddBoolToObject(json, "provisioning", wifi_manager_is_provisioning());
    cJSON_AddStringToObject(json, "ip", ip);
    cJSON_AddStringToObject(json, "host", "scanpro.local");
    cJSON_AddBoolToObject(json, "usbKeyboardConnected", usb_keyboard_is_connected());
    cJSON_AddStringToObject(json, "usbKeyboardName", "SCANPRO-S2 USB");
    char *body = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (!body) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                          "Out of memory");
    httpd_resp_set_type(request, "application/json");
    esp_err_t err = httpd_resp_sendstr(request, body);
    free(body);
    return err;
}

static esp_err_t read_request_body(httpd_req_t *request, char **body)
{
    if (!request || !body || request->content_len <= 0 ||
        request->content_len > 512) {
        return ESP_ERR_INVALID_SIZE;
    }
    char *data = calloc((size_t)request->content_len + 1, 1);
    if (!data) return ESP_ERR_NO_MEM;
    size_t received_total = 0;
    while (received_total < (size_t)request->content_len) {
        int received = httpd_req_recv(request, data + received_total,
                                      request->content_len - received_total);
        if (received <= 0) {
            free(data);
            return ESP_FAIL;
        }
        received_total += (size_t)received;
    }
    *body = data;
    return ESP_OK;
}

static esp_err_t api_wifi(httpd_req_t *request)
{
    if (!wifi_manager_is_provisioning()) {
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN,
                                   "Wi-Fi setup is closed");
    }
    char *body = NULL;
    if (read_request_body(request, &body) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Invalid request body");
    }
    cJSON *json = cJSON_Parse(body);
    free(body);
    const cJSON *ssid = json ? cJSON_GetObjectItemCaseSensitive(json, "ssid") : NULL;
    const cJSON *password = json ? cJSON_GetObjectItemCaseSensitive(json, "password") : NULL;
    if (!cJSON_IsString(ssid) || !cJSON_IsString(password)) {
        cJSON_Delete(json);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "SSID and password are required");
    }
    esp_err_t err = wifi_manager_save_credentials(ssid->valuestring,
                                                   password->valuestring);
    cJSON_Delete(json);
    if (err != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Could not save Wi-Fi settings");
    }
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request,
        "{\"ok\":true,\"message\":\"Wi-Fi saved; connecting to your router\"}");
}

static esp_err_t api_scan(httpd_req_t *request)
{
    bool send_enter = true;
    char enter_header[8] = {0};
    if (httpd_req_get_hdr_value_str(request, "X-Scanpro-Enter",
                                    enter_header, sizeof(enter_header)) == ESP_OK) {
        send_enter = strcmp(enter_header, "false") != 0 &&
                     strcmp(enter_header, "0") != 0;
    }
    if (request->content_len == 0 || request->content_len > BARCODE_MAX_LEN) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Barcode length is invalid");
    }
    char input[BARCODE_MAX_LEN + 1] = {0};
    size_t total = 0;
    while (total < (size_t)request->content_len) {
        int received = httpd_req_recv(request, input + total,
                                      request->content_len - total);
        if (received <= 0) {
            return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                       "Barcode data is incomplete");
        }
        total += (size_t)received;
    }
    for (size_t i = 0; i < total; ++i) {
        if (input[i] == '\0' || input[i] == '\r' || input[i] == '\n') {
            return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                       "Barcode contains invalid characters");
        }
    }
    portENTER_CRITICAL(&barcode_mux);
    memcpy(last_barcode, input, total + 1);
    portEXIT_CRITICAL(&barcode_mux);
    ESP_LOGI(TAG, "Barcode received (%u characters)", (unsigned)total);
    usb_keyboard_result_t result = usb_keyboard_send_barcode(input, send_enter);
    const char *keyboard_status = "not_ready";
    switch (result) {
    case USB_KEYBOARD_QUEUED: keyboard_status = "queued"; break;
    case USB_KEYBOARD_NOT_CONNECTED: keyboard_status = "not_connected"; break;
    case USB_KEYBOARD_UNSUPPORTED_CHAR: keyboard_status = "unsupported"; break;
    case USB_KEYBOARD_QUEUE_FULL: keyboard_status = "busy"; break;
    default: break;
    }
    char response[96];
    snprintf(response, sizeof(response), "{\"ok\":true,\"keyboard\":\"%s\"}",
             keyboard_status);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, response);
}

static esp_err_t api_last(httpd_req_t *request)
{
    char copy[BARCODE_MAX_LEN + 1];
    portENTER_CRITICAL(&barcode_mux);
    memcpy(copy, last_barcode, sizeof(copy));
    portEXIT_CRITICAL(&barcode_mux);
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(request, copy);
}

static void register_uri(httpd_handle_t server, const char *uri,
                         httpd_method_t method, esp_err_t (*handler)(httpd_req_t *))
{
    httpd_uri_t item = {
        .uri = uri,
        .method = method,
        .handler = handler,
        .user_ctx = NULL
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &item));
}

esp_err_t web_server_start_http(void)
{
    if (http_server) return ESP_OK;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_handlers = 4;
    config.stack_size = 6144;
    ESP_RETURN_ON_ERROR(httpd_start(&http_server, &config), TAG,
                        "HTTP server start failed");
    register_uri(http_server, "/", HTTP_GET, root_http);
    register_uri(http_server, "/api/status", HTTP_GET, api_status);
    register_uri(http_server, "/api/wifi", HTTP_POST, api_wifi);
    ESP_LOGI(TAG, "Setup HTTP server listening on port 80");
    return ESP_OK;
}

esp_err_t web_server_start_https(void)
{
    if (https_server) return ESP_OK;
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    config.servercert = server_cert_pem_start;
    config.servercert_len = server_cert_pem_end - server_cert_pem_start;
    config.prvtkey_pem = server_key_pem_start;
    config.prvtkey_len = server_key_pem_end - server_key_pem_start;
    config.port_secure = 443;
    config.httpd.max_open_sockets = 4;
    config.httpd.max_uri_handlers = 6;
    config.httpd.stack_size = 8192;

    ESP_RETURN_ON_ERROR(httpd_ssl_start(&https_server, &config), TAG,
                        "HTTPS server start failed");
    register_uri(https_server, "/", HTTP_GET, root_https);
    register_uri(https_server, "/api/status", HTTP_GET, api_status);
    register_uri(https_server, "/api/scan", HTTP_POST, api_scan);
    register_uri(https_server, "/api/last", HTTP_GET, api_last);
    register_uri(https_server, "/api/ota", HTTP_POST, ota_handle_upload);
    ESP_LOGI(TAG, "HTTPS server listening on port 443");
    return ESP_OK;
}
