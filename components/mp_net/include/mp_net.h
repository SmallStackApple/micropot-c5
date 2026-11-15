#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MP_NET_IF_WIFI = 0,
    MP_NET_IF_W5500 = 1,
    MP_NET_IF_COUNT = 2,
} mp_net_if_t;

/**
 * Bring up the enabled WiFi station and/or W5500 Ethernet interfaces.
 *
 * @param mac_oui   3-byte vendor OUI to spoof, or NULL to keep each
 *                  interface's factory OUI. The last 3 bytes come from the
 *                  corresponding eFuse MAC so the two interfaces stay unique.
 * @param hostname  DHCP hostname advertised on enabled interfaces, or NULL.
 *
 * Credentials, interface selection, static addresses and W5500 pins come
 * from Kconfig; runtime net.* overrides select interfaces for the next boot.
 */
esp_err_t mp_net_init(const uint8_t mac_oui[3], const char *hostname);

/** Apply primary-persona network defaults before mp_net_init().
 *  scope is wifi/eth/both or empty to retain net.scope. MAC values are used
 *  only when the corresponding global net.*_mac override is absent. */
void mp_net_set_persona_profile(const char *scope, const char *wifi_mac,
                                const char *eth_mac);

/** Physical interface carrying primary services, or the default interface
 *  for a single-interface scope. NULL when services are exposed on both. */
esp_netif_t *mp_net_service_netif(void);

/** Selected single-interface service scope; returns the default interface
 *  when services are exposed on both. */
mp_net_if_t mp_net_service_if(void);

/** Block until the default interface obtains an IPv4 address, or timeout. */
esp_err_t mp_net_wait_connected(uint32_t timeout_ms);

/** Default-interface IPv4 in network byte order (0 before connect). */
uint32_t mp_net_get_ip(void);

/** Default netif handle (lwIP), for aliases and link diagnostics. */
esp_netif_t *mp_net_netif(void);

/** Default-interface MAC (post-spoofing). */
void mp_net_get_mac(uint8_t out[6]);

/** Human-readable default-interface IPv4 and gateway. */
void mp_net_get_ip_str(char *buf, size_t len);
void mp_net_get_gw_str(char *buf, size_t len);

/** Default gateway as a lwIP address word (0 when none). */
uint32_t mp_net_get_gw(void);
void mp_net_get_mac_str(char *buf, size_t len);

/* ---- physical-interface inventory and dual-interface helpers ---------- */

mp_net_if_t  mp_net_default_if(void);
const char  *mp_net_if_name(mp_net_if_t id);
bool         mp_net_if_enabled(mp_net_if_t id);
bool         mp_net_if_connected(mp_net_if_t id);
esp_netif_t *mp_net_if_netif(mp_net_if_t id);
uint32_t     mp_net_if_ip(mp_net_if_t id);
uint32_t     mp_net_if_gw(mp_net_if_t id);
void         mp_net_if_get_mac(mp_net_if_t id, uint8_t out[6]);

/** True when services are exposed on both physical primary addresses. */
bool mp_net_service_both(void);

/** True for any enabled physical primary address, regardless of scope. */
bool mp_net_ip_is_local(uint32_t ip);

/** True for a physical address on which primary services are exposed. */
bool mp_net_ip_is_serviced(uint32_t ip);

/** Physical netif owning @p ip, or NULL. Aliases intentionally return NULL. */
esp_netif_t *mp_net_netif_for_ip(uint32_t ip);

/** Resolve a session's local address to interface state. Aliases and unknown
 *  addresses use the default interface so alias responses stay coherent. */
void     mp_net_get_mac_for_ip(uint32_t ip, uint8_t out[6]);
uint32_t mp_net_get_gw_for_ip(uint32_t ip);

#ifdef __cplusplus
}
#endif
