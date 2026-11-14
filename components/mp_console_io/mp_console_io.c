#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#include "mp_console_io.h"

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static mp_console_buffer_t s_buffer;
static bool s_active;
static bool s_quiet;
static vprintf_like_t s_previous;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void mp_console_io_write(const char* data, size_t length)
{
    bool passthrough;
    uint32_t now = now_ms();
    portENTER_CRITICAL(&s_lock);
    passthrough = !s_active && !s_quiet;
    if (s_active && !s_quiet) {
        mp_console_buffer_push(&s_buffer, data, length, now);
    }
    portEXIT_CRITICAL(&s_lock);
    if (passthrough)
        fwrite(data, 1, length, stdout);
}

static int capture(const char* format, va_list args)
{
    char text[MP_CONSOLE_BATCH_SIZE];
    int length = vsnprintf(text, sizeof(text), format, args);
    if (length < 0)
        return length;
    if ((size_t)length >= sizeof(text)) {
        memcpy(text + sizeof(text) - 5, "...\n", 4);
        mp_console_io_write(text, sizeof(text) - 1);
    } else {
        mp_console_io_write(text, (size_t)length);
    }
    return length;
}

esp_err_t mp_console_io_start(void)
{
    portENTER_CRITICAL(&s_lock);
    if (s_active) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    memset(&s_buffer, 0, sizeof(s_buffer));
    s_quiet = false;
    s_active = true;
    portEXIT_CRITICAL(&s_lock);
    s_previous = esp_log_set_vprintf(capture);
    return ESP_OK;
}

void mp_console_io_stop(void)
{
    if (s_previous) {
        esp_log_set_vprintf(s_previous);
        s_previous = NULL;
    }
    portENTER_CRITICAL(&s_lock);
    s_active = false;
    s_quiet = false;
    memset(&s_buffer, 0, sizeof(s_buffer));
    portEXIT_CRITICAL(&s_lock);
}

void mp_console_io_set_quiet(bool quiet)
{
    portENTER_CRITICAL(&s_lock);
    s_quiet = quiet;
    memset(&s_buffer, 0, sizeof(s_buffer));
    portEXIT_CRITICAL(&s_lock);
}

bool mp_console_io_is_quiet(void)
{
    portENTER_CRITICAL(&s_lock);
    bool quiet = s_quiet;
    portEXIT_CRITICAL(&s_lock);
    return quiet;
}

size_t mp_console_io_read(char* out, size_t capacity, uint32_t* dropped)
{
    uint32_t now = now_ms();
    portENTER_CRITICAL(&s_lock);
    size_t length =
        mp_console_buffer_pop(&s_buffer, out, capacity, now, dropped);
    portEXIT_CRITICAL(&s_lock);
    return length;
}
