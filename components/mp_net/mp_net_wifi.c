#include <string.h>

#include "freertos/FreeRTOS.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include "mp_cfg.h"
#include "mp_net_internal.h"

#if CONFIG_MICROPOT_WIFI_ENABLE

static const char *TAG = "mp_net_wifi";

#define WIFI_RECONNECT_BASE_MS 1000
#define WIFI_RECONNECT_MAX_MS  30000

static esp_timer_handle_t s_reconnect_timer;
static unsigned           s_retry;
static bool               s_reconnect_pending;

static void reconnect_cb(void *arg)
{
    (void)arg;
    s_reconnect_pending = false;
    ESP_LOGI(TAG, "reconnecting (attempt %u)...", s_retry);
    esp_wifi_connect();
}

static void schedule_reconnect(void)
{
    s_retry++;
    uint32_t delay_ms = WIFI_RECONNECT_BASE_MS << (s_retry - 1);
    if (delay_ms > WIFI_RECONNECT_MAX_MS || s_retry > 20) {
        delay_ms = WIFI_RECONNECT_MAX_MS;
    }
    if (!s_reconnect_pending) {
        s_reconnect_pending = true;
        esp_timer_start_once(s_reconnect_timer, (uint64_t)delay_ms * 1000);
    }
    ESP_LOGW(TAG, "disconnected, reconnecting in %u ms", (unsigned)delay_ms);
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == WIFI_EVENT_STA_START) {
        mp_net_set_link(MP_NET_IF_WIFI, true);
        esp_wifi_connect();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        mp_net_set_link(MP_NET_IF_WIFI, false);
        schedule_reconnect();
    }
}

static void on_wifi_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    s_retry = 0;
    if (s_reconnect_pending) {
        esp_timer_stop(s_reconnect_timer);
        s_reconnect_pending = false;
    }
}

esp_err_t mp_net_wifi_start(const uint8_t mac_oui[3], const char *hostname)
{
    static const mp_cfg_key_t keys[] = {
        { .key = "wifi.ssid", .type = MP_CFG_T_STR,
          .dflt = { .u.str = CONFIG_MICROPOT_WIFI_SSID }, .needs_reboot = true,
          .group = "network", .description = "WiFi station SSID", .dangerous = true },
        { .key = "wifi.pass", .type = MP_CFG_T_STR,
          .dflt = { .u.str = CONFIG_MICROPOT_WIFI_PASSWORD }, .secret = true,
          .needs_reboot = true, .group = "network",
          .description = "WiFi station password", .dangerous = true },
    };
    if (mp_cfg_register(keys, sizeof(keys) / sizeof(keys[0])) != 0) {
        return ESP_FAIL;
    }

    const esp_timer_create_args_t targs = {
        .callback = reconnect_cb,
        .name = "mp_wifi_rc",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&targs, &s_reconnect_timer), TAG,
                        "reconnect timer creation failed");

    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    if (!netif) {
        return ESP_FAIL;
    }
    ESP_RETURN_ON_ERROR(mp_net_register_netif(MP_NET_IF_WIFI, netif), TAG,
                        "failed to register WiFi netif");

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "esp_wifi_init failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &on_wifi, NULL, NULL), TAG,
        "WiFi event registration failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &on_wifi_ip, NULL, NULL), TAG,
        "WiFi IP event registration failed");

    wifi_config_t wcfg = { 0 };
    char ssid[32], pass[64];
    mp_cfg_str("wifi.ssid", ssid, sizeof(ssid));
    mp_cfg_str("wifi.pass", pass, sizeof(pass));
    strlcpy((char *)wcfg.sta.ssid, ssid, sizeof(wcfg.sta.ssid));
    strlcpy((char *)wcfg.sta.password, pass, sizeof(wcfg.sta.password));
    wcfg.sta.threshold.authmode = WIFI_AUTH_OPEN;

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "set station mode failed");
    ESP_RETURN_ON_ERROR(mp_net_prepare_mac(MP_NET_IF_WIFI, mac_oui), TAG,
                        "WiFi MAC selection failed");
    uint8_t mac[6];
    mp_net_if_get_mac(MP_NET_IF_WIFI, mac);
    ESP_RETURN_ON_ERROR(esp_wifi_set_mac(WIFI_IF_STA, mac), TAG,
                        "WiFi MAC override failed");
    ESP_RETURN_ON_ERROR(mp_net_apply_hostname(MP_NET_IF_WIFI, hostname), TAG,
                        "WiFi hostname configuration failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wcfg), TAG,
                        "WiFi credential configuration failed");

#ifdef CONFIG_MICROPOT_USE_STATIC_IP
    ESP_RETURN_ON_ERROR(mp_net_apply_static_ip(MP_NET_IF_WIFI,
                        CONFIG_MICROPOT_STATIC_IP,
                        CONFIG_MICROPOT_STATIC_NETMASK,
                        CONFIG_MICROPOT_STATIC_GW), TAG,
                        "WiFi static IP configuration failed");
#endif

    ESP_LOGI(TAG, "station started, joining '%s'", ssid);
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "esp_wifi_start failed");
    /* Honeypots emulate mains-powered devices: modem sleep adds avoidable
     * jitter to interactive sessions and scanner timing. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), TAG, "disable modem sleep failed");
    return ESP_OK;
}

#else

esp_err_t mp_net_wifi_start(const uint8_t mac_oui[3], const char *hostname)
{
    (void)mac_oui;
    (void)hostname;
    return ESP_ERR_NOT_SUPPORTED;
}

#endif
