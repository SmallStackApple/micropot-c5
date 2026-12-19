/*
 * Performance monitoring: periodic system.perf event + alert edges.
 *
 * The collector sees the same health picture the serial stats line shows;
 * under attack (hydra, floods) the events keep flowing even when nobody
 * watches the UART.
 */
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/temperature_sensor.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/esp_clk.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lwip/stats.h"
#include "nvs.h"

#include "mp_cfg.h"
#include "mp_log.h"
#include "mp_net.h"
#include "mp_perf.h"
#include "mp_stack419.h"
#include "mp_wolfmem.h"
#include "mp_xport.h"

static const char *TAG = "mp_perf";

#define PERF_TASK_STACK      5120
#define PERF_TASK_STATS_MAX  48

static TaskHandle_t s_perf_task;

/* Zero disables periodic reporting; the shortest nonzero interval is 0.5 s. */
static bool valid_perf_interval(const mp_cfg_value_t *v)
{
    return v && (v->u.u32 == 0 || v->u.u32 >= 500);
}

static uint32_t perf_interval_ms(void)
{
    return mp_cfg_u32("perf.int_ms", 60000);
}

static void perf_cfg_changed(const char *key)
{
    if (key && strcmp(key, "perf.int_ms") == 0 && s_perf_task) {
        xTaskNotifyGive(s_perf_task);
    }
}

static const mp_cfg_key_t s_cfg_keys[] = {
    { .key = "perf.int_ms", .type = MP_CFG_T_U32, .dflt = { .u.u32 = 60000 },
      .u32_min = 0, .u32_max = 3600000, .validate = valid_perf_interval,
      .group = "performance", .on_change = perf_cfg_changed,
      .description = "Performance sampling interval (0 or >=500, milliseconds)",
      .unit = "ms" },
    { .key = "perf.heap_kb", .type = MP_CFG_T_U32, .dflt = { .u.u32 = 32 },
      .u32_min = 8, .u32_max = 512, .group = "performance",
      .description = "Low internal heap warning threshold", .unit = "KiB" },
    { .key = "perf.psram_kb", .type = MP_CFG_T_U32, .dflt = { .u.u32 = 512 },
      .u32_min = 64, .u32_max = 8192, .group = "performance",
      .description = "Low PSRAM warning threshold", .unit = "KiB" },
    { .key = "perf.temp_warn_c", .type = MP_CFG_T_U32,
      .dflt = { .u.u32 = 85 }, .u32_min = 0, .u32_max = 125,
      .group = "performance", .unit = "degC",
      .description = "Die temperature warning (0 = disabled)" },
};

static temperature_sensor_handle_t s_tsens;
static bool s_heap_alerted;
static bool s_psram_alerted;
static bool s_temp_alerted;
static bool s_tcb_alerted;
static bool s_tick_zero_seen;
static bool s_tick_alerted;
static uint32_t s_last_dropped;
static uint16_t s_cpu_pct_x10;

static void emit_alert(const char *kind, long long value)
{
    mp_evt_t e;
    mp_evt_begin(&e, NULL, "system", "alert");
    mp_evt_str(&e, "kind", kind);
    mp_evt_int(&e, "value", value);
    mp_evt_send(&e);
    ESP_LOGW(TAG, "alert: %s = %lld", kind, value);
}

/* Whole-system busy% over the last perf interval. The sdkconfig selects the
 * esp_timer run-time-stat timebase, so idle deltas and wall time share units.
 * Summing IDLE counters also keeps this valid if a multi-core target is used. */
static void cpu_sample(void)
{
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    static TaskStatus_t tasks[PERF_TASK_STATS_MAX];
    static uint32_t prev_idle;
    static int64_t prev_us;
    static bool primed;

    UBaseType_t n = uxTaskGetSystemState(tasks, PERF_TASK_STATS_MAX, NULL);
    uint32_t idle = 0;
    for (UBaseType_t i = 0; i < n; i++) {
        if (strncmp(tasks[i].pcTaskName, "IDLE", 4) == 0) {
            idle += tasks[i].ulRunTimeCounter;
        }
    }
    int64_t now = esp_timer_get_time();
    if (primed && now > prev_us) {
        uint32_t idle_delta = idle - prev_idle; /* wrap-safe */
        uint64_t capacity = (uint64_t)(now - prev_us) *
                            CONFIG_FREERTOS_NUMBER_OF_CORES;
        uint64_t busy = idle_delta < capacity ? capacity - idle_delta : 0;
        uint64_t pct = capacity ? busy * 1000 / capacity : 0;
        s_cpu_pct_x10 = (uint16_t)(pct > 1000 ? 1000 : pct);
    }
    prev_idle = idle;
    prev_us = now;
    primed = true;
#endif
}

void mp_perf_snapshot(mp_perf_snapshot_t *snapshot)
{
    if (!snapshot) {
        return;
    }
    memset(snapshot, 0, sizeof(*snapshot));

    snapshot->uptime_s = esp_timer_get_time() / 1000000;
    snapshot->heap_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    snapshot->heap_min = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    snapshot->heap_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    snapshot->psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    snapshot->psram_min = heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM);
    mp_xport_stats(&snapshot->sessions, &snapshot->sessions_accepted,
                   &snapshot->session_overloads);
    mp_log_stats(&snapshot->log_dropped, &snapshot->log_queued);
    mp_log_net_stats(&snapshot->log_send_failed, &snapshot->log_reconnects);
    mp_wolfmem_stats(&snapshot->wolf_cur, &snapshot->wolf_peak,
                     &snapshot->wolf_allocs);
    snapshot->task_count = uxTaskGetNumberOfTasks();
    snapshot->reset_reason = esp_reset_reason();
    snapshot->cpu_pct_x10 = s_cpu_pct_x10;
    snapshot->cpu_mhz = (uint16_t)(esp_clk_cpu_freq() / 1000000);

    /* 0 = not applicable (disabled or wired-only) */
#if CONFIG_MICROPOT_WIFI_ENABLE
    wifi_ap_record_t ap = { 0 };
    if (mp_net_if_enabled(MP_NET_IF_WIFI) && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        snapshot->rssi = ap.rssi;
    }
#endif
    snapshot->temp_c_x10 = -1270;
    if (s_tsens) {
        float temp_c;
        if (temperature_sensor_get_celsius(s_tsens, &temp_c) == ESP_OK) {
            snapshot->temp_c_x10 = (int32_t)(temp_c * 10);
        }
    }

    snapshot->rx_age_ms = mp_s419_rx_age_ms();
    snapshot->tick_count = mp_s419_tick_count();
    snapshot->tcb_total = mp_s419_tcb_count();
    snapshot->tcb_cap = mp_s419_tcb_cap();
    mp_s419_state_counts(&snapshot->tcb_estab, &snapshot->tcb_syn_recv,
                         &snapshot->tcb_time_wait, NULL);
    mp_s419_stats_t st;
    mp_s419_stats(&st);
    snapshot->s419_rx_bytes = st.rx_bytes;
    snapshot->s419_tx_bytes = st.tx_bytes;
    snapshot->syn_rx = st.syn_rx;
    snapshot->syn_dropped = st.syn_dropped;
    snapshot->s419_accepts = st.accepts;
    snapshot->retransmits = st.retransmits;
    snapshot->rst_sent = st.rst_sent;
    snapshot->s419_tx_errors = st.tx_errors;
#if LWIP_STATS && MEMP_STATS
    snapshot->lwip_tcp_pcb = lwip_stats.memp[MEMP_TCP_PCB].used;
    snapshot->lwip_tcp_pcb_max = lwip_stats.memp[MEMP_TCP_PCB].max;
    snapshot->lwip_pbuf = lwip_stats.memp[MEMP_PBUF_POOL].used;
    snapshot->lwip_pbuf_max = lwip_stats.memp[MEMP_PBUF_POOL].max;
#endif
}

static void perf_round(void)
{
    cpu_sample();
    mp_perf_snapshot_t s;
    mp_perf_snapshot(&s);

    static uint32_t s_prev_tick;
    uint32_t tick_delta = s.tick_count - s_prev_tick;
    s_prev_tick = s.tick_count;

    /* serial line (formerly main's stats_task) */
    ESP_LOGI(TAG, "stats: heap %lu (min %lu blk %lu) psram %lu (min %lu) "
             "wolf %lu/%lu sessions %lu (acc %lu) tcbs %u/%u(e%hu/s%hu/tw%hu) "
             "rssi %d rx_age %llds tick +%lu logdrop %lu cpu %u.%u%%",
             (unsigned long)s.heap_free, (unsigned long)s.heap_min,
             (unsigned long)s.heap_largest, (unsigned long)s.psram_free,
             (unsigned long)s.psram_min, (unsigned long)s.wolf_cur,
             (unsigned long)s.wolf_peak, (unsigned long)s.sessions,
             (unsigned long)s.sessions_accepted,
             (unsigned)s.tcb_total, (unsigned)s.tcb_cap,
             s.tcb_estab, s.tcb_syn_recv, s.tcb_time_wait,
             (int)s.rssi, (long long)(s.rx_age_ms < 0 ? -1 : s.rx_age_ms / 1000),
             (unsigned long)tick_delta, (unsigned long)s.log_dropped,
             (unsigned)(s.cpu_pct_x10 / 10), (unsigned)(s.cpu_pct_x10 % 10));

    /* collector event */
    mp_evt_t e;
    mp_evt_begin(&e, NULL, "system", "perf");
    mp_evt_int(&e, "uptime_s", s.uptime_s);
    mp_evt_int(&e, "heap_free", s.heap_free);
    mp_evt_int(&e, "heap_min", s.heap_min);
    mp_evt_int(&e, "heap_largest", s.heap_largest);
    mp_evt_int(&e, "psram_free", s.psram_free);
    mp_evt_int(&e, "psram_min", s.psram_min);
    mp_evt_int(&e, "sessions", s.sessions);
    mp_evt_int(&e, "sessions_accepted", s.sessions_accepted);
    mp_evt_int(&e, "session_overloads", s.session_overloads);
    mp_evt_int(&e, "tcbs", s.tcb_total);
    mp_evt_int(&e, "tcb_cap", s.tcb_cap);
    mp_evt_int(&e, "tcb_estab", s.tcb_estab);
    mp_evt_int(&e, "tcb_syn_recv", s.tcb_syn_recv);
    mp_evt_int(&e, "tcb_time_wait", s.tcb_time_wait);
    mp_evt_int(&e, "rssi", s.rssi);
    mp_evt_int(&e, "temp_c_x10", s.temp_c_x10);
    mp_evt_int(&e, "log_dropped", s.log_dropped);
    mp_evt_int(&e, "log_queued", s.log_queued);
    mp_evt_int(&e, "log_send_failed", s.log_send_failed);
    mp_evt_int(&e, "log_reconnects", s.log_reconnects);
    mp_evt_int(&e, "wolf_cur", s.wolf_cur);
    mp_evt_int(&e, "wolf_peak", s.wolf_peak);
    mp_evt_int(&e, "wolf_allocs", s.wolf_allocs);
    mp_evt_int(&e, "rx_age_ms", s.rx_age_ms);
    mp_evt_int(&e, "tick_delta", tick_delta);
    mp_evt_int(&e, "task_count", s.task_count);
    mp_evt_int(&e, "reset_reason", s.reset_reason);
    mp_evt_int(&e, "cpu_mhz", s.cpu_mhz);
    mp_evt_int(&e, "cpu_pct_x10", s.cpu_pct_x10);
    mp_evt_int(&e, "syn_rx", s.syn_rx);
    mp_evt_int(&e, "syn_dropped", s.syn_dropped);
    mp_evt_int(&e, "s419_accepts", s.s419_accepts);
    mp_evt_int(&e, "retransmits", s.retransmits);
    mp_evt_int(&e, "rst_sent", s.rst_sent);
    mp_evt_int(&e, "s419_rx_bytes", s.s419_rx_bytes);
    mp_evt_int(&e, "s419_tx_bytes", s.s419_tx_bytes);
    mp_evt_int(&e, "s419_tx_errors", s.s419_tx_errors);
#if LWIP_STATS && MEMP_STATS
    /* lwIP only carries the log socket / DHCP / gw probe; big numbers
     * here would mean something is leaking PCBs or pbufs. */
    mp_evt_int(&e, "lwip_tcp_pcb", s.lwip_tcp_pcb);
    mp_evt_int(&e, "lwip_tcp_pcb_max", s.lwip_tcp_pcb_max);
    mp_evt_int(&e, "lwip_pbuf", s.lwip_pbuf);
    mp_evt_int(&e, "lwip_pbuf_max", s.lwip_pbuf_max);
#endif
    mp_evt_send(&e);

    /* alert edges */
    uint32_t warn_kb = mp_cfg_u32("perf.heap_kb", 32);
    if (!s_heap_alerted && s.heap_min < warn_kb * 1024) {
        s_heap_alerted = true;
        emit_alert("heap_min", s.heap_min);
    }
#if CONFIG_SPIRAM
    warn_kb = mp_cfg_u32("perf.psram_kb", 512);
    if (!s_psram_alerted && s.psram_min < warn_kb * 1024) {
        s_psram_alerted = true;
        emit_alert("psram_min", s.psram_min);
    } else if (s_psram_alerted && s.psram_min >= warn_kb * 1024) {
        s_psram_alerted = false;
    }
#endif
    uint32_t temp_warn = mp_cfg_u32("perf.temp_warn_c", 85);
    if (temp_warn && s.temp_c_x10 != -1270) {
        if (!s_temp_alerted && s.temp_c_x10 >= (int32_t)temp_warn * 10) {
            s_temp_alerted = true;
            emit_alert("temp_high", s.temp_c_x10);
        } else if (s_temp_alerted && s.temp_c_x10 < (int32_t)temp_warn * 10) {
            s_temp_alerted = false;
        }
    }
    if (s.tcb_cap) {
        uint16_t tcb_warn = s.tcb_cap - s.tcb_cap / 16;
        if (!s_tcb_alerted && s.tcb_total >= tcb_warn) {
            s_tcb_alerted = true;
            emit_alert("tcb_near_cap", s.tcb_total);
        } else if (s_tcb_alerted && s.tcb_total < tcb_warn) {
            s_tcb_alerted = false;
        }
    }
    if (tick_delta == 0) {
        if (s_tick_zero_seen && !s_tick_alerted) {
            s_tick_alerted = true;
            emit_alert("tcpip_tick_stalled", s.tick_count);
        }
        s_tick_zero_seen = true;
    } else {
        s_tick_zero_seen = false;
        s_tick_alerted = false;
    }
    if (s.log_dropped != s_last_dropped) {
        emit_alert("log_dropped", s.log_dropped);
        s_last_dropped = s.log_dropped;
    }
}

static void perf_task(void *arg)
{
    (void)arg;
    s_perf_task = xTaskGetCurrentTaskHandle();
    for (;;) {
        uint32_t interval_ms = perf_interval_ms();
        if (interval_ms == 0) {
            /* Re-check the knob soon while disabled; a set also wakes us. */
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
            continue;
        }
        /* A config change wakes the wait so the new interval applies at once. */
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(interval_ms)) == 0) {
            perf_round();
        }
    }
}

/* Older firmware stored the interval as whole seconds in perf.int_s.
 * Convert that override once to perf.int_ms unless the new key is already
 * present, then drop the legacy key. */
static void migrate_legacy_interval(void)
{
    nvs_handle_t h;
    if (nvs_open("mpc", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    uint32_t legacy = 0, current = 0;
    bool has_legacy = nvs_get_u32(h, "perf.int_s", &legacy) == ESP_OK;
    bool has_new = nvs_get_u32(h, "perf.int_ms", &current) == ESP_OK;
    if (has_legacy && !has_new && legacy <= 3600) {
        if (nvs_set_u32(h, "perf.int_ms", legacy * 1000) == ESP_OK) {
            nvs_erase_key(h, "perf.int_s");
            nvs_commit(h);
        }
    }
    nvs_close(h);
}

esp_err_t mp_perf_init(void)
{
    migrate_legacy_interval();
    mp_cfg_register(s_cfg_keys, sizeof(s_cfg_keys) / sizeof(s_cfg_keys[0]));

    /* die temperature: nice-to-have, never fatal */
    temperature_sensor_config_t ts_cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&ts_cfg, &s_tsens) == ESP_OK) {
        if (temperature_sensor_enable(s_tsens) != ESP_OK) {
            s_tsens = NULL;
        }
    }

    cpu_sample(); /* baseline, so the first periodic sample reports real CPU% */
    if (xTaskCreate(perf_task, "mp_perf", PERF_TASK_STACK, NULL, 3, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    /* s_perf_task is published by perf_task itself before its first wait. */
    return ESP_OK;
}
