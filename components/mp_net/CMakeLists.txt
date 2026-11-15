idf_component_register(
    SRCS "mp_net.c" "mp_net_wifi.c" "mp_net_w5500.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_wifi esp_netif esp_event esp_timer esp_eth esp_driver_spi espressif__w5500 lwip mp_core
    PRIV_REQUIRES esp_driver_gpio
)
