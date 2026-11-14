idf_component_register(
    SRCS "mp_cli.c" "mp_linenoise.c"
    INCLUDE_DIRS "include"
    REQUIRES mp_core mp_cfg mp_log mp_net mp_stack419 console esp_timer heap esp_app_format
    PRIV_REQUIRES mp_console_io esp_stdio esp_driver_uart esp_driver_usb_serial_jtag esp_usb_cdc_rom_console
)
