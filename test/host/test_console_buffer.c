#include <stdint.h>
#include <string.h>
#include "mp_console_buffer.h"
#include "test_util.h"

int main(void)
{
    mp_console_buffer_t buffer = {0};
    char output[MP_CONSOLE_BUFFER_SIZE];
    uint32_t dropped;
    mp_console_buffer_push(&buffer, "hello", 5, 0);
    CHECK(mp_console_buffer_pop(&buffer, output, sizeof(output), 99,
                                &dropped) == 0);
    CHECK(mp_console_buffer_pop(&buffer, output, sizeof(output), 100,
                                &dropped) == 5);
    CHECK(memcmp(output, "hello", 5) == 0);
    mp_console_buffer_push(&buffer, "one\ntwo\npart", 12, 101);
    CHECK(mp_console_buffer_pop(&buffer, output, sizeof(output), 101,
                                &dropped) == 8);
    CHECK(memcmp(output, "one\ntwo\n", 8) == 0);
    CHECK(mp_console_buffer_pop(&buffer, output, sizeof(output), 201,
                                &dropped) == 4);
    memset(output, 'x', sizeof(output));
    buffer.head = MP_CONSOLE_BUFFER_SIZE - 3;
    mp_console_buffer_push(&buffer, output, sizeof(output), 300);
    mp_console_buffer_push(&buffer, "lost", 4, 300);
    CHECK(buffer.used == MP_CONSOLE_BUFFER_SIZE);
    CHECK(mp_console_buffer_pop(&buffer, output, 1024, 300, &dropped) == 1024);
    CHECK(dropped == 1);
    for (size_t index = 0; index < 1024; index++)
        CHECK(output[index] == 'x');
    while (buffer.used)
        CHECK(mp_console_buffer_pop(&buffer, output, 1024, 300, &dropped) ==
              1024);
    CHECK(buffer.head == MP_CONSOLE_BUFFER_SIZE - 3);
    buffer.dropped = UINT32_MAX;
    mp_console_buffer_push(&buffer, output, MP_CONSOLE_BUFFER_SIZE + 1, 0);
    CHECK(buffer.dropped == UINT32_MAX);
    buffer = (mp_console_buffer_t){0};
    mp_console_buffer_push(&buffer, "wrap", 4, UINT32_MAX - 49);
    CHECK(mp_console_buffer_pop(&buffer, output, sizeof(output), 50,
                                &dropped) == 4);
    TEST_SUMMARY("console_buffer");
}
