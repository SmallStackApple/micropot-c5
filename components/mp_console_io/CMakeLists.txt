idf_component_register(SRCS "mp_console_io.c" "mp_console_buffer.c"
    INCLUDE_DIRS "include" REQUIRES esp_common
    PRIV_REQUIRES log freertos esp_timer)
