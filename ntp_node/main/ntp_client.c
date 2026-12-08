/*
 * ntp_client.c - minimal NTP (RFC 5905) client written for the lab
 *
 * One exchange = 4 timestamps:
 *     T1  client sends the request        (client clock)
 *     T2  server receives it              (server clock = PC)
 *     T3  server sends the reply          (server clock = PC)
 *     T4  client receives the reply       (client clock)
 *
 *     offset  theta = ((T2 - T1) + (T3 - T4)) / 2
 *     delay   delta = (T4 - T1) - (T3 - T2)
 *
 * Unlike the one-way ESP-NOW broadcast, NTP measures the round trip, so the
 * transmission delay is compensated (assuming a symmetric path).
 *
 * Each round sends SAMPLES_PER_ROUND requests and keeps the sample with the
 * SMALLEST delay (the NTP "clock filter" idea: the least delayed packet is
 * the least disturbed one).
 *
 * Client clock = esp_timer (microseconds since boot).
 * Server clock = PC, converted to microseconds since 1970 (Unix time).
 */
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include <stdio.h>
#include "esp_mac.h"
#include "lab_config.h"
#include "ntp_client.h"

static const char *TAG = "NTP";

#define NTP_PACKET_SIZE       48
#define NTP_UNIX_OFFSET_S     2208988800ULL   /* seconds from 1900 to 1970 */

static volatile int64_t s_offset_us = 0;     /* theta */
static volatile bool    s_synced = false;
static struct sockaddr_in s_server;
static bool s_server_known = false;

bool ntp_is_synced(void) { return s_synced; }

static int  s_report_sock = -1;
static char s_board_id[8] = "????";

void ntp_report_to_pc(const char *line)
{
    if (s_report_sock < 0 || !s_server_known) {
        return;
    }
    char buf[96];
    int n = snprintf(buf, sizeof(buf), "%s,%s", s_board_id, line);
    struct sockaddr_in dst = s_server;
    dst.sin_port = htons(NTP_SERVER_PORT + 1);
    sendto(s_report_sock, buf, n, 0, (struct sockaddr *)&dst, sizeof(dst));
}

int64_t ntp_get_synced_time_us(void)
{
    return esp_timer_get_time() + s_offset_us;
}

/* 64-bit NTP timestamp (big endian, 32.32 since 1900) -> Unix microseconds */
static int64_t ntp_to_unix_us(const uint8_t *p)
{
    uint32_t sec  = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    uint32_t frac = ((uint32_t)p[4] << 24) | ((uint32_t)p[5] << 16) | ((uint32_t)p[6] << 8) | p[7];
    int64_t us = ((int64_t)sec - (int64_t)NTP_UNIX_OFFSET_S) * 1000000LL;
    us += ((uint64_t)frac * 1000000ULL) >> 32;
    return us;
}

/* One request/reply. Returns true and fills offset/delay on success. */
static bool ntp_exchange(int sock, int64_t *offset_us, int64_t *delay_us)
{
    uint8_t pkt[NTP_PACKET_SIZE] = { 0 };
    pkt[0] = (0 << 6) | (4 << 3) | 3;          /* LI=0, VN=4, Mode=3 (client) */

    int64_t t1 = esp_timer_get_time();
    /* Transmit-timestamp field: we put T1 there (opaque for the server); the
     * server copies it into "originate", which lets us match the reply. */
    for (int i = 0; i < 8; i++) {
        pkt[40 + i] = (uint8_t)((uint64_t)t1 >> (56 - 8 * i));
    }

    struct sockaddr_in dst = s_server;
    if (!s_server_known) {
        dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);   /* discovery */
    }
    if (sendto(sock, pkt, sizeof(pkt), 0, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
        return false;
    }

    uint8_t rx[NTP_PACKET_SIZE];
    struct sockaddr_in from;
    socklen_t flen = sizeof(from);
    int n = recvfrom(sock, rx, sizeof(rx), 0, (struct sockaddr *)&from, &flen);
    int64_t t4 = esp_timer_get_time();
    if (n < NTP_PACKET_SIZE || (rx[0] & 0x07) != 4) {   /* Mode 4 = server */
        return false;
    }
    if (memcmp(&rx[24], &pkt[40], 8) != 0) {            /* not our request */
        return false;
    }

    if (!s_server_known) {
        s_server.sin_addr = from.sin_addr;
        s_server_known = true;
        ESP_LOGI(TAG, "NTP server found: %s", inet_ntoa(from.sin_addr));
    }

    int64_t t2 = ntp_to_unix_us(&rx[32]);   /* receive timestamp  */
    int64_t t3 = ntp_to_unix_us(&rx[40]);   /* transmit timestamp */

    *offset_us = ((t2 - t1) + (t3 - t4)) / 2;
    *delay_us  = (t4 - t1) - (t3 - t2);
    return true;
}

static void ntp_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
    struct timeval tv = { .tv_sec = 0, .tv_usec = NTP_TIMEOUT_MS * 1000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    memset(&s_server, 0, sizeof(s_server));
    s_server.sin_family = AF_INET;
    s_server.sin_port = htons(NTP_SERVER_PORT);
    if (strlen(NTP_SERVER_IP) > 0) {
        s_server.sin_addr.s_addr = inet_addr(NTP_SERVER_IP);
        s_server_known = true;
    }

    int round = 0;
    while (1) {
        int64_t best_offset = 0, best_delay = INT64_MAX;
        int ok = 0;
        for (int i = 0; i < SAMPLES_PER_ROUND; i++) {
            int64_t off, del;
            if (ntp_exchange(sock, &off, &del)) {
                ok++;
                if (del < best_delay) {
                    best_delay = del;
                    best_offset = off;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }

        if (ok > 0) {
            int64_t correction = s_synced ? best_offset - s_offset_us : 0;
            s_offset_us = best_offset;          /* apply the new offset */
            s_synced = true;
            round++;
            /* SYNC,<round>,<local_ms>,<correction_us>,<delay_us>,<replies>
             * correction = how much the clock had drifted since last round */
            char line[80];
            snprintf(line, sizeof(line), "SYNC,%d,%" PRId64 ",%" PRId64 ",%" PRId64 ",%d",
                     round, esp_timer_get_time() / 1000, correction, best_delay, ok);
            ESP_LOGI(TAG, "%s", line);
            ntp_report_to_pc(line);
        } else {
            ESP_LOGW(TAG, "No reply from the NTP server (is pc_ntp_lab.py running?)");
        }
        vTaskDelay(pdMS_TO_TICKS(s_synced ? SYNC_INTERVAL_MS : 1000));
    }
}

void ntp_client_start(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_board_id, sizeof(s_board_id), "%02X%02X", mac[4], mac[5]);
    s_report_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    xTaskCreate(ntp_task, "ntp", 4096, NULL, 5, NULL);
}
