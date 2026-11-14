#pragma once
#include <stddef.h>
#include <stdint.h>

#define MP_CONSOLE_BUFFER_SIZE 8192
#define MP_CONSOLE_BATCH_SIZE 1024

typedef struct {
    char data[MP_CONSOLE_BUFFER_SIZE];
    size_t head;
    size_t used;
    uint32_t dropped;
    uint32_t partial_since;
} mp_console_buffer_t;

void mp_console_buffer_push(mp_console_buffer_t* buffer, const char* data,
                            size_t length, uint32_t now);
size_t mp_console_buffer_pop(mp_console_buffer_t* buffer, char* out,
                             size_t capacity, uint32_t now, uint32_t* dropped);
