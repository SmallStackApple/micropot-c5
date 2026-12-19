/*
 * MicroPot-C5 — phase 1 entry point.
 *
 * Single device IP hosting two brand-driven honeypot services (Telnet + HTTP)
 * with structured JSON event logging to a PC collector.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <string.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "lwip/etharp.h"
#include "lwip/tcpip.h"
#include "lwip/ip_addr.h"
#include "ping/ping_sock.h"
#include "nvs_flash.h"
#include "esp_netif_net_stack.h" /* esp_netif_get_netif_impl */

#include "mp_core.h"
#include "mp_brand_hikvision.h"
#include "mp_brand_linux419.h"
#include "mp_brand_printer.h"
#include "mp_brand_router.h"
#include "mp_cfg.h"
#include "mp_cfg_esp.h"
#include "mp_cli.h"
#include "mp_ctl.h"
#include "mp_ftpd.h"
#include "mp_http_ui.h"
#include "mp_apache.h"
#include "mp_log.h"
#include "mp_ssh_server.h"
#include "mp_net.h"
#include "mp_perf.h"
#include "mp_ssh_banner.h"
#include "mp_stack419.h"
#include "mp_telnet.h"
#include "mp_xport.h"

static const char *TAG = "micropot";

/* Compile-time fallbacks for the runtime-overridable service ports. The
 * active values live in NVS/config (port.telnet, port.http, port.ssh,
 * port.ftp) and can be changed without rebuilding. */
#define DEFAULT_TELNET_PORT 23
#define DEFAULT_HTTP_PORT   80
#define DEFAULT_SSH_PORT    22
#define DEFAULT_FTP_PORT    21

/* Fatal startup error: log, give the collector a moment, then restart.
 * app_main must never return with services half-started. */
static void fatal_restart(const char *what)
{
    ESP_LOGE(TAG, "fatal: %s — restarting in 3 s", what);
    vTaskDelay(pdMS_TO_TICKS(3000));
    esp_restart();
}

/* Register every compiled-in brand and wire profile. */
static void register_all(void)
{
    mp_brand_register(&mp_brand_hikvision);
    mp_brand_register(&mp_brand_router);
    mp_brand_register(&mp_brand_printer);
    mp_brand_register(&mp_brand_linux419);
    mp_wprof_register(&mp_wprof_linux419);
}

static void register_release(const char *id, const char *kind,
                             const char *version, const mp_service_ops_t *ops,
                             const mp_brand_t *brand, const void *behavior,
                             uint16_t port, bool multi_instance)
{
    mp_service_release_t release = {
        .id = id, .kind = kind, .version = version, .ops = ops,
        .brand = brand, .behavior = behavior, .default_port = port,
        .multi_instance = multi_instance,
    };
    ESP_ERROR_CHECK(mp_registry_register_release(&release));
}

static void register_service_releases(void)
{
    /* Identity-independent service catalog. Brand pointers own behaviour data
     * only. Reference versions are registered first. Keep this out of
     * app_main's stack: a descriptor table there overflows the main task. */
    register_release("apache", "http", "2.4.38", mp_apache_get_ops(),
                     &mp_brand_linux419, NULL, 80, true);
    register_release("apache", "http", "2.4.49", mp_apache_get_ops(),
                     &mp_brand_linux419,
                     mp_brand_behavior(&mp_brand_linux419, "httpd@2.4.49"),
                     80, true);
    register_release("openssh", "ssh", "7.9p1", mp_ssh_server_get_ops(),
                     &mp_brand_linux419, NULL, 22, true);
    register_release("openssh", "ssh", "8.4p1", mp_ssh_server_get_ops(),
                     &mp_brand_linux419,
                     mp_brand_behavior(&mp_brand_linux419, "sshd@8.4p1"),
                     22, true);
    register_release("vsftpd", "ftp", "3.0.3", mp_ftpd_get_ops(),
                     &mp_brand_linux419, NULL, 21, true);
    register_release("linux-telnet", "telnet", "4.19", mp_telnet_get_ops(),
                     &mp_brand_linux419, NULL, 23, true);
    register_release("hikvision-telnet", "telnet", "1.19.4",
                     mp_telnet_get_ops(), &mp_brand_hikvision, NULL, 23, true);
    register_release("tplink-telnet", "telnet", "2.6.36",
                     mp_telnet_get_ops(), &mp_brand_router, NULL, 23, true);
    register_release("hp-jetdirect", "telnet", "010.010.010",
                     mp_telnet_get_ops(), &mp_brand_printer, NULL, 23, true);
    register_release("boa", "http", "0.94.14rc21", mp_http_ui_get_ops(),
                     &mp_brand_hikvision, NULL, 80, false);
    register_release("dropbear", "ssh", "2014.63", mp_ssh_banner_get_ops(),
                     &mp_brand_hikvision, NULL, 22, true);
    register_release("dropbear", "ssh", "2012.55", mp_ssh_banner_get_ops(),
                     &mp_brand_router, NULL, 22, true);
    register_release("openssh-banner", "ssh", "6.0p1",
                     mp_ssh_banner_get_ops(), &mp_brand_printer, NULL, 22, true);
    register_release("tplink-http", "http", "3.16.9", mp_http_ui_get_ops(),
                     &mp_brand_router, NULL, 80, false);
    register_release("hp-http", "http", "001.2408A", mp_http_ui_get_ops(),
                     &mp_brand_printer, NULL, 80, false);
}

/* Emitted when the global session budget is exhausted; runs in accept-loop
 * context, so it only enqueues and returns. */
static void on_session_overload(const char *service, uint16_t port)
{
    mp_evt_t e;
    mp_evt_begin(&e, NULL, "system", "svc.overload");
    mp_evt_str(&e, "service", service);
    mp_evt_int(&e, "port", port);
    mp_evt_send(&e);
}

static void log_started_services(void)
{
    for (size_t i = 0; i < mp_registry_count(); i++) {
        mp_service_t *svc = mp_registry_at(i);
        if (svc->started) {
            mp_log_service(svc->ops->name, svc->bind.port, true);
        }
    }
}

/* Bring up every wire profile referenced by the vdev table (dedup by
 * profile id; engine init is idempotent) and select the default backend
 * from the primary persona. */
static void wire_init(void)
{
    const char *inited[8];
    size_t n_inited = 0;

    for (size_t i = 0; i < mp_vdev_count(); i++) {
        const mp_persona_t *p = mp_vdev_at(i)->persona;
        char wire_buf[MP_CFG_STR_MAX + 1];
        const char *wire = mp_persona_wire(p, wire_buf, sizeof(wire_buf));
        if (!p || !wire || !wire[0]) {
            continue;
        }
        const mp_wprof_t *wp = mp_wprof_find(wire);
        if (!wp) {
            ESP_LOGE(TAG, "persona '%s' references unknown wire profile '%s'",
                     p->id, wire);
            continue;
        }
        bool seen = false;
        for (size_t j = 0; j < n_inited; j++) {
            if (strcmp(inited[j], wp->id) == 0) {
                seen = true;
            }
        }
        if (seen) {
            continue;
        }
        ESP_ERROR_CHECK(wp->init(wp->params));
        inited[n_inited++] = wp->id;
        if (i == 0) {
            mp_xport_use(wp->xport); /* primary persona's engine = default */
        }
    }

    /* Aliases can only be served by a packet-crafting engine. If no persona
     * pulled one in but the table has aliases, bring linux419 up as the
     * default backend. */
    if (mp_vdev_count() > 1 && n_inited == 0) {
        const mp_wprof_t *wp = mp_wprof_find("linux419");
        if (wp) {
            ESP_ERROR_CHECK(wp->init(wp->params));
            mp_xport_use(wp->xport);
        }
    }
}

#if CONFIG_MICROPOT_LINK_PROBES
/* ---- debug-only wire probes (NEVER ship enabled: periodic GARP/ping/ARP
 * is traffic a real Linux host never sends) --------------------------- */

/* Decisive liveness probe: ping the gateway once per stats round. */
static volatile int s_gw_rtt_ms = -2; /* -2 never ran, -1 timeout, >=0 rtt */

static void gw_ping_end(esp_ping_handle_t hdl, void *args)
{
    (void)args;
    uint32_t rtt = 0, replied = 0;
    esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &rtt, sizeof(rtt));
    esp_ping_get_profile(hdl, ESP_PING_PROF_REPLY, &replied, sizeof(replied));
    s_gw_rtt_ms = replied ? (int)rtt : -1;
}

static void gw_ping_once(void)
{
    uint32_t gw = mp_net_get_gw();
    if (!gw) {
        return;
    }
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    cfg.count = 1;
    cfg.timeout_ms = 1000;
    ip_addr_t target = { 0 };
    target.type = IPADDR_TYPE_V4;
    target.u_addr.ip4.addr = gw;
    cfg.target_addr = target;
    esp_ping_callbacks_t cbs = { .on_ping_end = gw_ping_end };
    esp_ping_handle_t hdl;
    if (esp_ping_new_session(&cfg, &cbs, &hdl) != ESP_OK) {
        return;
    }
    esp_ping_start(hdl);
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_ping_stop(hdl);
    esp_ping_delete_session(hdl);
}

/* ARP probe of the gateway — unlike ICMP, the gateway MUST answer ARP.
 * Each round checks the entry refreshed by the previous round's request,
 * so a stable entry proves our TX+RX both work at L2 even when the
 * scanner sees nothing. */
static volatile int s_gw_arp = -2; /* -2 never ran, -1 no entry, 1 resolved */

static void gw_arp_probe(void)
{
    uint32_t gw = mp_net_get_gw();
    struct netif *netif = esp_netif_get_netif_impl(mp_net_netif());
    if (!gw || !netif) {
        return;
    }
    LOCK_TCPIP_CORE();
    ip4_addr_t gw4 = { .addr = gw };
    struct eth_addr *eth = NULL;
    const ip4_addr_t *ip = NULL;
    s_gw_arp = (etharp_find_addr(netif, &gw4, &eth, &ip) >= 0) ? 1 : -1;
    etharp_request(netif, &gw4);  /* answer (if any) lands before next round */
    etharp_gratuitous(netif);     /* keep the AP's STA entry hot */
    UNLOCK_TCPIP_CORE();
}
#endif /* CONFIG_MICROPOT_LINK_PROBES */

#if CONFIG_MICROPOT_LINK_PROBES
/* Link-probe rounds live here (debug only); the health line moved to
 * mp_perf, which also feeds the collector. probe.enabled defaults OFF:
 * periodic ICMP/ARP to the gateway is traffic a real Linux host never
 * sends, so the compiled-in probes stay silent unless explicitly armed
 * for link diagnosis. */
static const mp_cfg_key_t probe_keys[] = {
    { .key = "probe.enabled", .type = MP_CFG_T_BOOL,
      .dflt = { .u.b = false }, .group = "debug",
      .description = "Enable active link probes", .advanced = true,
      .dangerous = true },
    { .key = "probe.int_s", .type = MP_CFG_T_U32,
      .dflt = { .u.u32 = 15 }, .u32_min = 5, .u32_max = 3600,
      .group = "debug", .description = "Link probe interval", .unit = "s",
      .advanced = true, .dangerous = true },
};

static void stats_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t int_s = mp_cfg_u32("probe.int_s", 15);
        vTaskDelay(pdMS_TO_TICKS(int_s * 1000));
        if (!mp_cfg_bool("probe.enabled", false)) {
            continue;
        }
        gw_arp_probe();
        gw_ping_once();
        ESP_LOGI(TAG, "probes: gwping %dms gwarp %d", s_gw_rtt_ms, s_gw_arp);
    }
}
#endif /* CONFIG_MICROPOT_LINK_PROBES */

static bool validate_persona(const mp_cfg_value_t *v)
{
    if (!v->u.str[0]) {
        return true; /* empty = Kconfig default persona */
    }
    /* Accept either a materialised profile or an enabled custom slot whose
     * id change is staged for the same reboot. */
    return mp_persona_find(v->u.str) != NULL ||
           mp_persona_staged_enabled(v->u.str);
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    /* Runtime config layer: opens the "mpc" NVS namespace; must precede any
     * component that registers keys or reads overrides (mp_log is first). */
    ESP_ERROR_CHECK(mp_cfg_init());
    ESP_ERROR_CHECK(mp_xport_init()); /* persistent PSRAM-task reaper */
    mp_ctl_init(); /* registers mgmt/ctl config keys */

    /* Persona/brand/vdev data is pure data, so resolve it before bringing
     * up the radio: the primary brand's OUI and persona hostname are applied
     * to the interface. */
    register_all();
    /* Materialise enabled custom persona slots before the primary-persona
     * validator, overlay registration and vdev snapshot consult the table. */
    ESP_ERROR_CHECK(mp_persona_profiles_init());

    /* Primary persona: runtime key wins over the Kconfig choice. Must be
     * applied before mp_vdev_load() snapshots vdev0. */
    static const mp_cfg_key_t persona_key[] = {
        { .key = "persona", .type = MP_CFG_T_STR, .dflt = { .u.str = "" },
          .validate = validate_persona, .needs_reboot = true,
          .group = "persona", .description = "Primary persona (empty = Kconfig)" },
    };
    mp_cfg_register(persona_key, sizeof(persona_key) / sizeof(persona_key[0]));
    ESP_ERROR_CHECK(mp_persona_cfg_init());
#if CONFIG_MICROPOT_LINK_PROBES
    mp_cfg_register(probe_keys, sizeof(probe_keys) / sizeof(probe_keys[0]));
#endif
    char pid[32];
    mp_cfg_str("persona", pid, sizeof(pid));
    if (pid[0]) {
        const mp_persona_t *p = mp_persona_find_enabled(pid);
        if (!p) {
            fatal_restart("unknown persona in config");
        }
        mp_persona_set_active(p);
    }
    mp_vdev_load();

    const mp_vdev_t *vdev0 = mp_vdev_at(0);
    const mp_persona_t *persona = vdev0->persona;
    const mp_brand_t   *brand = mp_brand_find(persona->brand_id);
    if (!brand) {
        ESP_LOGE(TAG, "persona '%s' references unknown brand '%s'", persona->id,
                 persona->brand_id);
        fatal_restart("unknown brand");
    }
    mp_log_set_persona(persona->id);
    ESP_LOGI(TAG, "persona '%s' -> brand '%s' (%s %s)", persona->id, brand->meta->id,
             brand->meta->vendor, brand->meta->model);

    /* The network stack (esp_netif/lwIP) must be up before anything creates a
     * socket, which is why mp_net_init() precedes mp_log_init(). */
    char persona_hostname[MP_CFG_STR_MAX + 1];
    const char *hostname = mp_persona_hostname(persona, persona_hostname,
                                               sizeof(persona_hostname));
    char exposure[12], wifi_mac[24], eth_mac[24];
    mp_persona_net_scope(persona, exposure, sizeof(exposure));
    mp_persona_net_mac(persona, true, wifi_mac, sizeof(wifi_mac));
    mp_persona_net_mac(persona, false, eth_mac, sizeof(eth_mac));
    mp_net_set_persona_profile(exposure, wifi_mac, eth_mac);
    ESP_ERROR_CHECK(mp_net_init(brand->meta->mac_oui, hostname));
    char primary_if[6] = { 0 };
    esp_netif_t *service_netif = mp_net_service_netif();
    if (service_netif) {
        ESP_ERROR_CHECK(esp_netif_get_netif_impl_name(service_netif, primary_if));
    }
    mp_registry_set_primary_if(primary_if[0] ? primary_if : NULL);
    /* Aliases always ride the default netif, independently of the primary
     * persona's service exposure. */
    ESP_ERROR_CHECK(mp_vif_install(esp_netif_get_netif_impl(mp_net_netif())));

    ESP_ERROR_CHECK(mp_log_init());
    mp_xport_set_overload_hook(on_session_overload);

    /* Wire personalities (Linux-4.19-behaving TCP/IP engines) are bound by
     * wire profile id per vdev — fully decoupled from brands. */
    ESP_ERROR_CHECK(mp_s419_profiles_init());
    wire_init();

    /* service ports: runtime-overridable, applied on the next boot */
    static const mp_cfg_key_t port_keys[] = {
        { .key = "port.telnet", .type = MP_CFG_T_U32,
          .dflt = { .u.u32 = DEFAULT_TELNET_PORT },
          .u32_min = 1, .u32_max = 65535, .needs_reboot = true,
          .group = "service", .description = "Global Telnet port fallback", .unit = "port" },
        { .key = "port.http", .type = MP_CFG_T_U32,
          .dflt = { .u.u32 = DEFAULT_HTTP_PORT },
          .u32_min = 1, .u32_max = 65535, .needs_reboot = true,
          .group = "service", .description = "Global HTTP port fallback", .unit = "port" },
        { .key = "port.ssh", .type = MP_CFG_T_U32,
          .dflt = { .u.u32 = DEFAULT_SSH_PORT },
          .u32_min = 1, .u32_max = 65535, .needs_reboot = true,
          .group = "service", .description = "Global SSH port fallback", .unit = "port" },
        { .key = "port.ftp", .type = MP_CFG_T_U32,
          .dflt = { .u.u32 = DEFAULT_FTP_PORT },
          .u32_min = 1, .u32_max = 65535, .needs_reboot = true,
          .group = "service", .description = "Global FTP port fallback", .unit = "port" },
    };
    mp_cfg_register(port_keys, sizeof(port_keys) / sizeof(port_keys[0]));
    ESP_LOGI(TAG, "config registry: %u/%u keys",
             (unsigned)mp_cfg_count(), (unsigned)MP_CFG_MAX_KEYS);

    mp_registry_register(mp_telnet_get_ops(), mp_bind_any(mp_cfg_u32("port.telnet", DEFAULT_TELNET_PORT)));
    mp_registry_register(mp_http_ui_get_ops(), mp_bind_any(mp_cfg_u32("port.http", DEFAULT_HTTP_PORT)));
    mp_registry_register(mp_apache_get_ops(), mp_bind_any(mp_cfg_u32("port.http", DEFAULT_HTTP_PORT)));
    mp_registry_register(mp_ssh_banner_get_ops(), mp_bind_any(mp_cfg_u32("port.ssh", DEFAULT_SSH_PORT)));
    mp_registry_register(mp_ssh_server_get_ops(), mp_bind_any(mp_cfg_u32("port.ssh", DEFAULT_SSH_PORT)));
    mp_registry_register(mp_ftpd_get_ops(), mp_bind_any(mp_cfg_u32("port.ftp", DEFAULT_FTP_PORT)));

    register_service_releases();

    char ip[16] = "0.0.0.0";
    char gw[16] = "0.0.0.0";
    if (mp_net_wait_connected(30000) == ESP_OK) {
        char mac[18] = "";
        mp_net_get_ip_str(ip, sizeof(ip));
        mp_net_get_gw_str(gw, sizeof(gw));
        mp_net_get_mac_str(mac, sizeof(mac));
        mp_log_net_up(ip, gw, mac);
        ESP_LOGI(TAG, "honeypot online at %s (gw %s, mac %s)", ip, gw, mac);
        /* A DHCP lease can collide with a statically configured alias —
         * the server doesn't know our aliases. The vif feed shadows that
         * alias (primary wins); warn so the operator moves the alias out
         * of the DHCP pool. */
        if (mp_vdev_by_vaddr(mp_net_get_ip())) {
            ESP_LOGW(TAG, "primary IP %s collides with a vdev alias — "
                     "alias shadowed, move it out of the DHCP pool", ip);
            mp_evt_t e;
            mp_evt_begin(&e, NULL, "system", "config_warn");
            mp_evt_str(&e, "msg", "primary IP collides with vdev alias");
            mp_evt_str(&e, "ip", ip);
            mp_evt_send(&e);
        }
    } else {
        ESP_LOGW(TAG, "no IP obtained on the default interface within timeout, "
                  "starting services anyway");
    }

    /* Keep the historical net.up event for the default interface and emit
     * one additional event per secondary physical interface. */
    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        if (i == mp_net_default_if() || !mp_net_if_connected(i)) {
            continue;
        }
        char ip2[16], gw2[16], mac2[18];
        mp_ip4_str(mp_net_if_ip(i), ip2, sizeof(ip2));
        mp_ip4_str(mp_net_if_gw(i), gw2, sizeof(gw2));
        uint8_t mac_bytes[6];
        mp_net_if_get_mac(i, mac_bytes);
        snprintf(mac2, sizeof(mac2), "%02x:%02x:%02x:%02x:%02x:%02x",
                 mac_bytes[0], mac_bytes[1], mac_bytes[2],
                 mac_bytes[3], mac_bytes[4], mac_bytes[5]);
        ESP_LOGI(TAG, "%s online at %s (gw %s, mac %s)",
                 mp_net_if_name(i), ip2, gw2, mac2);
        mp_evt_t e;
        mp_evt_begin(&e, NULL, "system", "net.up");
        mp_evt_str(&e, "if", mp_net_if_name(i));
        mp_evt_str(&e, "ip", ip2);
        mp_evt_str(&e, "gw", gw2);
        mp_evt_str(&e, "mac", mac2);
        mp_evt_bool(&e, "default", false);
        mp_evt_send(&e);
    }
    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        uint32_t physical = mp_net_if_ip(i);
        if (physical && mp_vdev_by_vaddr(physical)) {
            ESP_LOGW(TAG, "%s IP collides with a vdev alias — alias shadowed",
                     mp_net_if_name(i));
            mp_evt_t e;
            mp_evt_begin(&e, NULL, "system", "config_warn");
            mp_evt_str(&e, "msg", "physical IP collides with vdev alias");
            mp_evt_str(&e, "if", mp_net_if_name(i));
            mp_evt_send(&e);
        }
    }

    err = mp_registry_start_all();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "failed to start services: %s", esp_err_to_name(err));
        mp_registry_stop_all();
        fatal_restart("service start failed");
    }
    log_started_services();

    /* Management plane on its own dedicated address (no-op when mgmt.ip
     * is unset) plus the serial CLI fallback. */
    mp_ctl_start();
    /* vdev inventory + narrative coherence: distinct brand vendors on one
     * shared MAC read as "one box with aliases" — warn, don't forbid. */
    const char *va, *vb;
    if (!mp_vdev_vendor_coherent(&va, &vb)) {
        ESP_LOGW(TAG, "mixed vendors on one MAC (%s vs %s): aliases read as "
                 "one multi-identity host", va, vb);
        mp_evt_t e;
        mp_evt_begin(&e, NULL, "system", "config_warn");
        mp_evt_str(&e, "msg", "mixed brand vendors share one MAC");
        mp_evt_str(&e, "vendor_a", va);
        mp_evt_str(&e, "vendor_b", vb);
        mp_evt_send(&e);
    }
    for (size_t i = 1; i < mp_vdev_count(); i++) {
        const mp_vdev_t *v = mp_vdev_at(i);
        char ip[16];
        mp_ip4_str(v->vaddr, ip, sizeof(ip));
        mp_evt_t e;
        mp_evt_begin(&e, NULL, "system", "vdev");
        mp_evt_str(&e, "ip", ip);
        mp_evt_str(&e, "persona", v->persona ? v->persona->id : "mgmt");
        char wire_buf[MP_CFG_STR_MAX + 1];
        const char *wire = mp_persona_wire(v->persona, wire_buf, sizeof(wire_buf));
        mp_evt_str(&e, "wire", wire && wire[0] ? wire
                   : (v->vaddr ? "linux419" : "lwip"));
        mp_evt_send(&e);
    }

    char list[96] = "";
    for (size_t i = 0; i < mp_registry_count(); i++) {
        mp_service_t *svc = mp_registry_at(i);
        if (svc->started) {
            snprintf(list + strlen(list), sizeof(list) - strlen(list),
                     "%s%s:%d", list[0] ? ", " : "", svc->ops->name,
                     svc->bind.port);
        }
    }
    ESP_LOGI(TAG, "honeypot ready: %s", list);
    /* performance monitor: serial stats line + system.perf events */
    ESP_ERROR_CHECK(mp_perf_init());
#if CONFIG_MICROPOT_LINK_PROBES
    xTaskCreate(stats_task, "probes", 2048, NULL, 3, NULL);
#endif
    err = mp_cli_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "serial console start failed: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "main stack high water mark: %u bytes free",
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
}
