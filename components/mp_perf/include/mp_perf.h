#pragma once

#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Performance monitoring
 *
 * Periodic system.perf event (interval from cfg key perf.int_ms in
 * milliseconds, 0 = off, shortest nonzero interval 500 ms)
 * + edge-triggered system.alert events (memory watermarks, TCB pressure,
 * temperature, log drops and a stalled tcpip heartbeat). Also prints the
 * serial stats line formerly produced by main's stats_task.
 *
 * CPU utilisation uses CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS with the
 * esp_timer timebase. It is a cached whole-system interval measurement;
 * per-task runtime and stack watermarks are available through mp_ctl tasks.
 * ---------------------------------------------------------------------- */

esp_err_t mp_perf_init(void);

/** Live performance counters shared by the event collector and management.
 *  Sampling may be called repeatedly from any task. rssi is 0 when
 *  unavailable, temp_c_x10 is -1270 when the temperature sensor is
 *  unavailable, and rx_age_ms is -1 before the first inbound packet.
 *  cpu_pct_x10 is zero until two periodic CPU samples are available and
 *  when compile-time run-time stats are disabled. lwIP counters are zero
 *  when their compile-time statistics are disabled. */
typedef struct {
    int64_t  uptime_s;
    int64_t  rx_age_ms;
    uint64_t s419_rx_bytes;
    uint64_t s419_tx_bytes;
    uint32_t heap_free;
    uint32_t heap_min;
    uint32_t heap_largest;
    uint32_t psram_free;
    uint32_t psram_min;
    uint32_t sessions;
    uint32_t sessions_accepted;
    uint32_t session_overloads;
    uint32_t wolf_cur;
    uint32_t wolf_peak;
    uint32_t wolf_allocs;
    uint32_t log_dropped;
    uint32_t log_queued;
    uint32_t log_send_failed;
    uint32_t log_reconnects;
    uint32_t tick_count;
    uint32_t lwip_tcp_pcb;
    uint32_t lwip_tcp_pcb_max;
    uint32_t lwip_pbuf;
    uint32_t lwip_pbuf_max;
    uint32_t task_count;
    uint32_t syn_rx;
    uint32_t syn_dropped;
    uint32_t s419_accepts;
    uint32_t retransmits;
    uint32_t rst_sent;
    uint32_t s419_tx_errors;
    int32_t  rssi;
    int32_t  temp_c_x10;
    int32_t  reset_reason;
    uint16_t tcb_total;
    uint16_t tcb_cap;
    uint16_t tcb_estab;
    uint16_t tcb_syn_recv;
    uint16_t tcb_time_wait;
    uint16_t cpu_pct_x10;
    uint16_t cpu_mhz;
} mp_perf_snapshot_t;

void mp_perf_snapshot(mp_perf_snapshot_t *snapshot);

#ifdef __cplusplus
}
#endif
