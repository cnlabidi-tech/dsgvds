/*
 * common.c - radio stack initialisation shared by master and slave
 * Sequence taken from the espressif/esp-now "get-started" example.
 */
#include "common.h"

#include <stdio.h>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "esp_mac.h"
#include "espnow.h"
#include "espnow_storage.h"

static const char *TAG = "COMMON";

void lab_radio_init(void)
{
    /* 1. NVS (used by the esp-now component and the Wi-Fi driver) */
    espnow_storage_init();

    /* 2. Default event loop (needed for the TIMESYNC events) */
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* 3. Wi-Fi in station mode, NOT connected to any access point */
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));   /* no power save: lower latency */
    ESP_ERROR_CHECK(esp_wifi_start());

    /* 4. Fix the channel: both peers must be on the same channel */
    ESP_ERROR_CHECK(esp_wifi_set_channel(LAB_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE));

    /* 5. ESP-NOW framework */
    espnow_config_t espnow_config = ESPNOW_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(espnow_init(&espnow_config));

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    ESP_LOGI(TAG, "Radio ready - channel %d - MAC " MACSTR, LAB_WIFI_CHANNEL, MAC2STR(mac));
}

static void pulse_gpio_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << GPIO_PULSE_PIN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    gpio_set_level(GPIO_PULSE_PIN, 0);
}

static lab_time_fn_t s_time_fn;
static int64_t s_next_edge;          /* next edge, in the chosen time base (us) */

/* First edge = next multiple of the period strictly in the future. */
static int64_t first_edge(void)
{
    int64_t now = s_time_fn();
    return ((now / PULSE_PERIOD_US) + 1) * PULSE_PERIOD_US;
}

/* Level after an edge: even index -> 1 (rising), odd index -> 0 (falling). */
static inline int level_for_edge(int64_t edge_us)
{
    return ((edge_us / PULSE_PERIOD_US) % 2 == 0) ? 1 : 0;
}

/* Report the edge to the PC over USB serial, right after the GPIO toggle.
 * Format: EDGE,<edge index>,<board time base in us>
 * The PC timestamps the arrival of this line from BOTH boards and computes
 * the difference for the same edge index (tools/pc_timesync.py). */
static void report_edge(int64_t edge_us)
{
    printf("EDGE,%" PRId64 ",%" PRId64 "\n", edge_us / PULSE_PERIOD_US, s_time_fn());
    fflush(stdout);
}

#if PULSE_USE_HW_TIMER
/* ---- Bonus method: one-shot esp_timer re-armed at every edge ---------- */
static esp_timer_handle_t s_timer;

static void arm_timer(void)
{
    int64_t delay = s_next_edge - s_time_fn();
    if (delay < 50) {
        delay = 50;                  /* minimum practical one-shot delay */
    }
    esp_timer_start_once(s_timer, (uint64_t)delay);
}

static void pulse_timer_cb(void *arg)
{
    gpio_set_level(GPIO_PULSE_PIN, level_for_edge(s_next_edge));
    report_edge(s_next_edge);
    s_next_edge += PULSE_PERIOD_US;
    /* If the slave's offset jumped forward, re-align to the time base. */
    if (s_next_edge <= s_time_fn()) {
        s_next_edge = first_edge();
    }
    arm_timer();
}
#else
/* ---- Lab-manual method: polling loop in a task ------------------------ */
static void pulse_task(void *arg)
{
    while (1) {
        int64_t remaining = s_next_edge - s_time_fn();
        if (remaining > 3000) {
            /* Far from the edge: sleep 1 tick (1 ms) so the idle task can
             * run (avoids the task watchdog). */
            vTaskDelay(1);
            continue;
        }
        if (remaining <= 0) {
            gpio_set_level(GPIO_PULSE_PIN, level_for_edge(s_next_edge));
            report_edge(s_next_edge);
            s_next_edge += PULSE_PERIOD_US;
            if (s_next_edge <= s_time_fn()) {
                s_next_edge = first_edge();
            }
        }
        /* Close to the edge (< 3 ms): busy-wait for precision. */
    }
}
#endif

void lab_pulse_start(lab_time_fn_t time_fn)
{
    s_time_fn = time_fn;
    pulse_gpio_init();
    s_next_edge = first_edge();

#if PULSE_USE_HW_TIMER
    const esp_timer_create_args_t args = {
        .callback = pulse_timer_cb,
        .name = "pulse",
    };
    ESP_ERROR_CHECK(esp_timer_create(&args, &s_timer));
    arm_timer();
    ESP_LOGI(TAG, "Pulse on GPIO%d - method: esp_timer (bonus)", GPIO_PULSE_PIN);
#else
    /* Pinned to core 1, away from the Wi-Fi stack on core 0. */
    xTaskCreatePinnedToCore(pulse_task, "pulse", 4096, NULL, 10, NULL, 1);
    ESP_LOGI(TAG, "Pulse on GPIO%d - method: polling task", GPIO_PULSE_PIN);
#endif
}
