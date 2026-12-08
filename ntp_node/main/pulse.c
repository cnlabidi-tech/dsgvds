/*
 * pulse.c - 1 Hz pulse on GPIO_PULSE_PIN aligned to a time base, and an
 * EDGE line printed to the PC at every edge (read by tools/pc_ntp_lab.py).
 */
#include <stdio.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lab_config.h"
#include "pulse.h"
#include "ntp_client.h"

static const char *TAG = "PULSE";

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

static pulse_time_fn_t s_time_fn;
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
    char line[48];
    snprintf(line, sizeof(line), "EDGE,%" PRId64 ",%" PRId64, edge_us / PULSE_PERIOD_US, s_time_fn());
    ntp_report_to_pc(line);          /* over Wi-Fi: works with power only */
    printf("%s\n", line);           /* over USB: if a data cable is used */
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

void pulse_start(pulse_time_fn_t time_fn)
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
