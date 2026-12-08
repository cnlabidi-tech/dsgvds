/*
 * common.h - shared settings for the ESP32-S3 clock synchronization lab
 * (same file in master_node and slave_node)
 */
#pragma once

#include <stdint.h>
#include "driver/gpio.h"

/* Both boards MUST use the same Wi-Fi channel (ESP-NOW requirement). */
#define LAB_WIFI_CHANNEL      1

/* GPIO used for the 1 Hz pulse measured on the oscilloscope (Phase 4).
 * GPIO4 is a free pin on ESP32-S3 DevKit boards. */
#define GPIO_PULSE_PIN        GPIO_NUM_4

/* Pulse period: toggle every 1 s. */
#define PULSE_PERIOD_US       1000000LL

/* Pulse generation method:
 *   0 = polling loop in a task   (method of the lab manual, Listings 9/10)
 *   1 = esp_timer one-shot alarm (optional bonus improvement)
 * Build once with 0 and once with 1 to compare the jitter. */
#define PULSE_USE_HW_TIMER    0

/* NVS + Wi-Fi (STA, not connected) + ESP-NOW initialisation. */
void lab_radio_init(void);

/* Function that returns "the time base" in microseconds:
 *   master -> esp_timer_get_time()      (its own clock)
 *   slave  -> get_synced_time_us()      (local clock + offset) */
typedef int64_t (*lab_time_fn_t)(void);

/* Configure GPIO_PULSE_PIN and start the 1 Hz pulse generator.
 * Edges are placed on ABSOLUTE multiples of PULSE_PERIOD_US of the given
 * time base, and the level is derived from the edge index (even = high),
 * so master and slave produce rising edges at the same master instant. */
void lab_pulse_start(lab_time_fn_t time_fn);
