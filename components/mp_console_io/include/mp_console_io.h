#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "mp_console_buffer.h"

esp_err_t mp_console_io_start(void);
void mp_console_io_stop(void);
void mp_console_io_write(const char* data, size_t length);
void mp_console_io_set_quiet(bool quiet);
bool mp_console_io_is_quiet(void);
size_t mp_console_io_read(char* out, size_t capacity, uint32_t* dropped);
