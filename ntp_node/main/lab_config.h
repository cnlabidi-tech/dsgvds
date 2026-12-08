/*
 * lab_config.h - settings to edit BEFORE building (same firmware on both boards)
 */
#pragma once

#include "driver/gpio.h"

/* ---- Wi-Fi network (no internet needed) -------------------------------- */
#define WIFI_SSID            "YOUR_WIFI_NAME"
#define WIFI_PASS            "YOUR_WIFI_PASSWORD"

/* ---- NTP server = the PC running tools/pc_ntp_lab.py ------------------- */
/* Leave "" to find the PC automatically (broadcast discovery), or write the
 * PC's IP address, e.g. "192.168.1.10" (shown by pc_ntp_lab.py at start). */
#define NTP_SERVER_IP        ""
#define NTP_SERVER_PORT      12300     /* must match pc_ntp_lab.py --port */

/* ---- NTP client behaviour ---------------------------------------------- */
#define SYNC_INTERVAL_MS     5000      /* one synchronization round every 5 s */
#define SAMPLES_PER_ROUND    8         /* requests per round, best one kept   */
#define NTP_TIMEOUT_MS       200       /* wait for each reply                 */

/* ---- 1 Hz pulse + EDGE report to the PC -------------------------------- */
#define GPIO_PULSE_PIN       GPIO_NUM_4
#define PULSE_PERIOD_US      1000000LL

/* 0 = polling task (manual's method), 1 = esp_timer alarm (bonus) */
#define PULSE_USE_HW_TIMER   0
