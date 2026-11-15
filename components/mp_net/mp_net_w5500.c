#include "esp_check.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_log.h"

#include "mp_net_internal.h"

#if CONFIG_MICROPOT_W5500_ENABLE

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_eth_mac_w5500.h"
#include "esp_eth_phy_w5500.h"

static const char *TAG = "mp_net_w5500";
static esp_eth_handle_t s_eth;

static void on_eth(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == ETHERNET_EVENT_CONNECTED) {
        mp_net_set_link(MP_NET_IF_W5500, true);
        eth_speed_t speed;
        eth_duplex_t duplex;
        if (s_eth && esp_eth_ioctl(s_eth, ETH_CMD_G_SPEED, &speed) == ESP_OK &&
            esp_eth_ioctl(s_eth, ETH_CMD_G_DUPLEX_MODE, &duplex) == ESP_OK) {
            ESP_LOGI(TAG, "link %u Mbps, %s duplex",
                     speed == ETH_SPEED_10M ? 10U : 100U,
                     duplex == ETH_DUPLEX_HALF ? "half" : "full");
        }
    } else if (id == ETHERNET_EVENT_DISCONNECTED) {
        mp_net_set_link(MP_NET_IF_W5500, false);
    }
}

esp_err_t mp_net_w5500_start(const uint8_t mac_oui[3], const char *hostname)
{
    ESP_RETURN_ON_ERROR(mp_net_prepare_mac(MP_NET_IF_W5500, mac_oui), TAG,
                        "W5500 MAC selection failed");

    spi_bus_config_t bus = {
        .miso_io_num = CONFIG_MICROPOT_W5500_MISO_GPIO,
        .mosi_io_num = CONFIG_MICROPOT_W5500_MOSI_GPIO,
        .sclk_io_num = CONFIG_MICROPOT_W5500_SCLK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
    };
    spi_host_device_t host = (spi_host_device_t)CONFIG_MICROPOT_W5500_SPI_HOST;
    ESP_RETURN_ON_ERROR(spi_bus_initialize(host, &bus, SPI_DMA_CH_AUTO), TAG,
                        "SPI bus initialization failed");

    spi_device_interface_config_t spi_dev = {
        .mode = 0,
        .clock_speed_hz = CONFIG_MICROPOT_W5500_SPI_CLOCK_MHZ * 1000 * 1000,
        .spics_io_num = CONFIG_MICROPOT_W5500_CS_GPIO,
        .queue_size = 20,
    };
    eth_w5500_config_t w5500 = ETH_W5500_DEFAULT_CONFIG(host, &spi_dev);
    w5500.base.int_gpio_num = CONFIG_MICROPOT_W5500_INT_GPIO;
#if CONFIG_MICROPOT_W5500_INT_GPIO < 0
    w5500.base.poll_period_ms = CONFIG_MICROPOT_W5500_POLL_MS;
#endif

#if CONFIG_MICROPOT_W5500_INT_GPIO >= 0
    /* The W5500 driver installs a GPIO ISR handler when int_gpio_num is set.
     * Ensure the shared GPIO ISR service exists before driver installation;
     * without it the link still works but falls back to very slow polling. */
    esp_err_t isr_err = gpio_install_isr_service(0);
    if (isr_err != ESP_OK && isr_err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "GPIO ISR service setup failed: %s",
                 esp_err_to_name(isr_err));
    }
#endif

    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = 1; /* W5500 has a fixed PHY address. */
    phy_config.reset_gpio_num = CONFIG_MICROPOT_W5500_RST_GPIO;

    esp_eth_mac_t *mac = esp_eth_mac_new_w5500(&w5500, &mac_config);
    if (!mac) {
        ESP_LOGE(TAG, "failed to create W5500 MAC");
        return ESP_FAIL;
    }
    esp_eth_phy_t *phy = esp_eth_phy_new_w5500(&phy_config);
    if (!phy) {
        mac->del(mac);
        ESP_LOGE(TAG, "failed to create W5500 PHY");
        return ESP_FAIL;
    }
    esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
    ESP_RETURN_ON_ERROR(esp_eth_driver_install(&eth_config, &s_eth), TAG,
                        "W5500 driver installation failed");

    uint8_t mac_addr[6];
    mp_net_if_get_mac(MP_NET_IF_W5500, mac_addr);
    ESP_RETURN_ON_ERROR(esp_eth_ioctl(s_eth, ETH_CMD_S_MAC_ADDR, mac_addr), TAG,
                        "W5500 MAC override failed");

    esp_netif_config_t netif_config = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *netif = esp_netif_new(&netif_config);
    if (!netif) {
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(mp_net_register_netif(MP_NET_IF_W5500, netif), TAG,
                        "failed to register W5500 netif");
    esp_eth_netif_glue_handle_t glue = esp_eth_new_netif_glue(s_eth);
    if (!glue) {
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(esp_netif_attach(netif, glue), TAG,
                        "failed to attach W5500 netif");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
        ETH_EVENT, ESP_EVENT_ANY_ID, &on_eth, NULL, NULL), TAG,
        "Ethernet event registration failed");
    ESP_RETURN_ON_ERROR(mp_net_apply_hostname(MP_NET_IF_W5500, hostname), TAG,
                        "W5500 hostname configuration failed");

#ifdef CONFIG_MICROPOT_W5500_USE_STATIC_IP
    ESP_RETURN_ON_ERROR(mp_net_apply_static_ip(MP_NET_IF_W5500,
                        CONFIG_MICROPOT_W5500_STATIC_IP,
                        CONFIG_MICROPOT_W5500_STATIC_NETMASK,
                        CONFIG_MICROPOT_W5500_STATIC_GW), TAG,
                        "W5500 static IP configuration failed");
#endif

    ESP_RETURN_ON_ERROR(esp_eth_start(s_eth), TAG, "W5500 start failed");
    ESP_LOGI(TAG, "started: SPI host %d, %d MHz, CS=%d INT=%d RST=%d",
             CONFIG_MICROPOT_W5500_SPI_HOST,
             CONFIG_MICROPOT_W5500_SPI_CLOCK_MHZ,
             CONFIG_MICROPOT_W5500_CS_GPIO,
             CONFIG_MICROPOT_W5500_INT_GPIO,
             CONFIG_MICROPOT_W5500_RST_GPIO);
    return ESP_OK;
}

#else

esp_err_t mp_net_w5500_start(const uint8_t mac_oui[3], const char *hostname)
{
    (void)mac_oui;
    (void)hostname;
    return ESP_ERR_NOT_SUPPORTED;
}

#endif
