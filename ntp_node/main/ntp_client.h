#pragma once
#include <stdint.h>
#include <stdbool.h>

/* Start the NTP client task (one round every SYNC_INTERVAL_MS). */
void ntp_client_start(void);

/* true once the first round succeeded */
bool ntp_is_synced(void);

/* Synchronized time = PC (server) time, in microseconds since 1970-01-01:
 *     t_sync = t_local + theta        (theta = clock offset from NTP) */
int64_t ntp_get_synced_time_us(void);

/* Send a text line to the PC over Wi-Fi (UDP, port NTP_SERVER_PORT + 1),
 * prefixed with this board's id. Used for EDGE and SYNC reports, so the
 * board only needs power, no data cable. */
void ntp_report_to_pc(const char *line);
