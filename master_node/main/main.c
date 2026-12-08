/*
 * MASTER (Initiator) node - ESP32-S3 clock synchronization lab
 *
 * - Owns the reference time base (its own esp_timer clock).
 * - Broadcasts its time every SYNC_INTERVAL_MS with ESP-NOW.
 * - Never adjusts its own clock.
 * - Phase 4: toggles GPIO_PULSE_PIN at every whole second of its own clock.
 */
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "espnow.h"
#include "espnow_time.h"
#include "common.h"

static const char *TAG = "MASTER";

#define SYNC_INTERVAL_MS   5000      /* broadcast every 5 s (Listing 5) */

/* Master time base = its own clock. */
static int64_t master_time_us(void)
{
    return esp_timer_get_time();
}

void app_main(void)
{
    /* 1. NVS, Wi-Fi (STA mode) and ESP-NOW initialisation */
    lab_radio_init();

    /* 2. Configure and start the time initiator (master) */
    espnow_time_initiator_config_t config = {
        .sync_interval_ms = SYNC_INTERVAL_MS,
    };
    ESP_ERROR_CHECK(espnow_time_initiator_start(&config));
    ESP_LOGI(TAG, "Initiator started: broadcasting time every %" PRIu32 " ms",
             config.sync_interval_ms);

    /* 3. Phase 4: 1 Hz reference pulse for the oscilloscope (channel 1) */
    lab_pulse_start(master_time_us);

    /* The master never adjusts its own clock.
     * Nothing else is printed, so the serial line stays free for the
     * EDGE reports read by the PC (tools/pc_timesync.py). */
    while (1) {
        vTaskDelay(portMAX_DELAY);
    }
}
