idf_component_register(
    SRCS "mp_perf.c"
    INCLUDE_DIRS "include"
    REQUIRES mp_core mp_cfg mp_log mp_net mp_stack419 mp_ssh_server esp_timer esp_hw_support heap esp_wifi esp_driver_tsens lwip nvs_flash
)
