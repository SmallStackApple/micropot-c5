#pragma once

#include "mp_net.h"

/* Shared between mp_net.c and the two physical backend files. */
esp_err_t mp_net_wifi_start(const uint8_t mac_oui[3], const char *hostname);
esp_err_t mp_net_w5500_start(const uint8_t mac_oui[3], const char *hostname);

esp_err_t mp_net_register_netif(mp_net_if_t id, esp_netif_t *netif);
esp_err_t mp_net_prepare_mac(mp_net_if_t id, const uint8_t mac_oui[3]);
esp_err_t mp_net_apply_hostname(mp_net_if_t id, const char *hostname);
esp_err_t mp_net_apply_static_ip(mp_net_if_t id, const char *ip,
                                 const char *netmask, const char *gw);

void mp_net_set_link(mp_net_if_t id, bool up);
void mp_net_clear_ip(mp_net_if_t id);
