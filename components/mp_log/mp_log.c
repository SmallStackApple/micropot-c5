/*
 * Logger runtime: bounded queue, UDP/TCP transport with bounded connect
 * times, NVS boot counter, and the phase-1 thin wrappers. The generic
 * event builder lives in mp_evt.c.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "esp_spiffs.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mp_cfg.h"
#include "mp_log.h"
#include "mp_console_io.h"
#include "mp_util.h"

static const char *TAG = "mp_log";

#define MP_LOG_QUEUE_LEN     24
#define MP_LOG_LINE_MAX      1792
#define MP_LOG_PERSONA_MAX   32
#define MP_LOG_TASK_STACK    8192
#define MP_LOG_TASK_PRIO     5
#define MP_LOG_CONNECT_TIMEOUT_MS 3000
#define MP_LOG_SEND_TIMEOUT_MS    3000

static QueueHandle_t s_queue;
static int           s_sock = -1;
static bool          s_use_tcp;
static bool          s_tcp_connected;
static struct sockaddr_in s_dest;
static mp_log_sink_t   s_sink;
static uint32_t      s_seq;
static uint32_t      s_boot;
static char          s_persona[MP_LOG_PERSONA_MAX] = "unknown";

static portMUX_TYPE  s_drop_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t      s_dropped;
/* Logger-task transport history; readers get diagnostic, lock-free snapshots. */
static uint32_t      s_send_failed;
static uint32_t      s_reconnects;

/* Config keys owned by this component; defaults come from Kconfig. */
#if CONFIG_MICROPOT_LOG_PROTO_TCP
#define MP_CFG_DEFAULT_TCP true
#else
#define MP_CFG_DEFAULT_TCP false
#endif
#if CONFIG_MICROPOT_LOG_CONSOLE
#define MP_CFG_DEFAULT_CONSOLE true
#else
#define MP_CFG_DEFAULT_CONSOLE false
#endif

static const mp_cfg_key_t s_cfg_keys[] = {
    { .key = "log.host", .type = MP_CFG_T_IP,
      .dflt = { .u.str = CONFIG_MICROPOT_LOG_HOST }, .needs_reboot = true,
      .group = "logging", .description = "Collector IPv4 address" },
    { .key = "log.port", .type = MP_CFG_T_U32,
      .dflt = { .u.u32 = CONFIG_MICROPOT_LOG_PORT },
      .u32_min = 1, .u32_max = 65535, .needs_reboot = true,
      .group = "logging", .description = "Collector port", .unit = "port" },
    { .key = "log.tcp", .type = MP_CFG_T_BOOL,
      .dflt = { .u.b = MP_CFG_DEFAULT_TCP }, .needs_reboot = true,
      .group = "logging", .description = "Use reliable TCP collection (legacy mode)" },
    { .key = "log.unified", .type = MP_CFG_T_BOOL,
      .dflt = { .u.b = true }, .group = "logging",
      .description = "Send events on the authenticated management stream" },
    { .key = "log.console", .type = MP_CFG_T_BOOL,
      .dflt = { .u.b = MP_CFG_DEFAULT_CONSOLE }, .group = "logging",
      .description = "Echo events to serial (blocks under load)", .dangerous = true },
    /* event queue depth; past it producers drop (counted in logdrop).
     * ~1.4 KiB PSRAM per slot (full performance snapshots fit one event). */
    { .key = "log.queue", .type = MP_CFG_T_U32,
      .dflt = { .u.u32 = MP_LOG_QUEUE_LEN }, .u32_min = 8, .u32_max = 128,
      .needs_reboot = true, .group = "logging",
      .description = "Bounded event queue length", .advanced = true },
    /* SPIFFS spillover ring: offline events persist across reboots and
     * replay when the collector returns. false = volatile-only. */
    { .key = "log.ring", .type = MP_CFG_T_BOOL,
      .dflt = { .u.b = true }, .needs_reboot = true, .group = "logging",
      .description = "Enable SPIFFS outage spillover", .advanced = true },
};

/* -------------------------------------------------------------- transport */

static void transport_close(void)
{
    if (s_sock >= 0) {
        close(s_sock);
        s_sock = -1;
    }
    s_tcp_connected = false;
}

/* connect() with a bounded wait so an unreachable collector cannot stall
 * the logger task (lwIP's default connect timeout is tens of seconds). */
static bool tcp_connect(int sock, const struct sockaddr_in *dest)
{
    int flags = fcntl(sock, F_GETFL, 0);
    if (flags < 0) {
        flags = 0;
    }
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);

    int r = connect(sock, (const struct sockaddr *)dest, sizeof(*dest));
    if (r < 0 && errno == EINPROGRESS) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(sock, &wfds);
        struct timeval tv = {
            .tv_sec = MP_LOG_CONNECT_TIMEOUT_MS / 1000,
            .tv_usec = (MP_LOG_CONNECT_TIMEOUT_MS % 1000) * 1000,
        };
        r = select(sock + 1, NULL, &wfds, NULL, &tv);
        if (r > 0) {
            int so_err = 0;
            socklen_t len = sizeof(so_err);
            getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_err, &len);
            r = (so_err == 0) ? 0 : -1;
            errno = so_err;
        } else {
            r = -1;
        }
    }
    fcntl(sock, F_SETFL, flags);

    if (r == 0) {
        struct timeval stv = {
            .tv_sec = MP_LOG_SEND_TIMEOUT_MS / 1000,
            .tv_usec = (MP_LOG_SEND_TIMEOUT_MS % 1000) * 1000,
        };
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
        return true;
    }
    return false;
}

static esp_err_t transport_open(void)
{
    transport_close();
    s_sock = socket(AF_INET, s_use_tcp ? SOCK_STREAM : SOCK_DGRAM, 0);
    if (s_sock < 0) {
        ESP_LOGE(TAG, "socket() failed errno=%d", errno);
        return ESP_FAIL;
    }
    if (s_use_tcp) {
        if (tcp_connect(s_sock, &s_dest)) {
            s_tcp_connected = true;
        } else {
            ESP_LOGW(TAG, "TCP connect failed errno=%d (will retry)", errno);
        }
    } else if (connect(s_sock, (const struct sockaddr *)&s_dest,
                       sizeof(s_dest)) < 0) {
        /* UDP connect() pins the default peer (and on a full-posix stack
         * would enable async error delivery; lwIP has none, so a dead
         * UDP collector stays invisible — see the ring comment). */
        ESP_LOGW(TAG, "UDP connect failed errno=%d", errno);
    }
    return ESP_OK;
}

static bool transport_send_failed(void)
{
    s_send_failed++;
    return false;
}

static bool transport_send(const char *buf, size_t len)
{
    if (mp_cfg_bool("log.unified", true)) {
        /* No subscriber is an ordinary offline state: preserve the frame in
         * the ring exactly as a legacy TCP connect/send failure would. */
        if (!s_sink || s_sink(buf, len) != 0) {
            return transport_send_failed();
        }
        return true;
    }
    if (s_sock < 0) {
        transport_open();
        if (s_sock < 0) {
            return transport_send_failed();
        }
    }
    if (!s_use_tcp) {
        if (send(s_sock, buf, len, 0) < 0) {
            ESP_LOGD(TAG, "UDP send failed errno=%d", errno);
            return transport_send_failed();
        }
        return true;
    }
    if (!s_tcp_connected) {
        /* A socket whose nonblocking connect failed is in an unspecified
         * state (POSIX); lwIP refuses any further connect() on it. Rebuild
         * the socket for every reconnect attempt or the retry loop never
         * recovers once the collector comes back. */
        s_reconnects++;
        transport_close();
        s_sock = socket(AF_INET, SOCK_STREAM, 0);
        if (s_sock < 0) {
            return transport_send_failed();
        }
        if (!tcp_connect(s_sock, &s_dest)) {
            return transport_send_failed();
        }
        s_tcp_connected = true;
    }
    if (send(s_sock, buf, len, 0) < 0) {
        ESP_LOGW(TAG, "TCP send failed errno=%d, reconnecting", errno);
        transport_close();
        return transport_send_failed();
    }
    return true;
}

/* -------------------------------------------------------- SPIFFS ring spill
 *
 * When the transport is down (TCP disconnected, WiFi gone, local socket
 * errors) events append to a two-slot ring in the "storage" partition;
 * when sends succeed again the logger drains oldest-first, tagging each
 * replayed line with "replay":true. UDP caveat: lwIP delivers no async
 * errors to sockets, so a silently-dead UDP collector is undetectable
 * at send time (the connect() only pins the peer) — guaranteed offline
 * capture needs log.tcp=true, where send failure trips the ring.
 * Slot A is the current write file; on overflow it becomes B and a fresh A
 * starts (B is dropped). The logger task is the only writer and reader.
 */
#define MP_LOG_RING_A          "/spiffs/logring.a"
#define MP_LOG_RING_B          "/spiffs/logring.b"
#define MP_LOG_RING_SLOT_BYTES (128 * 1024)
#define MP_LOG_RING_DRAIN_MAX  16 /* lines drained per shipped event */
#define MP_LOG_RING_RBUF       512
/* Keep SPIFFS/DMA buffers away from the last few KiB of internal SRAM. */
#define MP_LOG_RING_MIN_HEAP   4096
#define MP_LOG_RING_RETRY_US   1000000

static bool    s_ring_mounted;
static bool    s_ring_has_spill;
static int     s_ring_wfd = -1;
static int     s_ring_rfd = -1;
static long    s_ring_wsize;
static int64_t s_ring_open_retry_us;
static char    s_ring_rb[MP_LOG_RING_RBUF];
static size_t  s_ring_rb_len;
static size_t  s_ring_rline_len;
static bool    s_ring_rdiscard;
static char    s_ring_line[MP_LOG_LINE_MAX];
static char    s_ring_tagged[MP_LOG_LINE_MAX + 24];

static void ring_mount(void)
{
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 5,
        /* first boot on a fresh partition formats it; afterwards mounts
         * are pure reads of existing state */
        .format_if_mount_failed = true,
    };
    if (esp_vfs_spiffs_register(&conf) != ESP_OK) {
        ESP_LOGW(TAG, "spiffs mount failed; ring spillover disabled");
        return;
    }
    /* a stale A from a previous boot becomes the drain slot */
    if (access(MP_LOG_RING_A, F_OK) == 0 && access(MP_LOG_RING_B, F_OK) != 0) {
        rename(MP_LOG_RING_A, MP_LOG_RING_B);
    }
    s_ring_mounted = true;
    struct stat sa, sb;
    long na = stat(MP_LOG_RING_A, &sa) == 0 ? (long)sa.st_size : -1;
    long nb = stat(MP_LOG_RING_B, &sb) == 0 ? (long)sb.st_size : -1;
    s_ring_has_spill = na >= 0 || nb >= 0;
    ESP_LOGI(TAG, "log ring mounted (A=%ld B=%ld bytes)", na, nb);
}

/* Use VFS file descriptors, not stdio FILE streams: fopen() lazily creates
 * a picolibc recursive-lock mutex and aborts() on allocation failure, which
 * turns low internal heap during an event storm into a panic reset. */
static void ring_writer_close(void)
{
    if (s_ring_wfd >= 0) {
        close(s_ring_wfd);
        s_ring_wfd = -1;
    }
}

static void ring_reader_reset(void)
{
    if (s_ring_rfd >= 0) {
        close(s_ring_rfd);
        s_ring_rfd = -1;
    }
    s_ring_rb_len = 0;
    s_ring_rline_len = 0;
    s_ring_rdiscard = false;
}

static void ring_write(const char *line)
{
    if (!s_ring_mounted) {
        return;
    }
    if (s_ring_wfd < 0) {
        int64_t now = esp_timer_get_time();
        if (now < s_ring_open_retry_us) {
            return;
        }
        if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) <
            MP_LOG_RING_MIN_HEAP) {
            s_ring_open_retry_us = now + MP_LOG_RING_RETRY_US;
            return;
        }
        int fd = open(MP_LOG_RING_A, O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (fd < 0) {
            s_ring_open_retry_us = now + MP_LOG_RING_RETRY_US;
            return;
        }
        struct stat st;
        s_ring_wsize = stat(MP_LOG_RING_A, &st) == 0 ? (long)st.st_size : 0;
        s_ring_wfd = fd;
    }
    size_t left = strlen(line);
    const char *p = line;
    while (left) {
        ssize_t n = write(s_ring_wfd, p, left);
        if (n <= 0) {
            ring_writer_close();
            return;
        }
        p += n;
        left -= (size_t)n;
        s_ring_wsize += (long)n;
        s_ring_has_spill = true;
    }
    if (s_ring_wsize >= MP_LOG_RING_SLOT_BYTES) {
        ring_writer_close();
        /* rotation discards the undrained remainder of B */
        ring_reader_reset();
        remove(MP_LOG_RING_B);
        rename(MP_LOG_RING_A, MP_LOG_RING_B);
        s_ring_wsize = 0;
        s_ring_has_spill = true;
    }
}

static bool ring_send_line(void)
{
    s_ring_line[s_ring_rline_len] = '\0';
    /* Tag replays right after the opening '{' and keep the newline framing;
     * stream consumers split frames on '\n'. */
    if (s_ring_line[0] == '{') {
        snprintf(s_ring_tagged, sizeof(s_ring_tagged),
                 "{\"replay\":true,%s\n", s_ring_line + 1);
    } else {
        snprintf(s_ring_tagged, sizeof(s_ring_tagged), "%s\n", s_ring_line);
    }
    s_ring_rline_len = 0;
    return transport_send(s_ring_tagged, strlen(s_ring_tagged));
}

/* Send up to MP_LOG_RING_DRAIN_MAX backlog lines; stops at the first
 * transport failure, keeping the read position for the next round. */
static void ring_drain(void)
{
    if (!s_ring_mounted || !s_ring_has_spill) {
        return;
    }
    if (s_ring_rfd < 0) {
        if (access(MP_LOG_RING_B, F_OK) != 0) {
            /* B absent: promote the current write slot so spills from THIS
             * boot are drainable too — otherwise anything under the 128 KiB
             * overflow threshold stays stuck in A until a reboot. */
            if (access(MP_LOG_RING_A, F_OK) != 0) {
                s_ring_has_spill = false;
                return;
            }
            if (s_ring_wfd >= 0) {
                ring_writer_close();
                s_ring_wsize = 0;
            }
            if (rename(MP_LOG_RING_A, MP_LOG_RING_B) != 0) {
                return;
            }
        }
        if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) <
            MP_LOG_RING_MIN_HEAP) {
            return;
        }
        int fd = open(MP_LOG_RING_B, O_RDONLY);
        if (fd < 0) {
            return;
        }
        s_ring_rfd = fd;
        s_ring_rb_len = 0;
        s_ring_rline_len = 0;
        s_ring_rdiscard = false;
    }
    /* Only the logger task calls ring_drain(). Keep the large replay
     * buffers out of its stack: logger_task + ship + ring_drain otherwise
     * consume the entire 8 KiB allocation before entering VFS or lwIP. */
    int sent = 0;
    while (sent < MP_LOG_RING_DRAIN_MAX) {
        char *nl = s_ring_rb_len ? memchr(s_ring_rb, '\n', s_ring_rb_len)
                                 : NULL;
        if (nl) {
            size_t chunk = (size_t)(nl - s_ring_rb);
            size_t used = chunk + 1;
            bool complete = false;
            if (!s_ring_rdiscard) {
                size_t room = sizeof(s_ring_line) - 1 - s_ring_rline_len;
                size_t copy = chunk < room ? chunk : room;
                memcpy(s_ring_line + s_ring_rline_len, s_ring_rb, copy);
                s_ring_rline_len += copy;
                complete = copy == chunk;
            }
            if (used < s_ring_rb_len) {
                memmove(s_ring_rb, s_ring_rb + used, s_ring_rb_len - used);
            }
            s_ring_rb_len -= used;
            bool discarded = s_ring_rdiscard;
            s_ring_rdiscard = false;
            if (complete && !discarded) {
                if (!ring_send_line()) {
                    return;
                }
                sent++;
            } else {
                s_ring_rline_len = 0;
            }
            continue;
        }
        if (!s_ring_rdiscard && s_ring_rb_len) {
            size_t room = sizeof(s_ring_line) - 1 - s_ring_rline_len;
            size_t copy = s_ring_rb_len < room ? s_ring_rb_len : room;
            memcpy(s_ring_line + s_ring_rline_len, s_ring_rb, copy);
            s_ring_rline_len += copy;
            if (copy < s_ring_rb_len ||
                s_ring_rline_len >= sizeof(s_ring_line) - 1) {
                s_ring_rdiscard = true;
            }
        }
        s_ring_rb_len = 0;
        ssize_t n = read(s_ring_rfd, s_ring_rb, sizeof(s_ring_rb));
        if (n <= 0) {
            if (s_ring_rline_len && !s_ring_rdiscard) {
                if (!ring_send_line()) {
                    return;
                }
            }
            ring_reader_reset();
            remove(MP_LOG_RING_B);
            /* promote whatever accumulated in A while draining */
            if (s_ring_wfd >= 0) {
                ring_writer_close();
                s_ring_wsize = 0;
            }
            if (access(MP_LOG_RING_A, F_OK) == 0) {
                rename(MP_LOG_RING_A, MP_LOG_RING_B);
            } else {
                s_ring_has_spill = false;
            }
            return;
        }
        s_ring_rb_len = (size_t)n;
    }
}

/* --------------------------------------------------------------- encoding */

static int format_msg(const mp_evt_t *m, uint32_t seq, const char *persona,
                      char *out, size_t n)
{
    char sip[16], dip[16];
    mp_ip4_str(m->src_ip, sip, sizeof(sip));
    mp_ip4_str(m->dst_ip, dip, sizeof(dip));

    return snprintf(out, n,
                    "{\"v\":1,\"ts\":%lld,\"boot\":%u,\"seq\":%u,\"sid\":%u,"
                    "\"evt\":\"%s\",\"proto\":\"%s\",\"persona\":\"%s\","
                    "\"sip\":\"%s\",\"sport\":%u,\"dip\":\"%s\",\"dport\":%u,"
                    "\"data\":{%s}}",
                    (long long)m->ts_ms, (unsigned)s_boot, (unsigned)seq,
                    (unsigned)m->sid, m->evt, m->proto, persona,
                    sip, (unsigned)m->src_port, dip, (unsigned)m->dst_port,
                    m->data);
}

static void ship(const mp_evt_t *m, uint32_t seq, char *line, size_t line_cap)
{
    /* Per-session persona (phase 2 multi-IP) wins; otherwise the global one
     * set by mp_log_set_persona() for system events. */
    int n = format_msg(m, seq, m->persona ? m->persona : s_persona,
                       line, line_cap);
    if (n < 0 || (size_t)n + 1 >= line_cap) {
        return; /* cannot happen with MP_LOG_LINE_MAX >> MP_EVT_DATA_MAX */
    }
    line[n++] = '\n'; /* newline framing so TCP receivers can split */
    line[n] = '\0';
    if (transport_send(line, (size_t)n)) {
        ring_drain(); /* transport healthy: opportunistically flush backlog */
    } else {
        ring_write(line);
    }
    if (mp_cfg_bool("log.console", MP_CFG_DEFAULT_CONSOLE)) {
        mp_console_io_write(line, (size_t)n);
    }
}

/* ------------------------------------------------------------------ queue */

void mp_evt_send(mp_evt_t *e)
{
    if (!s_queue) {
        return;
    }
    e->ts_ms = esp_timer_get_time() / 1000;
    if (xQueueSend(s_queue, e, 0) != pdTRUE) {
        portENTER_CRITICAL(&s_drop_lock);
        s_dropped++;
        portEXIT_CRITICAL(&s_drop_lock);
    }
}

static void logger_task(void *arg)
{
    (void)arg;
    mp_evt_t m;
    /* This task is the sole ship() caller; static storage avoids holding the
     * line buffer on the stack across transport and ring-replay calls. */
    static char line[MP_LOG_LINE_MAX];
    TickType_t last_yield = xTaskGetTickCount();
    for (;;) {
        if (xQueueReceive(s_queue, &m, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        ship(&m, ++s_seq, line, sizeof(line));

        portENTER_CRITICAL(&s_drop_lock);
        uint32_t dropped = s_dropped;
        s_dropped = 0;
        portEXIT_CRITICAL(&s_drop_lock);
        if (dropped) {
            mp_evt_t d;
            mp_evt_begin(&d, NULL, "system", "log.dropped");
            mp_evt_int(&d, "count", (long long)dropped);
            d.ts_ms = esp_timer_get_time() / 1000;
            ship(&d, ++s_seq, line, sizeof(line));
        }
        /* A sustained event burst must not keep this priority-5 task ready
         * for seconds at a time: starve IDLE and the task watchdog trips.
         * Briefly yield after ~50 ms of continuous logging. */
        TickType_t now = xTaskGetTickCount();
        if ((TickType_t)(now - last_yield) >= pdMS_TO_TICKS(50)) {
            last_yield = now;
            vTaskDelay(1);
        }
    }
}

/* ---------------------------------------------------------------- startup */

static void read_boot_counter(void)
{
    nvs_handle_t h;
    uint32_t     v = 0;
    if (nvs_open("mp", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (nvs_get_u32(h, "boot", &v) != ESP_OK) {
        v = 0;
    }
    v++;
    s_boot = v;
    nvs_set_u32(h, "boot", v);
    nvs_commit(h);
    nvs_close(h);
}

/* Installed into mp_cfg: every change becomes a system.config audit event. */
static void cfg_audit(const char *key, const char *oldv, const char *newv,
                      const char *src)
{
    mp_evt_t e;
    mp_evt_begin(&e, NULL, "system", "config");
    mp_evt_str(&e, "key", key);
    mp_evt_str(&e, "old", oldv);
    mp_evt_str(&e, "new", newv);
    mp_evt_str(&e, "src", src);
    mp_evt_send(&e);
}

esp_err_t mp_log_init(void)
{
    /* keys must be registered before ANY mp_cfg_* read here, or an NVS
     * override of that key (e.g. log.ring=false) is invisible */
    mp_cfg_register(s_cfg_keys, sizeof(s_cfg_keys) / sizeof(s_cfg_keys[0]));
    mp_cfg_set_audit_hook(cfg_audit);

    read_boot_counter();
    if (mp_cfg_bool("log.ring", true)) {
        ring_mount();
    }

    char host[16];
    mp_cfg_str("log.host", host, sizeof(host));

    memset(&s_dest, 0, sizeof(s_dest));
    s_dest.sin_family = AF_INET;
    s_dest.sin_port = htons((uint16_t)mp_cfg_u32("log.port", CONFIG_MICROPOT_LOG_PORT));
    if (!mp_cfg_bool("log.unified", true) &&
        inet_pton(AF_INET, host, &s_dest.sin_addr) != 1) {
        ESP_LOGE(TAG, "invalid legacy log host '%s'", host);
        return ESP_ERR_INVALID_ARG;
    }

    s_use_tcp = mp_cfg_bool("log.tcp", MP_CFG_DEFAULT_TCP);
    /* Socket is opened lazily on first send: the lwIP/tcpip stack must already
     * be initialised (esp_netif_init) before any socket() call. */

    /* The event queue lives in PSRAM: producers only call
     * xQueueSend from task context (never an ISR), so it is safe there and
     * keeps HP SRAM free. The logger task itself stays internal because it
     * commits the NVS boot counter. */
    s_queue = xQueueCreateWithCaps(mp_cfg_u32("log.queue", MP_LOG_QUEUE_LEN),
                                   sizeof(mp_evt_t), MALLOC_CAP_SPIRAM);
    if (!s_queue) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(logger_task, "mp_log", MP_LOG_TASK_STACK, NULL,
                    MP_LOG_TASK_PRIO, NULL) != pdPASS) {
        vQueueDeleteWithCaps(s_queue);
        s_queue = NULL;
        return ESP_ERR_NO_MEM;
    }

    if (mp_cfg_bool("log.unified", true)) {
        ESP_LOGI(TAG, "logger ready -> authenticated management stream (boot #%u)",
                 (unsigned)s_boot);
    } else {
        ESP_LOGI(TAG, "logger ready -> %s:%u over %s (boot #%u)",
                 host, (unsigned)mp_cfg_u32("log.port", CONFIG_MICROPOT_LOG_PORT),
                 s_use_tcp ? "TCP" : "UDP", (unsigned)s_boot);
    }
    return ESP_OK;
}

void mp_log_set_sink(mp_log_sink_t sink)
{
    /* Installed once by mp_ctl_start(); the logger task reads it afterwards. */
    s_sink = sink;
}

void mp_log_set_persona(const char *persona_id)
{
    if (!persona_id) {
        return;
    }
    snprintf(s_persona, sizeof(s_persona), "%s", persona_id);
}

void mp_log_stats(uint32_t *dropped, uint32_t *queued)
{
    if (dropped) {
        *dropped = s_dropped;
    }
    if (queued) {
        *queued = s_queue ? uxQueueMessagesWaiting(s_queue) : 0;
    }
}

void mp_log_net_stats(uint32_t *send_failed, uint32_t *reconnects)
{
    if (send_failed) {
        *send_failed = s_send_failed;
    }
    if (reconnects) {
        *reconnects = s_reconnects;
    }
}

uint32_t mp_log_boot_count(void)
{
    return s_boot;
}

/* ----------------------------------------------------- phase-1 wrappers */

void mp_log_net_up(const char *ip, const char *gw, const char *mac)
{
    mp_evt_t e;
    mp_evt_begin(&e, NULL, "system", "net.up");
    mp_evt_str(&e, "ip", ip);
    mp_evt_str(&e, "gw", gw);
    mp_evt_str(&e, "mac", mac);
    mp_evt_send(&e);
}

void mp_log_service(const char *service, uint16_t port, bool up)
{
    mp_evt_t e;
    mp_evt_begin(&e, NULL, "system", "svc");
    mp_evt_str(&e, "service", service);
    mp_evt_int(&e, "port", port);
    mp_evt_bool(&e, "up", up);
    mp_evt_send(&e);
}

void mp_log_telnet_connect(const mp_session_t *s)
{
    mp_evt_t e;
    mp_evt_begin(&e, s, "telnet", "telnet.connect");
    mp_evt_str(&e, "service", "telnet");
    mp_evt_send(&e);
}

void mp_log_telnet_login(const mp_session_t *s, const char *user, const char *pass,
                         bool ok, int attempt)
{
    mp_evt_t e;
    mp_evt_begin(&e, s, "telnet", "telnet.login_attempt");
    mp_evt_str(&e, "user", user);
    mp_evt_str(&e, "pass", pass);
    mp_evt_str(&e, "result", ok ? "ok" : "fail");
    mp_evt_int(&e, "attempt", attempt);
    mp_evt_send(&e);
}

void mp_log_telnet_command(const mp_session_t *s, const char *cmd)
{
    mp_evt_t e;
    mp_evt_begin(&e, s, "telnet", "telnet.command");
    mp_evt_str(&e, "cmd", cmd);
    mp_evt_send(&e);
}

void mp_log_telnet_disconnect(const mp_session_t *s, int64_t dur_ms, const char *reason)
{
    mp_evt_t e;
    mp_evt_begin(&e, s, "telnet", "telnet.disconnect");
    mp_evt_int(&e, "dur_ms", (long long)dur_ms);
    mp_evt_str(&e, "reason", reason);
    mp_evt_send(&e);
}

void mp_log_http_request(const mp_session_t *s, const char *method, const char *uri,
                         int code)
{
    mp_evt_t e;
    mp_evt_begin(&e, s, "http", "http.request");
    mp_evt_str(&e, "method", method);
    mp_evt_str(&e, "uri", uri);
    mp_evt_int(&e, "code", code);
    mp_evt_send(&e);
}

void mp_log_http_login(const mp_session_t *s, const char *user, const char *pass, bool ok)
{
    mp_evt_t e;
    mp_evt_begin(&e, s, "http", "http.login_attempt");
    mp_evt_str(&e, "user", user);
    mp_evt_str(&e, "pass", pass);
    mp_evt_str(&e, "result", ok ? "ok" : "fail");
    mp_evt_send(&e);
}

void mp_log_http_notfound(const mp_session_t *s, const char *uri)
{
    mp_evt_t e;
    mp_evt_begin(&e, s, "http", "http.notfound");
    mp_evt_str(&e, "uri", uri);
    mp_evt_send(&e);
}
