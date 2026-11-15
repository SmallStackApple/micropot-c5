#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "lwip/ip4_addr.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"

#include "mp_cfg.h"
#include "mp_net.h"
#include "mp_net_internal.h"
#include "mp_util.h"

static const char *TAG = "mp_net";

#define NET_IP_BIT(id) ((EventBits_t)(1U << (id)))

typedef struct {
    bool         enabled;
    bool         link;
    bool         connected;
    esp_netif_t *netif;
    uint8_t      mac[6];
    uint32_t     ip;
    uint32_t     gw;
} net_state_t;

static net_state_t       s_if[MP_NET_IF_COUNT];
static EventGroupHandle_t s_net_eg;
static mp_net_if_t        s_default_if;
static mp_net_if_t        s_service_if;
static bool               s_service_both;
static char               s_persona_scope[12];
static char               s_persona_mac[MP_NET_IF_COUNT][24];

void mp_net_set_persona_profile(const char *scope, const char *wifi_mac,
                                const char *eth_mac)
{
    snprintf(s_persona_scope, sizeof(s_persona_scope), "%s", scope ? scope : "");
    snprintf(s_persona_mac[MP_NET_IF_WIFI], sizeof(s_persona_mac[0]), "%s",
             wifi_mac ? wifi_mac : "");
    snprintf(s_persona_mac[MP_NET_IF_W5500], sizeof(s_persona_mac[0]), "%s",
             eth_mac ? eth_mac : "");
}

esp_netif_t *mp_net_service_netif(void)
{
    return s_service_both ? NULL : s_if[s_service_if].netif;
}

mp_net_if_t mp_net_service_if(void)
{
    return s_service_both ? s_default_if : s_service_if;
}

static bool valid_default(const mp_cfg_value_t *v)
{
    return strcmp(v->u.str, "wifi") == 0 || strcmp(v->u.str, "w5500") == 0;
}

static bool valid_scope(const mp_cfg_value_t *v)
{
    return strcmp(v->u.str, "default") == 0 || strcmp(v->u.str, "both") == 0;
}

static bool valid_mac_or_empty(const mp_cfg_value_t *v)
{
    uint8_t mac[6];
    return !v->u.str[0] || mp_parse_mac(v->u.str, mac);
}

static const char *const s_default_options[] = { "wifi", "w5500", NULL };
static const char *const s_scope_options[] = { "default", "both", NULL };

static net_state_t *state_for_netif(esp_netif_t *netif)
{
    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        if (s_if[i].netif == netif) {
            return &s_if[i];
        }
    }
    return NULL;
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    ip_event_got_ip_t *e = data;
    net_state_t *st = state_for_netif(e->esp_netif);
    if (!st) {
        return;
    }
    st->ip = e->ip_info.ip.addr;
    st->gw = e->ip_info.gw.addr;
    st->connected = st->ip != 0;
    if (st == &s_if[s_default_if]) {
        esp_netif_set_default_netif(st->netif);
    }
    if (st->connected) {
        int idx = (int)(st - s_if);
        xEventGroupSetBits(s_net_eg, NET_IP_BIT(idx));
        char ip[16];
        mp_ip4_str(st->ip, ip, sizeof(ip));
        ESP_LOGI(TAG, "%s got IP %s", mp_net_if_name(idx), ip);
        for (int i = 0; i < MP_NET_IF_COUNT; i++) {
            if (i != idx && s_if[i].connected && s_if[i].ip == st->ip) {
                ESP_LOGE(TAG, "%s and %s have the same IPv4 address",
                         mp_net_if_name(idx), mp_net_if_name(i));
            }
        }
    }
}

static void on_lost_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    /* Disconnect handlers clear state eagerly; this also covers DHCP lease
     * loss while the netif itself remains administratively up. */
    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        esp_netif_ip_info_t info = { 0 };
        if (s_if[i].netif && esp_netif_get_ip_info(s_if[i].netif, &info) == ESP_OK &&
            info.ip.addr == 0) {
            mp_net_clear_ip(i);
        }
    }
}

void mp_net_set_link(mp_net_if_t id, bool up)
{
    if (id < 0 || id >= MP_NET_IF_COUNT) {
        return;
    }
    s_if[id].link = up;
    ESP_LOGI(TAG, "%s link %s", mp_net_if_name(id), up ? "up" : "down");
    if (!up) {
        mp_net_clear_ip(id);
    }
}

void mp_net_clear_ip(mp_net_if_t id)
{
    if (id < 0 || id >= MP_NET_IF_COUNT) {
        return;
    }
    s_if[id].ip = 0;
    s_if[id].gw = 0;
    s_if[id].connected = false;
    if (s_net_eg) {
        xEventGroupClearBits(s_net_eg, NET_IP_BIT(id));
    }
}

esp_err_t mp_net_register_netif(mp_net_if_t id, esp_netif_t *netif)
{
    if (id < 0 || id >= MP_NET_IF_COUNT || !netif) {
        return ESP_ERR_INVALID_ARG;
    }
    s_if[id].netif = netif;
    if (id == s_default_if) {
        return esp_netif_set_default_netif(netif);
    }
    return ESP_OK;
}

esp_err_t mp_net_apply_hostname(mp_net_if_t id, const char *hostname)
{
    char configured[48];
    mp_cfg_str("net.hostname", configured, sizeof(configured));
    const char *use_hostname = configured[0] ? configured : hostname;
    if (!use_hostname || !use_hostname[0]) {
        return ESP_OK;
    }
    esp_err_t err = esp_netif_set_hostname(s_if[id].netif, use_hostname);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "%s DHCP hostname set to '%s'", mp_net_if_name(id), use_hostname);
    }
    return err;
}

esp_err_t mp_net_prepare_mac(mp_net_if_t id, const uint8_t mac_oui[3])
{
    const char *key = id == MP_NET_IF_WIFI ? "net.wifi_mac" : "net.eth_mac";
    char configured[24];
    mp_cfg_str(key, configured, sizeof(configured));
    bool explicit_global = mp_cfg_is_overridden(key);
    if (!configured[0] && !explicit_global && id == s_default_if) {
        /* Backward compatibility: the historical single override belongs to
         * the selected default interface. A secondary NIC must never copy it. */
        mp_cfg_str("net.mac", configured, sizeof(configured));
    }
    if (!configured[0] && !explicit_global) {
        /* A primary persona may provide per-interface defaults. An explicit
         * global net.wifi_mac/net.eth_mac value (including empty "automatic")
         * always wins; otherwise legacy net.mac wins on the default NIC. */
        snprintf(configured, sizeof(configured), "%s", s_persona_mac[id]);
    }

    uint8_t mac[6] = { 0 };
    bool have_override = configured[0] && mp_parse_mac(configured, mac);
    if (configured[0] && !have_override) {
        ESP_LOGW(TAG, "%s MAC override '%s' invalid; using generated MAC",
                 mp_net_if_name(id), configured);
    }
    if (!have_override) {
        esp_mac_type_t type = id == MP_NET_IF_WIFI ? ESP_MAC_WIFI_STA : ESP_MAC_ETH;
        esp_err_t err = esp_read_mac(mac, type);
        if (err != ESP_OK) {
            return err;
        }
        if (mac_oui && (mac_oui[0] | mac_oui[1] | mac_oui[2])) {
            memcpy(mac, mac_oui, 3);
        }
    }

    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        static const uint8_t zero[6] = { 0 };
        if (i != id && s_if[i].enabled && memcmp(s_if[i].mac, zero, 6) != 0 &&
            memcmp(s_if[i].mac, mac, 6) == 0) {
            ESP_LOGE(TAG, "%s and %s resolve to the same MAC",
                     mp_net_if_name(id), mp_net_if_name(i));
            return ESP_ERR_INVALID_STATE;
        }
    }
    memcpy(s_if[id].mac, mac, 6);
    ESP_LOGI(TAG, "%s MAC %02x:%02x:%02x:%02x:%02x:%02x%s",
             mp_net_if_name(id), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
             have_override ? " (override)" : "");
    return ESP_OK;
}

esp_err_t mp_net_apply_static_ip(mp_net_if_t id, const char *ip,
                                 const char *netmask, const char *gw)
{
    esp_err_t err = esp_netif_dhcpc_stop(s_if[id].netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        return err;
    }
    ip4_addr_t parsed_ip, parsed_mask, parsed_gw;
    if (ip4addr_aton(ip, &parsed_ip) != 1 ||
        ip4addr_aton(netmask, &parsed_mask) != 1 ||
        ip4addr_aton(gw, &parsed_gw) != 1) {
        ESP_LOGE(TAG, "%s has invalid static IP configuration", mp_net_if_name(id));
        return ESP_ERR_INVALID_ARG;
    }
    esp_netif_ip_info_t info = {
        .ip.addr = parsed_ip.addr,
        .netmask.addr = parsed_mask.addr,
        .gw.addr = parsed_gw.addr,
    };
    return esp_netif_set_ip_info(s_if[id].netif, &info);
}

esp_err_t mp_net_init(const uint8_t mac_oui[3], const char *hostname)
{
#if CONFIG_MICROPOT_WIFI_ENABLE
#define WIFI_DEFAULT true
#else
#define WIFI_DEFAULT false
#endif
#if CONFIG_MICROPOT_W5500_ENABLE
#define ETH_DEFAULT true
#else
#define ETH_DEFAULT false
#endif
#if CONFIG_MICROPOT_DEFAULT_W5500
#define DEFAULT_NAME "w5500"
#else
#define DEFAULT_NAME "wifi"
#endif
#if CONFIG_MICROPOT_SERVICES_BOTH
#define SCOPE_DEFAULT "both"
#else
#define SCOPE_DEFAULT "default"
#endif
    static const mp_cfg_key_t keys[] = {
        { .key = "net.wifi_on", .type = MP_CFG_T_BOOL,
          .dflt = { .u.b = WIFI_DEFAULT }, .needs_reboot = true,
          .group = "network", .description = "Enable compiled WiFi support",
          .dangerous = true },
        { .key = "net.eth_on", .type = MP_CFG_T_BOOL,
          .dflt = { .u.b = ETH_DEFAULT }, .needs_reboot = true,
          .group = "network", .description = "Enable compiled W5500 support",
          .dangerous = true },
        { .key = "net.default", .type = MP_CFG_T_STR,
          .dflt = { .u.str = DEFAULT_NAME }, .validate = valid_default,
          .needs_reboot = true, .group = "network",
          .description = "Default route and alias carrier",
          .options = s_default_options, .dangerous = true },
        { .key = "net.scope", .type = MP_CFG_T_STR,
          .dflt = { .u.str = SCOPE_DEFAULT }, .validate = valid_scope,
          .needs_reboot = true, .group = "network",
          .description = "Primary service interface scope",
          .options = s_scope_options, .dangerous = true },
        /* Full per-interface overrides. Empty = legacy net.mac on the
         * default interface, otherwise brand OUI + factory tail. */
        { .key = "net.wifi_mac", .type = MP_CFG_T_STR, .dflt = { .u.str = "" },
          .validate = valid_mac_or_empty, .needs_reboot = true,
          .group = "network",
          .description = "WiFi MAC override (empty = automatic)", .dangerous = true },
        { .key = "net.eth_mac", .type = MP_CFG_T_STR, .dflt = { .u.str = "" },
          .validate = valid_mac_or_empty, .needs_reboot = true,
          .group = "network",
          .description = "W5500 MAC override (empty = automatic)", .dangerous = true },
        { .key = "net.mac", .type = MP_CFG_T_STR, .dflt = { .u.str = "" },
          .validate = valid_mac_or_empty, .needs_reboot = true,
          .group = "network",
          .description = "Legacy default-interface MAC override", .dangerous = true },
        { .key = "net.hostname", .type = MP_CFG_T_STR, .dflt = { .u.str = "" },
          .needs_reboot = true, .group = "network",
          .description = "Global DHCP hostname override" },
    };
    if (mp_cfg_register(keys, sizeof(keys) / sizeof(keys[0])) != 0) {
        return ESP_FAIL;
    }

    s_if[MP_NET_IF_WIFI].enabled = mp_cfg_bool("net.wifi_on", WIFI_DEFAULT);
    s_if[MP_NET_IF_W5500].enabled = mp_cfg_bool("net.eth_on", ETH_DEFAULT);
    char selected[12];
    mp_cfg_str("net.default", selected, sizeof(selected));
    s_default_if = strcmp(selected, "w5500") == 0 ? MP_NET_IF_W5500 : MP_NET_IF_WIFI;
    char scope[12];
    mp_cfg_str("net.scope", scope, sizeof(scope));
    s_service_if = s_default_if;
    s_service_both = strcmp(scope, "both") == 0;
    /* A persona exposure choice is a profile default. An explicit global
     * net.scope override always wins, including an explicit "default". */
    if (!mp_cfg_is_overridden("net.scope") && s_persona_scope[0]) {
        if (strcmp(s_persona_scope, "wifi") == 0) {
            s_service_if = MP_NET_IF_WIFI;
            s_service_both = false;
        } else if (strcmp(s_persona_scope, "eth") == 0 ||
                   strcmp(s_persona_scope, "w5500") == 0) {
            s_service_if = MP_NET_IF_W5500;
            s_service_both = false;
        } else if (strcmp(s_persona_scope, "both") == 0) {
            s_service_both = true;
        } else {
            ESP_LOGE(TAG, "persona exposure '%s' is invalid", s_persona_scope);
            return ESP_ERR_INVALID_ARG;
        }
    }

    if (!s_if[MP_NET_IF_WIFI].enabled && !s_if[MP_NET_IF_W5500].enabled) {
        ESP_LOGE(TAG, "both network interfaces are disabled");
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_if[s_default_if].enabled) {
        ESP_LOGE(TAG, "default interface '%s' is disabled", selected);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_service_both &&
        (!s_if[MP_NET_IF_WIFI].enabled || !s_if[MP_NET_IF_W5500].enabled)) {
        ESP_LOGE(TAG, "service scope 'both' requires both interfaces enabled");
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_service_both && !s_if[s_service_if].enabled) {
        ESP_LOGE(TAG, "persona exposure interface '%s' is disabled",
                 mp_net_if_name(s_service_if));
        return ESP_ERR_INVALID_STATE;
    }
#if CONFIG_MICROPOT_USE_STATIC_IP && CONFIG_MICROPOT_W5500_USE_STATIC_IP
    if (s_if[MP_NET_IF_WIFI].enabled && s_if[MP_NET_IF_W5500].enabled &&
        strcmp(CONFIG_MICROPOT_STATIC_IP, CONFIG_MICROPOT_W5500_STATIC_IP) == 0) {
        ESP_LOGE(TAG, "WiFi and W5500 static IPv4 addresses must differ");
        return ESP_ERR_INVALID_ARG;
    }
#endif
#ifndef CONFIG_MICROPOT_WIFI_ENABLE
    if (s_if[MP_NET_IF_WIFI].enabled) {
        ESP_LOGE(TAG, "WiFi support was not compiled in");
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
#ifndef CONFIG_MICROPOT_W5500_ENABLE
    if (s_if[MP_NET_IF_W5500].enabled) {
        ESP_LOGE(TAG, "W5500 support was not compiled in");
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif

    s_net_eg = xEventGroupCreate();
    if (!s_net_eg) {
        return ESP_ERR_NO_MEM;
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &on_ip, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_ETH_GOT_IP, &on_ip, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_LOST_IP, &on_lost_ip, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_ETH_LOST_IP, &on_lost_ip, NULL, NULL));

    esp_err_t err = ESP_OK;
    if (s_if[MP_NET_IF_WIFI].enabled) {
        err = mp_net_wifi_start(mac_oui, hostname);
    }
    if (err == ESP_OK && s_if[MP_NET_IF_W5500].enabled) {
        err = mp_net_w5500_start(mac_oui, hostname);
    }
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "default=%s services=%s", mp_net_if_name(s_default_if),
             s_service_both ? "both" : mp_net_if_name(s_service_if));
    return ESP_OK;
}

esp_err_t mp_net_wait_connected(uint32_t timeout_ms)
{
    mp_net_if_t wait_if = s_service_both ? s_default_if : s_service_if;
    EventBits_t bits = xEventGroupWaitBits(s_net_eg, NET_IP_BIT(wait_if),
                                           pdFALSE, pdTRUE,
                                           pdMS_TO_TICKS(timeout_ms));
    return (bits & NET_IP_BIT(wait_if)) ? ESP_OK : ESP_ERR_TIMEOUT;
}

mp_net_if_t mp_net_default_if(void) { return s_default_if; }

const char *mp_net_if_name(mp_net_if_t id)
{
    if (id == MP_NET_IF_WIFI) return "wifi";
    if (id == MP_NET_IF_W5500) return "w5500";
    return "unknown";
}

bool mp_net_if_enabled(mp_net_if_t id)
{
    return id >= 0 && id < MP_NET_IF_COUNT && s_if[id].enabled;
}

bool mp_net_if_connected(mp_net_if_t id)
{
    return id >= 0 && id < MP_NET_IF_COUNT && s_if[id].connected;
}

esp_netif_t *mp_net_if_netif(mp_net_if_t id)
{
    return id >= 0 && id < MP_NET_IF_COUNT ? s_if[id].netif : NULL;
}

uint32_t mp_net_if_ip(mp_net_if_t id)
{
    return id >= 0 && id < MP_NET_IF_COUNT ? s_if[id].ip : 0;
}

uint32_t mp_net_if_gw(mp_net_if_t id)
{
    return id >= 0 && id < MP_NET_IF_COUNT ? s_if[id].gw : 0;
}

void mp_net_if_get_mac(mp_net_if_t id, uint8_t out[6])
{
    if (out && id >= 0 && id < MP_NET_IF_COUNT) {
        memcpy(out, s_if[id].mac, 6);
    }
}

bool mp_net_service_both(void) { return s_service_both; }

bool mp_net_ip_is_local(uint32_t ip)
{
    if (!ip) return false;
    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        if (s_if[i].connected && s_if[i].ip == ip) return true;
    }
    return false;
}

bool mp_net_ip_is_serviced(uint32_t ip)
{
    if (!mp_net_ip_is_local(ip)) return false;
    return s_service_both || s_if[s_service_if].ip == ip;
}

esp_netif_t *mp_net_netif_for_ip(uint32_t ip)
{
    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        if (s_if[i].connected && s_if[i].ip == ip) return s_if[i].netif;
    }
    return NULL;
}

void mp_net_get_mac_for_ip(uint32_t ip, uint8_t out[6])
{
    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        if (s_if[i].connected && s_if[i].ip == ip) {
            mp_net_if_get_mac(i, out);
            return;
        }
    }
    mp_net_get_mac(out);
}

uint32_t mp_net_get_gw_for_ip(uint32_t ip)
{
    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        if (s_if[i].connected && s_if[i].ip == ip) return s_if[i].gw;
    }
    return mp_net_get_gw();
}

uint32_t mp_net_get_ip(void) { return s_if[s_default_if].ip; }
esp_netif_t *mp_net_netif(void) { return s_if[s_default_if].netif; }
uint32_t mp_net_get_gw(void) { return s_if[s_default_if].gw; }

void mp_net_get_mac(uint8_t out[6])
{
    if (out) memcpy(out, s_if[s_default_if].mac, 6);
}

void mp_net_get_ip_str(char *buf, size_t len)
{
    mp_ip4_str(mp_net_get_ip(), buf, len);
}

void mp_net_get_gw_str(char *buf, size_t len)
{
    mp_ip4_str(mp_net_get_gw(), buf, len);
}

void mp_net_get_mac_str(char *buf, size_t len)
{
    const uint8_t *m = s_if[s_default_if].mac;
    snprintf(buf, len, "%02x:%02x:%02x:%02x:%02x:%02x",
             m[0], m[1], m[2], m[3], m[4], m[5]);
}
