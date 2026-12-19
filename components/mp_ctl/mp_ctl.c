/*
 * Management plane: authenticated remote configuration.
 *
 * Wire format (one line per request, UDP datagram or TCP line):
 *     id=1 ts=1730000000 cmd=set k=log.port v=514 mac=<hmac-sha256 hex>
 * HMAC key = ctl.psk, message = the raw line up to " mac=" (so v= may
 * contain spaces). ts = epoch milliseconds (u64), must increase
 * monotonically per boot (anti-replay).
 *
 * Reply (one line, JSON):
 *     {"id":1,"ok":true,"result":...}  /  {"id":1,"ok":false,"err":"..."}
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "lwip/ip4_addr.h"

#include "wolfssl/wolfcrypt/hmac.h"

#include "mp_cfg.h"
#include "mp_ctl.h"
#include "mp_linekit.h"
#include "mp_log.h"
#include "mp_perf.h"
#include "mp_persona_cfg.h"
#include "mp_registry.h"
#include "mp_stack419.h"
#include "mp_util.h"
#include "mp_vdev.h"
#include "mp_xport.h"

#include "lwip/def.h"

static const char *TAG = "mp_ctl";

#define CTL_LINE_MAX   384
/* out includes a trailing NUL. Keeping the complete JSON envelope below the
 * engine's UDP payload limit lets schema pagination roll back oversized items
 * before transmission instead of emitting a truncated datagram. TCP shares
 * the same bounded replies. */
#define CTL_REPLY_MAX  MP_S419_UDP_TX_DATA_MAX
#define CTL_UDP_QUEUE  4
#define CTL_UDP_MAX    640
/* 10 KiB: cred.* on_change runs sha512crypt (2 x 5000 rounds) synchronously
 * in this task; the wolfSSL call chain needs ~4 KiB on top of the exec
 * frame (6144 overflowed by ~224 B into the stack guard). */
#define CTL_TASK_STACK 10240

/* One authenticated event subscriber per device. Ordinary management TCP
 * connections remain independent. The mutex also serialises logger-task and
 * command-task writes, so a response and an event can never share a frame. */
static SemaphoreHandle_t s_stream_lock;
static mp_conn_t        *s_stream_conn;

static int ctl_stream_send(const char *frame, size_t len)
{
    if (!s_stream_lock) {
        return -1;
    }
    xSemaphoreTake(s_stream_lock, portMAX_DELAY);
    mp_conn_t *conn = s_stream_conn;
    int rc = conn ? mp_conn_send(conn, frame, len) : -1;
    xSemaphoreGive(s_stream_lock);
    return rc;
}

static bool ctl_stream_attach(mp_conn_t *conn)
{
    xSemaphoreTake(s_stream_lock, portMAX_DELAY);
    bool ok = !s_stream_conn || s_stream_conn == conn;
    if (ok) {
        s_stream_conn = conn;
    }
    xSemaphoreGive(s_stream_lock);
    return ok;
}

static void ctl_stream_detach(mp_conn_t *conn)
{
    if (!s_stream_lock) {
        return;
    }
    xSemaphoreTake(s_stream_lock, portMAX_DELAY);
    if (s_stream_conn == conn) {
        s_stream_conn = NULL;
    }
    xSemaphoreGive(s_stream_lock);
}

static int ctl_tcp_reply(mp_conn_t *conn, const char *reply)
{
    if (!s_stream_lock) {
        return -1;
    }
    xSemaphoreTake(s_stream_lock, portMAX_DELAY);
    int rc = mp_conn_send(conn, reply, strlen(reply));
    if (rc == 0) {
        rc = mp_conn_send(conn, "\n", 1);
    }
    xSemaphoreGive(s_stream_lock);
    return rc;
}

/* ------------------------------------------------------------ config keys */

static const mp_cfg_key_t s_cfg_keys[] = {
    { .key = "mgmt.ip", .type = MP_CFG_T_IP,
      .dflt = { .u.str = CONFIG_MICROPOT_MGMT_IP }, .needs_reboot = true,
      .group = "management", .description = "Dedicated management IPv4 alias",
      .dangerous = true },
    { .key = "ctl.port", .type = MP_CFG_T_U32,
      .dflt = { .u.u32 = CONFIG_MICROPOT_CTL_PORT },
      .u32_min = 1, .u32_max = 65535, .needs_reboot = true,
      .group = "management", .description = "Signed control channel port",
      .unit = "port", .dangerous = true },
    { .key = "ctl.psk", .type = MP_CFG_T_STR,
      .dflt = { .u.str = CONFIG_MICROPOT_CTL_PSK }, .secret = true,
      .group = "management", .description = "Control channel HMAC key",
      .dangerous = true },
    { .key = "ctl.admin", .type = MP_CFG_T_IP,
      .dflt = { .u.str = CONFIG_MICROPOT_CTL_ADMIN }, .group = "management",
      .description = "Admin source IPv4 ACL (0.0.0.0 = any)",
      .dangerous = true },
};

static bool ctl_acl(uint32_t src_ip)
{
    char buf[16];
    mp_cfg_str("ctl.admin", buf, sizeof(buf));
    ip4_addr_t admin;
    if (ip4addr_aton(buf, &admin) != 1 || admin.addr == 0) {
        return true; /* no ACL configured: PSK is the gate */
    }
    return src_ip == admin.addr;
}

/* ------------------------------------------------------------------- HMAC */

static uint64_t s_last_ts;

static bool mac_ok(const char *message, size_t msg_len, const char *mac_hex)
{
    char psk[MP_CFG_STR_MAX + 1];
    mp_cfg_str("ctl.psk", psk, sizeof(psk));

    Hmac h;
    uint8_t digest[WC_SHA256_DIGEST_SIZE];
    if (wc_HmacInit(&h, NULL, INVALID_DEVID) != 0 ||
        wc_HmacSetKey(&h, WC_SHA256, (const byte *)psk,
                      (word32)strlen(psk)) != 0 ||
        wc_HmacUpdate(&h, (const byte *)message, (word32)msg_len) != 0 ||
        wc_HmacFinal(&h, digest) != 0) {
        wc_HmacFree(&h);
        return false;
    }
    wc_HmacFree(&h);

    char expect[WC_SHA256_DIGEST_SIZE * 2 + 1];
    for (int i = 0; i < WC_SHA256_DIGEST_SIZE; i++) {
        snprintf(expect + 2 * i, 3, "%02x", digest[i]);
    }
    if (strlen(mac_hex) != WC_SHA256_DIGEST_SIZE * 2) {
        return false;
    }
    uint8_t diff = 0;
    for (size_t i = 0; i < WC_SHA256_DIGEST_SIZE * 2; i++) {
        diff |= (uint8_t)(expect[i] ^ mac_hex[i]);
    }
    return diff == 0;
}

/* ------------------------------------------------------------ reply writer */

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
    bool   ok;
} jw_t;

static void jw_raw(jw_t *w, const char *s)
{
    if (!w->ok) {
        return;
    }
    int n = snprintf(w->buf + w->len, w->cap - w->len, "%s", s);
    if (n < 0 || (size_t)n >= w->cap - w->len) {
        w->ok = false;
        return;
    }
    w->len += (size_t)n;
}

static void jw_escaped(jw_t *w, const char *s)
{
    for (; *s && w->ok; s++) {
        char esc[8];
        const char *p = esc;
        switch (*s) {
        case '"':  p = "\\\""; break;
        case '\\': p = "\\\\"; break;
        case '\n': p = "\\n"; break;
        case '\r': p = "\\r"; break;
        case '\t': p = "\\t"; break;
        default:
            if ((unsigned char)*s < 0x20) {
                snprintf(esc, sizeof(esc), "\\u%04x", *s);
            } else {
                esc[0] = *s;
                esc[1] = '\0';
            }
        }
        jw_raw(w, p);
    }
}

static void jw_str(jw_t *w, const char *s)
{
    jw_raw(w, "\"");
    jw_escaped(w, s);
    jw_raw(w, "\"");
}

static void jw_int_field(jw_t *w, const char *key, long long value)
{
    char tmp[96];
    snprintf(tmp, sizeof(tmp), ",\"%s\":%lld", key, value);
    jw_raw(w, tmp);
}

static void jw_str_field(jw_t *w, const char *key, const char *value)
{
    jw_raw(w, ",\"");
    jw_raw(w, key);
    jw_raw(w, "\":");
    jw_str(w, value);
}

/* ------------------------------------------------------------ cmd handlers */

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON:   return "power_on";
    case ESP_RST_EXT:       return "external";
    case ESP_RST_SW:        return "software";
    case ESP_RST_PANIC:     return "panic";
    case ESP_RST_INT_WDT:   return "interrupt_wdt";
    case ESP_RST_TASK_WDT:  return "task_wdt";
    case ESP_RST_WDT:       return "other_wdt";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT:  return "brownout";
    case ESP_RST_SDIO:      return "sdio";
    case ESP_RST_USB:       return "usb";
    case ESP_RST_JTAG:      return "jtag";
    case ESP_RST_EFUSE:     return "efuse";
    case ESP_RST_PWR_GLITCH: return "power_glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
    default:                return "unknown";
    }
}

static void cmd_status(jw_t *w)
{
    const esp_app_desc_t *app = esp_app_get_description();
    mp_perf_snapshot_t s;
    mp_perf_snapshot(&s);
    jw_raw(w, "{\"uptime_s\":");
    char tmp[24];
    snprintf(tmp, sizeof(tmp), "%lld", (long long)s.uptime_s);
    jw_raw(w, tmp);
    jw_raw(w, ",\"heap_free\":");
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)s.heap_free);
    jw_raw(w, tmp);
    jw_raw(w, ",\"heap_min\":");
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)s.heap_min);
    jw_raw(w, tmp);
    jw_raw(w, ",\"psram_free\":");
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)s.psram_free);
    jw_raw(w, tmp);
    jw_raw(w, ",\"sessions_active\":");
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)s.sessions);
    jw_raw(w, tmp);
    jw_raw(w, ",\"wolf_cur\":");
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)s.wolf_cur);
    jw_raw(w, tmp);
    jw_raw(w, ",\"wolf_peak\":");
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)s.wolf_peak);
    jw_raw(w, tmp);
    jw_raw(w, ",\"tcb\":{");
    jw_raw(w, "\"estab\":");
    snprintf(tmp, sizeof(tmp), "%hu", s.tcb_estab);
    jw_raw(w, tmp);
    jw_raw(w, ",\"syn_recv\":");
    snprintf(tmp, sizeof(tmp), "%hu", s.tcb_syn_recv);
    jw_raw(w, tmp);
    jw_raw(w, ",\"time_wait\":");
    snprintf(tmp, sizeof(tmp), "%hu", s.tcb_time_wait);
    jw_raw(w, tmp);
    jw_raw(w, ",\"total\":");
    snprintf(tmp, sizeof(tmp), "%hu", s.tcb_total);
    jw_raw(w, tmp);
    jw_raw(w, ",\"cap\":");
    snprintf(tmp, sizeof(tmp), "%hu", s.tcb_cap);
    jw_raw(w, tmp);
    jw_raw(w, "}");
    jw_raw(w, ",\"rssi\":");
    snprintf(tmp, sizeof(tmp), "%ld", (long)s.rssi);
    jw_raw(w, tmp);
    jw_raw(w, ",\"temp_c_x10\":");
    snprintf(tmp, sizeof(tmp), "%ld", (long)s.temp_c_x10);
    jw_raw(w, tmp);
    jw_raw(w, ",\"log_dropped\":");
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)s.log_dropped);
    jw_raw(w, tmp);
    jw_raw(w, ",\"log_queued\":");
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)s.log_queued);
    jw_raw(w, tmp);
    jw_int_field(w, "heap_largest", s.heap_largest);
    jw_int_field(w, "psram_min", s.psram_min);
    jw_int_field(w, "sessions_accepted", s.sessions_accepted);
    jw_int_field(w, "session_overloads", s.session_overloads);
    jw_int_field(w, "wolf_allocs", s.wolf_allocs);
    jw_int_field(w, "log_send_failed", s.log_send_failed);
    jw_int_field(w, "log_reconnects", s.log_reconnects);
    jw_int_field(w, "log_unified", mp_cfg_bool("log.unified", true));
    jw_int_field(w, "log_stream", s_stream_conn != NULL);
    jw_int_field(w, "task_count", s.task_count);
    jw_int_field(w, "cpu_pct_x10", s.cpu_pct_x10);
    jw_int_field(w, "cpu_mhz", s.cpu_mhz);
    jw_int_field(w, "syn_rx", s.syn_rx);
    jw_int_field(w, "syn_dropped", s.syn_dropped);
    jw_int_field(w, "retransmits", s.retransmits);
    jw_str_field(w, "reset_reason",
                 reset_reason_name((esp_reset_reason_t)s.reset_reason));
    jw_raw(w, ",\"boot\":");
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)mp_log_boot_count());
    jw_raw(w, tmp);
    jw_raw(w, ",\"version\":");
    jw_str(w, app->version);
    jw_raw(w, ",\"vdevs\":[");
    for (size_t i = 0; i < mp_vdev_count(); i++) {
        const mp_vdev_t *v = mp_vdev_at(i);
        if (i) {
            jw_raw(w, ",");
        }
        jw_raw(w, "{\"ip\":");
        if (v->vaddr == 0) {
            jw_str(w, "primary");
        } else {
            char ip[16];
            mp_ip4_str(v->vaddr, ip, sizeof(ip));
            jw_str(w, ip);
        }
        jw_raw(w, ",\"persona\":");
        jw_str(w, v->persona ? v->persona->id : "mgmt");
        jw_raw(w, "}");
    }
    jw_raw(w, "]}");
}

static void cmd_log_stats(jw_t *w)
{
    uint32_t dropped = 0;
    uint32_t queued = 0;
    mp_log_stats(&dropped, &queued);
    char tmp[160];
    snprintf(tmp, sizeof(tmp),
             "{\"dropped\":%lu,\"queued\":%lu}",
             (unsigned long)dropped, (unsigned long)queued);
    jw_raw(w, tmp);
}

static char task_state_char(eTaskState state)
{
    switch (state) {
    case eReady:     return 'R';
    case eRunning:   return 'X';
    case eBlocked:   return 'B';
    case eSuspended: return 'S';
    case eDeleted:   return 'D';
    default:         return '?';
    }
}

/* On-demand task details: cumulative run-time counter and minimum free stack.
 * Offset pagination bounds the reply just like schema/personas. */
static void cmd_tasks(jw_t *w, size_t offset)
{
    TaskStatus_t local[48];
    TaskStatus_t *tasks = local;
    UBaseType_t cap = sizeof(local) / sizeof(local[0]);
    bool heap_alloc = false;
    UBaseType_t total = uxTaskGetNumberOfTasks();
    if (total + 16 > cap) {
        UBaseType_t want = total + 16;
        tasks = heap_caps_malloc((size_t)want * sizeof(*tasks),
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!tasks) {
            tasks = heap_caps_malloc((size_t)want * sizeof(*tasks),
                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
        if (!tasks) {
            jw_raw(w, "{\"v\":1,\"error\":\"no memory\",\"items\":[],\"next\":0}");
            return;
        }
        cap = want;
        heap_alloc = true;
    }
    UBaseType_t count = uxTaskGetSystemState(tasks, cap, NULL);
    jw_raw(w, "{\"v\":1,\"items\":[");
    size_t next = 0;
    bool first = true;
    for (size_t i = offset; i < count; i++) {
        size_t saved_len = w->len;
        bool saved_ok = w->ok;
        if (!first) {
            jw_raw(w, ",");
        }
        jw_raw(w, "{\"name\":");
        jw_str(w, tasks[i].pcTaskName);
        char state[2] = { task_state_char(tasks[i].eCurrentState), '\0' };
        jw_str_field(w, "state", state);
        char tmp[96];
        snprintf(tmp, sizeof(tmp), ",\"priority\":%u,\"stack_hwm\":%u",
                 (unsigned)tasks[i].uxCurrentPriority,
                 (unsigned)tasks[i].usStackHighWaterMark);
        jw_raw(w, tmp);
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
        jw_int_field(w, "runtime_us", tasks[i].ulRunTimeCounter);
#endif
        jw_raw(w, "}");
        if (!w->ok || w->len + 32 >= w->cap) {
            w->len = saved_len;
            w->ok = saved_ok;
            w->buf[w->len] = '\0';
            next = i;
            break;
        }
        first = false;
    }
    if (heap_alloc) {
        heap_caps_free(tasks);
    }
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "],\"next\":%u}", (unsigned)next);
    jw_raw(w, tmp);
}

static void cmd_list(jw_t *w, const char *prefix)
{
    jw_raw(w, "{");
    bool first = true;
    for (size_t i = 0; i < mp_cfg_count(); i++) {
        const mp_cfg_key_t *k = mp_cfg_at(i);
        /* Legacy list remains small enough for UDP and existing Web clients.
         * Scoped keys are queried explicitly, e.g. list k=cam. */
        if (prefix && prefix[0]) {
            if (strncmp(k->key, prefix, strlen(prefix)) != 0) {
                continue;
            }
        } else if (k->scope != MP_CFG_SCOPE_GLOBAL) {
            continue;
        }
        if (!first) {
            jw_raw(w, ",");
        }
        first = false;
        jw_str(w, k->key);
        jw_raw(w, ":");
        if (k->secret) {
            jw_str(w, "***");
        } else {
            mp_cfg_value_t v;
            char s[MP_CFG_STR_MAX + 12];
            if (mp_cfg_get(k->key, &v)) {
                mp_cfg_value_str(k->type, &v, s, sizeof(s));
            } else {
                s[0] = '\0';
            }
            jw_str(w, s);
        }
    }
    jw_raw(w, "}");
}

static void schema_value(jw_t *w, const mp_cfg_key_t *def,
                         const mp_cfg_value_t *value)
{
    if (def->secret) {
        jw_str(w, "***");
        return;
    }
    char text[MP_CFG_STR_MAX + 12];
    mp_cfg_value_str(def->type, value, text, sizeof(text));
    jw_str(w, text);
}

static void schema_item(jw_t *w, const mp_cfg_key_t *def)
{
    char tmp[160];
    mp_cfg_value_t value;
    mp_cfg_get(def->key, &value);
    jw_raw(w, "{\"key\":"); jw_str(w, def->key);
    jw_raw(w, ",\"type\":"); jw_str(w, mp_cfg_type_str(def->type));
    jw_raw(w, ",\"scope\":"); jw_str(w, mp_cfg_scope_str(def->scope));
    jw_raw(w, ",\"scope_id\":"); jw_str(w, def->scope_id ? def->scope_id : "");
    jw_raw(w, ",\"group\":"); jw_str(w, def->group ? def->group : "general");
    jw_raw(w, ",\"description\":");
    jw_str(w, def->description ? def->description : "");
    if (def->unit) { jw_raw(w, ",\"unit\":"); jw_str(w, def->unit); }
    jw_raw(w, ",\"value\":");
    schema_value(w, def, &value);
    jw_raw(w, ",\"default\":");
    schema_value(w, def, &def->dflt);
    snprintf(tmp, sizeof(tmp), ",\"overridden\":%d,\"reboot\":%d,"
             "\"advanced\":%d,\"dangerous\":%d,\"secret\":%d",
             mp_cfg_is_overridden(def->key), def->needs_reboot,
             def->advanced, def->dangerous, def->secret);
    jw_raw(w, tmp);
    if (def->type == MP_CFG_T_U32) {
        snprintf(tmp, sizeof(tmp), ",\"min\":%lu,\"max\":%lu",
                 (unsigned long)def->u32_min, (unsigned long)def->u32_max);
        jw_raw(w, tmp);
    }
    if (def->options) {
        jw_raw(w, ",\"options\":[");
        for (size_t i = 0; def->options[i]; i++) {
            if (i) jw_raw(w, ",");
            jw_str(w, def->options[i]);
        }
        jw_raw(w, "]");
    }
    jw_raw(w, "}");
}

/* Prefix in k, zero-based registry offset in v. The response is bounded by
 * CTL_REPLY_MAX; next is the next registry index, or 0 when complete. */
static void cmd_schema(jw_t *w, const char *prefix, size_t offset)
{
    jw_raw(w, "{\"v\":1,\"items\":[");
    bool first = true;
    size_t next = 0;
    for (size_t i = offset; i < mp_cfg_count(); i++) {
        const mp_cfg_key_t *def = mp_cfg_at(i);
        if (prefix && prefix[0] &&
            strncmp(def->key, prefix, strlen(prefix)) != 0) {
            continue;
        }
        size_t saved_len = w->len;
        bool saved_ok = w->ok;
        if (!first) jw_raw(w, ",");
        schema_item(w, def);
        if (!w->ok || w->len + 32 >= w->cap) {
            w->len = saved_len;
            w->ok = saved_ok;
            w->buf[w->len] = '\0';
            next = i;
            break;
        }
        first = false;
    }
    char tmp[32];
    jw_raw(w, "],\"next\":");
    snprintf(tmp, sizeof(tmp), "%u", (unsigned)next);
    jw_raw(w, tmp);
    jw_raw(w, "}");
}

static void cmd_personas(jw_t *w, size_t offset)
{
    size_t n_kinds = 0;
    const char *const *kinds = mp_registry_service_kinds(&n_kinds);
    jw_raw(w, "{\"v\":1,\"items\":[");
    bool first = true;
    size_t next = 0;
    for (size_t i = offset; i < mp_persona_count(); i++) {
        const mp_persona_t *p = mp_persona_by_index(i);
        char host[MP_CFG_STR_MAX + 1], wire[MP_CFG_STR_MAX + 1], preset[16];
        char exposure[12];
        size_t saved_len = w->len;
        bool saved_ok = w->ok;
        if (!first) jw_raw(w, ",");
        jw_raw(w, "{\"id\":"); jw_str(w, p->id);
        jw_raw(w, ",\"ns\":"); jw_str(w, p->cfg_ns);
        jw_raw(w, ",\"brand\":"); jw_str(w, p->brand_id);
        jw_raw(w, ",\"custom\":"); jw_raw(w, p->dynamic ? "true" : "false");
        jw_raw(w, ",\"enabled\":"); jw_raw(w, p->enabled ? "true" : "false");
        jw_raw(w, ",\"preset\":");
        jw_str(w, mp_persona_preset(p, preset, sizeof(preset)));
        jw_raw(w, ",\"hostname\":");
        jw_str(w, mp_persona_hostname(p, host, sizeof(host)));
        const char *selected = mp_persona_wire(p, wire, sizeof(wire));
        jw_raw(w, ",\"wire\":"); jw_str(w, selected ? selected : "");
        mp_persona_net_scope(p, exposure, sizeof(exposure));
        jw_raw(w, ",\"exposure\":");
        jw_str(w, exposure[0] ? exposure : "global");
        jw_raw(w, ",\"services\":{");
        bool first_svc = true;
        for (size_t k = 0; k < n_kinds; k++) {
            mp_registry_binding_t b;
            if (!mp_registry_resolve_service(p, kinds[k], &b)) continue;
            if (!first_svc) jw_raw(w, ",");
            first_svc = false;
            jw_str(w, kinds[k]);
            jw_raw(w, ":");
            char tmp[96];
            snprintf(tmp, sizeof(tmp), "%s@%s:%u", b.ops->name,
                     b.brand->meta->id, b.port);
            jw_str(w, tmp);
        }
        jw_raw(w, "}}");
        if (!w->ok || w->len + 32 >= w->cap) {
            w->len = saved_len;
            w->ok = saved_ok;
            w->buf[w->len] = '\0';
            next = i;
            break;
        }
        first = false;
    }
    char tmp[32];
    jw_raw(w, "],\"next\":");
    snprintf(tmp, sizeof(tmp), "%u", (unsigned)next);
    jw_raw(w, tmp);
    jw_raw(w, "}");
}

static void cmd_instances(jw_t *w, size_t offset)
{
    jw_raw(w, "{\"v\":1,\"items\":[");
    bool first = true;
    size_t next = 0;
    size_t total = mp_persona_count() * MP_REGISTRY_PERSONA_SLOTS;
    for (size_t pos = offset; pos < total; pos++) {
        const mp_persona_t *p = mp_persona_by_index(
            pos / MP_REGISTRY_PERSONA_SLOTS);
        size_t slot = pos % MP_REGISTRY_PERSONA_SLOTS;
        mp_registry_binding_t b;
        if (!mp_registry_resolve_service_at(p, slot, &b)) continue;
        size_t saved_len = w->len;
        bool saved_ok = w->ok;
        if (!first) jw_raw(w, ",");
        jw_raw(w, "{\"persona\":"); jw_str(w, p->id);
        char tmp[96];
        snprintf(tmp, sizeof(tmp), ",\"slot\":%u,\"kind\":", (unsigned)slot);
        jw_raw(w, tmp); jw_str(w, b.kind);
        jw_raw(w, ",\"id\":");
        jw_str(w, b.release ? b.release->id : b.ops->name);
        jw_raw(w, ",\"engine\":"); jw_str(w, b.ops->name);
        jw_raw(w, ",\"version\":");
        jw_str(w, b.release ? b.release->version : "");
        snprintf(tmp, sizeof(tmp), ",\"port\":%u}", (unsigned)b.port);
        jw_raw(w, tmp);
        if (!w->ok || w->len + 32 >= w->cap) {
            w->len = saved_len;
            w->ok = saved_ok;
            w->buf[w->len] = '\0';
            next = pos;
            break;
        }
        first = false;
    }
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "],\"next\":%u}", (unsigned)next);
    jw_raw(w, tmp);
}

static void cmd_services(jw_t *w, size_t offset)
{
    jw_raw(w, "{\"v\":1,\"items\":[");
    bool first = true;
    size_t next = 0;
    for (size_t i = offset; i < mp_registry_release_count(); i++) {
        const mp_service_release_t *r = mp_registry_release_at(i);
        size_t saved_len = w->len;
        bool saved_ok = w->ok;
        if (!first) jw_raw(w, ",");
        jw_raw(w, "{\"id\":"); jw_str(w, r->id);
        jw_raw(w, ",\"kind\":"); jw_str(w, r->kind);
        jw_raw(w, ",\"engine\":"); jw_str(w, r->ops->name);
        jw_raw(w, ",\"version\":"); jw_str(w, r->version);
        char tmp[96];
        snprintf(tmp, sizeof(tmp), ",\"port\":%u,\"multi\":%d}",
                 (unsigned)r->default_port, r->multi_instance ? 1 : 0);
        jw_raw(w, tmp);
        if (!w->ok || w->len + 32 >= w->cap) {
            w->len = saved_len;
            w->ok = saved_ok;
            w->buf[w->len] = '\0';
            next = i;
            break;
        }
        first = false;
    }
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "],\"next\":%u}", (unsigned)next);
    jw_raw(w, tmp);
}

/* ------------------------------------------------------------- dispatcher */

/* @return 0 ok, 1 reboot requested, 2 event stream attached. */
static int ctl_exec(const char *line, char *out, size_t cap, const char *src,
                    mp_conn_t *stream_conn)
{
    long id = 0;
    const char *err = NULL;
    bool reboot = false;
    bool stream = false;
    char result[CTL_REPLY_MAX - 160];
    result[0] = '\0';

    /* split off " mac=" (last occurrence) */
    const char *mac_mark = NULL;
    for (const char *p = line; (p = strstr(p, " mac=")) != NULL;) {
        mac_mark = p;
        p += 5;
    }
    if (!mac_mark) {
        err = "missing mac";
        goto reply;
    }
    const char *mac_hex = mac_mark + 5;
    size_t msg_len = (size_t)(mac_mark - line);
    if (msg_len >= CTL_LINE_MAX) {
        err = "too long";
        goto reply;
    }

    /* tokens id= / ts= / cmd= / k= are space-separated words; v= runs to
     * end of message (may hold spaces) */
    char msg[CTL_LINE_MAX];
    memcpy(msg, line, msg_len);
    msg[msg_len] = '\0';

    char ts_s[16] = { 0 }, cmd[24] = { 0 }, k[24] = { 0 };
    char vbuf[192]; /* stack: TCP sessions run on per-conn tasks */
    const char *v = "";
    {
        char *save = NULL;
        for (char *tok = strtok_r(msg, " ", &save); tok;
             tok = strtok_r(NULL, " ", &save)) {
            if (strncmp(tok, "id=", 3) == 0) {
                id = strtol(tok + 3, NULL, 10);
            } else if (strncmp(tok, "ts=", 3) == 0) {
                snprintf(ts_s, sizeof(ts_s), "%s", tok + 3);
            } else if (strncmp(tok, "cmd=", 4) == 0) {
                snprintf(cmd, sizeof(cmd), "%s", tok + 4);
            } else if (strncmp(tok, "k=", 2) == 0) {
                snprintf(k, sizeof(k), "%s", tok + 2);
            }
        }
        /* v= (if present) is everything between " v=" and the mac mark */
        const char *vp = strstr(line, " v=");
        if (vp && vp < mac_mark) {
            size_t vl = (size_t)(mac_mark - (vp + 3));
            if (vl >= sizeof(vbuf)) {
                vl = sizeof(vbuf) - 1;
            }
            memcpy(vbuf, vp + 3, vl);
            vbuf[vl] = '\0';
            v = vbuf;
        }
    }

    if (!mac_ok(line, msg_len, mac_hex)) {
        err = "auth";
        mp_evt_t e;
        mp_evt_begin(&e, NULL, "system", "ctl.auth_fail");
        mp_evt_str(&e, "src", src);
        mp_evt_str(&e, "cmd", cmd[0] ? cmd : "?");
        mp_evt_send(&e);
        goto reply;
    }
    {
        uint64_t ts = strtoull(ts_s, NULL, 10);
        if (ts <= s_last_ts) {
            err = "stale ts";
            goto reply;
        }
        s_last_ts = ts;
    }

    /* key lookup helper result for get/set */
    const mp_cfg_key_t *def = NULL;
    if (k[0]) {
        for (size_t i = 0; i < mp_cfg_count(); i++) {
            if (strcmp(mp_cfg_at(i)->key, k) == 0) {
                def = mp_cfg_at(i);
            }
        }
    }

    /* ---- dispatch ---- */
    if (strcmp(cmd, "ping") == 0) {
        snprintf(result, sizeof(result), "\"pong\"");
    } else if (strcmp(cmd, "stream") == 0) {
        if (!stream_conn) {
            err = "stream requires TCP";
        } else if (!mp_cfg_bool("log.unified", true)) {
            err = "log.unified is disabled";
        } else if (!ctl_stream_attach(stream_conn)) {
            err = "event stream already active";
        } else {
            snprintf(result, sizeof(result), "\"ready\"");
            stream = true;
        }
    } else if (strcmp(cmd, "status") == 0) {
        jw_t rw = { .buf = result, .cap = sizeof(result), .ok = true };
        cmd_status(&rw);
        if (!rw.ok) {
            err = "reply too large";
            goto reply;
        }
    } else if (strcmp(cmd, "log.stats") == 0) {
        jw_t rw = { .buf = result, .cap = sizeof(result), .ok = true };
        cmd_log_stats(&rw);
    } else if (strcmp(cmd, "tasks") == 0) {
        size_t offset = 0;
        const char *offset_text = v[0] ? v : k;
        if (offset_text[0]) {
            char *end = NULL;
            unsigned long parsed = strtoul(offset_text, &end, 10);
            if (!end || *end || parsed >= 4096) {
                err = "invalid offset";
                goto reply;
            }
            offset = (size_t)parsed;
        }
        jw_t rw = { .buf = result, .cap = sizeof(result), .ok = true };
        cmd_tasks(&rw, offset);
        if (!rw.ok) {
            err = "reply too large";
            goto reply;
        }
    } else if (strcmp(cmd, "log.test") == 0) {
        mp_evt_t e;
        mp_evt_begin(&e, NULL, "system", "log.test");
        mp_evt_str(&e, "src", src);
        mp_evt_send(&e);
        snprintf(result, sizeof(result), "\"sent\"");
    } else if (strcmp(cmd, "list") == 0) {
        jw_t rw = { .buf = result, .cap = sizeof(result), .ok = true };
        cmd_list(&rw, k);
        if (!rw.ok) {
            err = "reply too large";
            goto reply;
        }
    } else if (strcmp(cmd, "schema") == 0) {
        size_t offset = 0;
        if (v[0]) {
            char *end = NULL;
            unsigned long parsed = strtoul(v, &end, 10);
            if (!end || *end || parsed >= mp_cfg_count()) {
                err = "invalid offset";
                goto reply;
            }
            offset = (size_t)parsed;
        }
        jw_t rw = { .buf = result, .cap = sizeof(result), .ok = true };
        cmd_schema(&rw, k, offset);
        if (!rw.ok) {
            err = "reply too large";
            goto reply;
        }
    } else if (strcmp(cmd, "personas") == 0) {
        size_t offset = 0;
        const char *offset_text = v[0] ? v : k;
        if (offset_text[0]) {
            char *end = NULL;
            unsigned long parsed = strtoul(offset_text, &end, 10);
            if (!end || *end || parsed >= mp_persona_count()) {
                err = "invalid offset";
                goto reply;
            }
            offset = (size_t)parsed;
        }
        jw_t rw = { .buf = result, .cap = sizeof(result), .ok = true };
        cmd_personas(&rw, offset);
        if (!rw.ok) {
            err = "reply too large";
            goto reply;
        }
    } else if (strcmp(cmd, "services") == 0 ||
               strcmp(cmd, "instances") == 0) {
        size_t offset = 0;
        size_t count = strcmp(cmd, "services") == 0
                           ? mp_registry_release_count()
                           : mp_persona_count() * MP_REGISTRY_PERSONA_SLOTS;
        const char *offset_text = v[0] ? v : k;
        if (offset_text[0]) {
            char *end = NULL;
            unsigned long parsed = strtoul(offset_text, &end, 10);
            if (!end || *end || parsed >= count) {
                err = "invalid offset";
                goto reply;
            }
            offset = (size_t)parsed;
        }
        jw_t rw = { .buf = result, .cap = sizeof(result), .ok = true };
        if (strcmp(cmd, "services") == 0) cmd_services(&rw, offset);
        else cmd_instances(&rw, offset);
        if (!rw.ok) {
            err = "reply too large";
            goto reply;
        }
    } else if (strcmp(cmd, "preset") == 0) {
        const mp_persona_t *p = mp_persona_find(k);
        if (!p || mp_persona_apply_preset(p, v, src) != ESP_OK) {
            err = "unknown persona or preset";
            goto reply;
        }
        snprintf(result, sizeof(result), "\"ok (applies after reboot)\"");
    } else if (strcmp(cmd, "get") == 0) {
        mp_cfg_value_t val;
        if (!def || !mp_cfg_get(k, &val)) {
            err = "unknown key";
            goto reply;
        }
        char s[MP_CFG_STR_MAX + 12];
        if (def->secret) {
            snprintf(s, sizeof(s), "***");
        } else {
            mp_cfg_value_str(def->type, &val, s, sizeof(s));
        }
        jw_t rw = { .buf = result, .cap = sizeof(result), .ok = true };
        jw_str(&rw, s);
    } else if (strcmp(cmd, "set") == 0) {
        if (!def) {
            err = "unknown key";
            goto reply;
        }
        mp_cfg_value_t val = { 0 };
        if (mp_cfg_parse(def, v, &val) != 0) {
            err = "invalid value";
            goto reply;
        }
        int r = mp_cfg_set(k, &val, src);
        if (r != 0) {
            err = (r == -2) ? "validation failed" : "storage error";
            goto reply;
        }
        snprintf(result, sizeof(result), "%s",
                 def->needs_reboot ? "\"ok (applies after reboot)\"" : "\"ok\"");
    } else if (strcmp(cmd, "unset") == 0) {
        if (!def || mp_cfg_unset(k, src) != 0) {
            err = "unknown key";
            goto reply;
        }
        snprintf(result, sizeof(result), "\"ok\"");
    } else if (strcmp(cmd, "reset") == 0) {
        if (mp_cfg_unset_all(src) != 0) {
            err = "storage error";
            goto reply;
        }
        snprintf(result, sizeof(result), "\"ok\"");
    } else if (strcmp(cmd, "reboot") == 0) {
        snprintf(result, sizeof(result), "\"rebooting\"");
        reboot = true;
    } else {
        err = "unknown cmd";
    }

reply:
    {
        jw_t w2 = { .buf = out, .cap = cap, .ok = true };
        char tmp[24];
        snprintf(tmp, sizeof(tmp), "{\"id\":%ld,", id);
        jw_raw(&w2, tmp);
        if (err) {
            jw_raw(&w2, "\"ok\":false,\"err\":");
            jw_str(&w2, err);
        } else {
            jw_raw(&w2, "\"ok\":true,\"result\":");
            jw_raw(&w2, result[0] ? result : "null");
        }
        jw_raw(&w2, "}");
    }
    return reboot ? 1 : stream ? 2 : 0;
}

/* -------------------------------------------------------------- transports */

static void ctl_tcp_conn(mp_conn_t *conn, const mp_session_t *sess, void *arg)
{
    (void)arg;
    char src[40];
    char ip[16];
    mp_ip4_str(sess->src_ip, ip, sizeof(ip));
    snprintf(src, sizeof(src), "tcp:%s", ip);

    char line[CTL_LINE_MAX];
    char out[CTL_REPLY_MAX];
    bool streaming = false;
    for (;;) {
        int n = mp_line_read(conn, line, sizeof(line), streaming ? 1000 : 300000,
                             false, MP_LINE_ECHO_OFF);
        if (n == -2 && streaming) {
            continue; /* events keep the connection useful without requests */
        }
        if (n <= 0) {
            break;
        }
        int action = ctl_exec(line, out, sizeof(out), src, conn);
        if (action == 2) {
            streaming = true;
        }
        if (ctl_tcp_reply(conn, out) != 0) {
            break;
        }
        if (action == 1) {
            vTaskDelay(pdMS_TO_TICKS(200));
            esp_restart();
        }
        if (action == 2) {
            /* Kick the logger so a newly attached stream also starts draining
             * any offline ring before the next honeypot/performance event. */
            mp_evt_t e;
            mp_evt_begin(&e, NULL, "system", "log.stream");
            mp_evt_str(&e, "src", src);
            mp_evt_bool(&e, "active", true);
            mp_evt_send(&e);
        }
    }
    ctl_stream_detach(conn);
}

typedef struct {
    uint32_t lip, rip;
    uint16_t lport, rport;
    size_t   len;
    uint8_t  data[CTL_UDP_MAX];
} udp_req_t;

static QueueHandle_t s_udp_queue;

static void ctl_udp_rx(uint32_t lip, uint32_t rip, uint16_t lport,
                       uint16_t rport, const uint8_t *data, size_t len)
{
    /* tcpip thread: copy + defer */
    udp_req_t req = {
        .lip = lip, .rip = rip, .lport = lport, .rport = rport,
        .len = len > CTL_UDP_MAX ? CTL_UDP_MAX : len,
    };
    memcpy(req.data, data, req.len);
    xQueueSend(s_udp_queue, &req, 0); /* drop on full: UDP is best effort */
}

static void ctl_task(void *arg)
{
    (void)arg;
    udp_req_t req;
    char out[CTL_REPLY_MAX];
    for (;;) {
        if (xQueueReceive(s_udp_queue, &req, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        /* requests are text lines; tolerate a trailing \n */
        char line[CTL_LINE_MAX];
        size_t n = req.len < sizeof(line) - 1 ? req.len : sizeof(line) - 1;
        memcpy(line, req.data, n);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            n--;
        }
        line[n] = '\0';

        char ip[16], src[40];
        mp_ip4_str(PP_HTONL(req.rip), ip, sizeof(ip));
        snprintf(src, sizeof(src), "udp:%s", ip);

        if (ctl_exec(line, out, sizeof(out), src, NULL) == 1) {
            mp_s419_udp_send(req.lip, req.rip, req.lport, req.rport,
                          out, strlen(out));
            mp_s419_udp_send(req.lip, req.rip, req.lport, req.rport, "\n", 1);
            vTaskDelay(pdMS_TO_TICKS(200));
            esp_restart();
        }
        mp_s419_udp_send(req.lip, req.rip, req.lport, req.rport, out, strlen(out));
        mp_s419_udp_send(req.lip, req.rip, req.lport, req.rport, "\n", 1);
    }
}

/* ---------------------------------------------------------------- lifecycle */

esp_err_t mp_ctl_init(void)
{
    return mp_cfg_register(s_cfg_keys, sizeof(s_cfg_keys) / sizeof(s_cfg_keys[0]))
               == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t mp_ctl_start(void)
{
    char ip[16];
    mp_cfg_str("mgmt.ip", ip, sizeof(ip));
    ip4_addr_t mgmt;
    if (!ip[0] || strcmp(ip, "0.0.0.0") == 0 || ip4addr_aton(ip, &mgmt) != 1) {
        ESP_LOGI(TAG, "management plane disabled (mgmt.ip unset)");
        return ESP_OK;
    }
    ESP_ERROR_CHECK(mp_vdev_add(mgmt.addr, NULL));

    /* the mgmt listeners ride the stack419 engine whatever the primary
     * persona is — bring it up explicitly (init is idempotent) */
    const mp_wprof_t *wp = mp_wprof_find("linux419");
    if (wp) {
        ESP_ERROR_CHECK(wp->init(wp->params));
    }

    char psk[MP_CFG_STR_MAX + 1];
    mp_cfg_str("ctl.psk", psk, sizeof(psk));
    if (strcmp(psk, "change-me") == 0) {
        ESP_LOGW(TAG, "ctl.psk is the default — set it before exposing mgmt");
        mp_evt_t e;
        mp_evt_begin(&e, NULL, "system", "config_warn");
        mp_evt_str(&e, "msg", "default management PSK in use");
        mp_evt_str(&e, "key", "ctl.psk");
        mp_evt_send(&e);
    }

    uint16_t port = (uint16_t)mp_cfg_u32("ctl.port", CONFIG_MICROPOT_CTL_PORT);

    s_stream_lock = xSemaphoreCreateMutex();
    if (!s_stream_lock) {
        return ESP_ERR_NO_MEM;
    }
    mp_log_set_sink(ctl_stream_send);

    mp_listener_cfg_t cfg = {
        .vaddr = mgmt.addr,
        .port = port,
        .name = "mp_ctl",
        .persona = "mgmt",
        .allow = ctl_acl,
        .handler = ctl_tcp_conn,
        .xport = &mp_xport_s419,
    };
    esp_err_t err = mp_xport_listen(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tcp listen failed: %s", esp_err_to_name(err));
        return err;
    }

    s_udp_queue = xQueueCreate(CTL_UDP_QUEUE, sizeof(udp_req_t));
    if (!s_udp_queue) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(ctl_task, "mp_ctl", CTL_TASK_STACK, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    err = mp_s419_udp_listen(mgmt.addr, port, ctl_acl, ctl_udp_rx);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "management+event stream on %s:%u (UDP/TCP ctl, HMAC-SHA256)",
             ip, port);
    return ESP_OK;
}
