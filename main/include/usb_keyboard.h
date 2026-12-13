#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef enum {
    USB_KEYBOARD_QUEUED,
    USB_KEYBOARD_NOT_CONNECTED,
    USB_KEYBOARD_UNSUPPORTED_CHAR,
    USB_KEYBOARD_QUEUE_FULL,
    USB_KEYBOARD_NOT_READY
} usb_keyboard_result_t;

esp_err_t usb_keyboard_init(void);
bool usb_keyboard_is_connected(void);
usb_keyboard_result_t usb_keyboard_send_barcode(const char *text, bool send_enter);
