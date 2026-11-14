#include <string.h>

#include "mp_console_buffer.h"

void mp_console_buffer_push(mp_console_buffer_t* buffer, const char* data,
                            size_t length, uint32_t now)
{
    if (length > MP_CONSOLE_BUFFER_SIZE - buffer->used) {
        if (buffer->dropped != UINT32_MAX)
            buffer->dropped++;
        return;
    }
    if (!buffer->used)
        buffer->partial_since = now;
    size_t tail = (buffer->head + buffer->used) % MP_CONSOLE_BUFFER_SIZE;
    size_t first = MP_CONSOLE_BUFFER_SIZE - tail;
    if (first > length)
        first = length;
    memcpy(buffer->data + tail, data, first);
    memcpy(buffer->data, data + first, length - first);
    buffer->used += length;
}

size_t mp_console_buffer_pop(mp_console_buffer_t* buffer, char* out,
                             size_t capacity, uint32_t now, uint32_t* dropped)
{
    size_t available = buffer->used < capacity ? buffer->used : capacity;
    size_t length = 0;
    *dropped = buffer->dropped;
    buffer->dropped = 0;
    for (size_t index = 0; index < available; index++) {
        if (buffer->data[(buffer->head + index) % MP_CONSOLE_BUFFER_SIZE] ==
            '\n')
            length = index + 1;
    }
    if (!length && (available == capacity ||
                    (uint32_t)(now - buffer->partial_since) >= 100)) {
        length = available;
    }
    size_t first = MP_CONSOLE_BUFFER_SIZE - buffer->head;
    if (first > length)
        first = length;
    memcpy(out, buffer->data + buffer->head, first);
    memcpy(out + first, buffer->data, length - first);
    buffer->head = (buffer->head + length) % MP_CONSOLE_BUFFER_SIZE;
    buffer->used -= length;
    if (length)
        buffer->partial_since = now;
    return length;
}
