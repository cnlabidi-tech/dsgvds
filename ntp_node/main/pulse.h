#pragma once
#include <stdint.h>

/* Returns the time base in microseconds (here: the NTP-synchronized time). */
typedef int64_t (*pulse_time_fn_t)(void);

/* Toggle GPIO_PULSE_PIN at every whole second of the time base and print
 *     EDGE,<edge index>,<time base in us>
 * right after each toggle. The edge index is the second number, so two
 * synchronized boards print the same index for the same edge. */
void pulse_start(pulse_time_fn_t time_fn);
