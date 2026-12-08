/*
 * NTP node - ESP32-S3 clock synchronization lab (NTP version)
 *
 * The SAME firmware runs on both boards (A and B).
 *
 *   PC (pc_ntp_lab.py) = NTP server = reference clock
 *        ^  Wi-Fi (UDP)          ^ USB serial (EDGE lines)
 *        |                       |
 *   board A, board B: NTP clients, 1 Hz pulse on the synchronized time
 *
 * 1. Connect to the lab Wi-Fi (no internet needed).
 * 2. Synchronize with the PC by NTP every SYNC_INTERVAL_MS.
 * 3. Toggle GPIO4 at every whole second of the synchronized time and print
 *    "EDGE,<second>,<time>" on USB: the PC compares the two boards.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "lab_config.h"
#include "wifi.h"
#include "ntp_client.h"
#include "pulse.h"

static const char *TAG = "NODE";

void app_main(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    ESP_LOGI(TAG, "NTP node - MAC " MACSTR, MAC2STR(mac));

    /* 1. Wi-Fi */
    wifi_connect_blocking();

    /* 2. NTP client, wait for the first synchronization */
    ntp_client_start();
    while (!ntp_is_synced()) {
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    ESP_LOGI(TAG, "First NTP synchronization done");

    /* 3. Pulse + EDGE reports on the synchronized time base */
    pulse_start(ntp_get_synced_time_us);

    while (1) {
        vTaskDelay(portMAX_DELAY);
    }
}
