#include "usb_keyboard.h"

#include <stdint.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "tinyusb_default_config.h"
#include "class/hid/hid_device.h"

#define BARCODE_QUEUE_DEPTH 3
#define KEYBOARD_REPORT_ID 1
#define CDC_INTERFACE_NUMBER 0
#define HID_INTERFACE_NUMBER 2
#define USB_CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_DESC_LEN)
#define HID_REPORT_TIMEOUT_MS 1000
#define HID_KEY_HOLD_MS 12
#define HID_KEY_GAP_MS 12

static const char *TAG = "usb_keyboard";
static const uint8_t keyboard_report_descriptor[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(KEYBOARD_REPORT_ID))
};
static const char *usb_strings[] = {
    (const char[]){0x09, 0x04},
    "SCAN PRO",
    "SCANPRO-S2 USB Keyboard",
    "SCANPRO-S2",
    "USB Serial Console",
    "Barcode Keyboard"
};

static const uint8_t usb_configuration_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, 3, 0, USB_CONFIG_TOTAL_LEN,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_CDC_DESCRIPTOR(CDC_INTERFACE_NUMBER, 4, 0x81, 8, 0x02, 0x82, 64),
    TUD_HID_DESCRIPTOR(HID_INTERFACE_NUMBER, 5, HID_ITF_PROTOCOL_KEYBOARD,
                       sizeof(keyboard_report_descriptor), 0x83, 16, 10)
};

typedef struct {
    char text[129];
    bool send_enter;
} barcode_message_t;

static QueueHandle_t barcode_queue;
static bool initialized;

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return keyboard_report_descriptor;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t requested_length)
{
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)requested_length;
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t buffer_size)
{
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)buffer_size;
}

static bool ascii_to_hid(char ch, uint8_t *modifier, uint8_t *key)
{
    *modifier = 0;
    if (ch >= 'a' && ch <= 'z') { *key = 4 + (uint8_t)(ch - 'a'); return true; }
    if (ch >= 'A' && ch <= 'Z') { *modifier = 2; *key = 4 + (uint8_t)(ch - 'A'); return true; }
    if (ch >= '1' && ch <= '9') { *key = 30 + (uint8_t)(ch - '1'); return true; }
    if (ch == '0') { *key = 39; return true; }

    switch (ch) {
    case ' ': *key = 44; return true;
    case '-': *key = 45; return true; case '_': *modifier = 2; *key = 45; return true;
    case '=': *key = 46; return true; case '+': *modifier = 2; *key = 46; return true;
    case '[': *key = 47; return true; case '{': *modifier = 2; *key = 47; return true;
    case ']': *key = 48; return true; case '}': *modifier = 2; *key = 48; return true;
    case '\\': *key = 49; return true; case '|': *modifier = 2; *key = 49; return true;
    case ';': *key = 51; return true; case ':': *modifier = 2; *key = 51; return true;
    case '\'': *key = 52; return true; case '"': *modifier = 2; *key = 52; return true;
    case '`': *key = 53; return true; case '~': *modifier = 2; *key = 53; return true;
    case ',': *key = 54; return true; case '<': *modifier = 2; *key = 54; return true;
    case '.': *key = 55; return true; case '>': *modifier = 2; *key = 55; return true;
    case '/': *key = 56; return true; case '?': *modifier = 2; *key = 56; return true;
    case '!': *modifier = 2; *key = 30; return true;
    case '@': *modifier = 2; *key = 31; return true;
    case '#': *modifier = 2; *key = 32; return true;
    case '$': *modifier = 2; *key = 33; return true;
    case '%': *modifier = 2; *key = 34; return true;
    case '^': *modifier = 2; *key = 35; return true;
    case '&': *modifier = 2; *key = 36; return true;
    case '*': *modifier = 2; *key = 37; return true;
    case '(': *modifier = 2; *key = 38; return true;
    case ')': *modifier = 2; *key = 39; return true;
    default: return false;
    }
}

static bool wait_hid_ready(uint32_t timeout_ms)
{
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    while (tud_mounted()) {
        if (tud_hid_ready()) return true;
        if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) return false;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return false;
}

static bool send_report(uint8_t modifier, const uint8_t keys[6])
{
    if (!wait_hid_ready(HID_REPORT_TIMEOUT_MS)) return false;
    return tud_hid_keyboard_report(KEYBOARD_REPORT_ID, modifier, keys);
}

/* Never send another key while the host may still consider one held. */
static bool release_all_keys(void)
{
    const uint8_t no_keys[6] = {0};
    while (tud_mounted()) {
        if (!wait_hid_ready(HID_REPORT_TIMEOUT_MS)) continue;
        if (!tud_hid_keyboard_report(KEYBOARD_REPORT_ID, 0, no_keys)) continue;
        if (wait_hid_ready(HID_REPORT_TIMEOUT_MS)) return true;
    }
    return false;
}

static bool send_key(uint8_t modifier, uint8_t key)
{
    const uint8_t keys[6] = {key, 0, 0, 0, 0, 0};
    if (!send_report(modifier, keys)) return false;
    vTaskDelay(pdMS_TO_TICKS(HID_KEY_HOLD_MS));
    if (!release_all_keys()) return false;
    vTaskDelay(pdMS_TO_TICKS(HID_KEY_GAP_MS));
    return true;
}

static void barcode_sender_task(void *arg)
{
    (void)arg;
    barcode_message_t message;
    for (;;) {
        if (xQueueReceive(barcode_queue, &message, portMAX_DELAY) != pdTRUE) continue;
        bool failed = !release_all_keys();
        for (size_t i = 0; !failed && message.text[i]; ++i) {
            uint8_t modifier, key;
            if (!ascii_to_hid(message.text[i], &modifier, &key) ||
                !send_key(modifier, key)) {
                failed = true;
            }
        }
        if (!failed && message.send_enter && !send_key(0, HID_KEY_ENTER)) failed = true;
        if (failed) {
            ESP_LOGE(TAG, "USB keyboard report failed; clearing pending barcode data");
            if (tud_mounted()) (void)release_all_keys();
            xQueueReset(barcode_queue);
        }
    }
}

esp_err_t usb_keyboard_init(void)
{
    if (initialized) return ESP_OK;
    barcode_queue = xQueueCreate(BARCODE_QUEUE_DEPTH, sizeof(barcode_message_t));
    if (!barcode_queue) return ESP_ERR_NO_MEM;

    tinyusb_config_t config = TINYUSB_DEFAULT_CONFIG();
    config.descriptor.device = NULL;
    config.descriptor.full_speed_config = usb_configuration_descriptor;
    config.descriptor.string = usb_strings;
    config.descriptor.string_count = sizeof(usb_strings) / sizeof(usb_strings[0]);
    ESP_RETURN_ON_ERROR(tinyusb_driver_install(&config), TAG, "TinyUSB install failed");

    const tinyusb_config_cdcacm_t cdc_config = {
        .cdc_port = TINYUSB_CDC_ACM_0,
        .callback_rx = NULL,
        .callback_rx_wanted_char = NULL,
        .callback_line_state_changed = NULL,
        .callback_line_coding_changed = NULL
    };
    ESP_RETURN_ON_ERROR(tinyusb_cdcacm_init(&cdc_config), TAG, "USB serial init failed");
    ESP_RETURN_ON_ERROR(tinyusb_console_init(TINYUSB_CDC_ACM_0), TAG,
                        "USB serial console init failed");

    if (xTaskCreate(barcode_sender_task, "barcode_usb_tx", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    initialized = true;
    ESP_LOGI(TAG, "USB HID keyboard and USB serial ready; connect the S2 Mini by data cable");
    return ESP_OK;
}

bool usb_keyboard_is_connected(void)
{
    return initialized && tud_mounted() && tud_hid_ready();
}

usb_keyboard_result_t usb_keyboard_send_barcode(const char *text, bool send_enter)
{
    if (!initialized || !barcode_queue) return USB_KEYBOARD_NOT_READY;
    if (!usb_keyboard_is_connected()) return USB_KEYBOARD_NOT_CONNECTED;
    if (!text || !*text) return USB_KEYBOARD_UNSUPPORTED_CHAR;

    barcode_message_t message = {0};
    size_t length = strnlen(text, sizeof(message.text));
    if (length == sizeof(message.text)) return USB_KEYBOARD_UNSUPPORTED_CHAR;
    for (size_t i = 0; i < length; ++i) {
        uint8_t modifier, key;
        if (!ascii_to_hid(text[i], &modifier, &key)) return USB_KEYBOARD_UNSUPPORTED_CHAR;
    }
    memcpy(message.text, text, length + 1);
    message.send_enter = send_enter;
    return xQueueSend(barcode_queue, &message, 0) == pdTRUE
        ? USB_KEYBOARD_QUEUED : USB_KEYBOARD_QUEUE_FULL;
}
