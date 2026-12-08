/*
 * SLAVE (Responder) node - ESP32-S3 clock synchronization lab
 *
 * - Listens for the master's time broadcasts (ESP-NOW).
 * - On every ESP_EVENT_ESPNOW_TIMESYNC_SYNCED event, stores the offset
 *       theta = t_master - t_local          (Eq. 1 of the manual)
 * - Synchronized time = t_local + theta    (Eq. 2 of the manual)
 * - Phase 4: toggles GPIO_PULSE_PIN at every whole second of the
 *   SYNCHRONIZED (master) time base.
 */
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "espnow.h"
#include "espnow_time.h"
#include "common.h"

static const char *TAG = "SLAVE";

/* Hard-correction threshold (ms).
 * The esp-now library only updates its offset when |drift| > max_drift_ms.
 * The manual uses 100 ms; with 100 the slave would let the error grow up to
 * 100 ms before correcting. We use 0 so the offset is refreshed at every round
 * where the measured drift is >= 1 ms (drift is an integer number of ms).
 * Set to 100 to reproduce the manual's configuration. */
#define MAX_DRIFT_MS   0

/* Offset between master time and the local esp_timer, in microseconds. */
static volatile int64_t s_time_offset_us = 0;
static volatile bool    s_synced = false;
static int              s_sync_count = 0;

static void timesync_event_handler(void *arg, esp_event_base_t base,
                                   int32_t event_id, void *event_data)
{
    if (event_id == ESP_EVENT_ESPNOW_TIMESYNC_SYNCED) {
        espnow_timesync_event_t *evt = (espnow_timesync_event_t *)event_data;

        /* theta = t_master - t_local */
        s_time_offset_us = evt->synced_time_us - esp_timer_get_time();
        s_synced = true;
        s_sync_count++;

        /* One CSV-friendly line per round -> parsed by tools/analyze_drift.py
         * format: SYNC,<n>,<local_ms>,<drift_ms>,<offset_us> */
        ESP_LOGI(TAG, "SYNC,%d,%" PRId64 ",%" PRId32 ",%" PRId64,
                 s_sync_count, esp_timer_get_time() / 1000,
                 evt->drift_ms, s_time_offset_us);
        ESP_LOGD(TAG, "from master " MACSTR, MAC2STR(evt->src_addr));
    }
}

/* Synchronized time in microseconds (Eq. 2). */
static int64_t get_synced_time_us(void)
{
    return esp_timer_get_time() + s_time_offset_us;
}

void app_main(void)
{
    /* 1. NVS, Wi-Fi (STA mode) and ESP-NOW initialisation */
    lab_radio_init();

    /* 2. Subscribe to the time-synchronization events */
    ESP_ERROR_CHECK(esp_event_handler_register(ESP_EVENT_ESPNOW, ESP_EVENT_ANY_ID,
                                               timesync_event_handler, NULL));

    /* 3. Configure and start the time responder (slave) */
    espnow_time_responder_config_t config = {
        .max_drift_ms = MAX_DRIFT_MS,
    };
    ESP_ERROR_CHECK(espnow_time_responder_start(&config));

    /* 4. Request an initial synchronization, retry until the first SYNC */
    while (!s_synced) {
        espnow_time_responder_request();
        ESP_LOGI(TAG, "Waiting for master...");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }

    /* 5. Phase 4: pulse aligned to the synchronized time (channel 2) */
    lab_pulse_start(get_synced_time_us);

    /* 6. Application loop: nothing else is printed, so the serial line
     * stays free for the EDGE reports read by the PC. */
    while (1) {
        vTaskDelay(portMAX_DELAY);
    }
}
