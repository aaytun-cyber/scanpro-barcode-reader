idf_component_register(
    SRCS "app_main.c" "wifi_manager.c" "web_server.c" "ota.c"
         "usb_keyboard.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES app_update cjson esp_event esp_http_server esp_https_server
                  esp_netif esp_system esp_wifi freertos mdns mbedtls esp_tinyusb
                  nvs_flash
    EMBED_TXTFILES "web/index.html" "web/setup.html" "server_cert.pem" "server_key.pem"
)
