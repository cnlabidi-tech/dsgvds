idf_component_register(SRCS "main.c" "wifi.c" "ntp_client.c" "pulse.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_timer driver lwip)
