#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

esp_err_t wifi_manager_init(void);
esp_err_t wifi_manager_start(void);
esp_err_t wifi_manager_save_credentials(const char *ssid, const char *password);
bool wifi_manager_is_connected(void);
bool wifi_manager_is_provisioning(void);
void wifi_manager_get_ip(char *out, size_t out_size);