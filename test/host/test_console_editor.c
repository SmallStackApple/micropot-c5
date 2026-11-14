#define _DEFAULT_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/fcntl.h>
#include <sys/time.h>
#include "mp_console_io.h"
#include "test_util.h"

static FILE* terminal_output;
static const char* input;
static size_t input_position;
static size_t log_at;
static uint32_t ticks;
static mp_console_buffer_t logs;
static size_t cursor_row, cursor_column;
static size_t inspect_at;
static size_t expected_row, expected_column;
static void render(size_t width);

static ssize_t test_read(int fd, void* out, size_t length)
{
    (void)fd;
    (void)length;
    ticks += 10;
    if (input_position == inspect_at) {
        render(20);
        CHECK(cursor_row == expected_row);
        CHECK(cursor_column == expected_column);
        inspect_at = SIZE_MAX;
    }
    if (input_position == log_at) {
        mp_console_buffer_push(&logs, "log arrived\n", 12, ticks);
        log_at = SIZE_MAX;
        ticks += 100;
    }
    if (!input[input_position]) {
        errno = EIO;
        return -1;
    }
    *(char*)out = input[input_position++];
    return 1;
}

static ssize_t test_write(int fd, const void* data, size_t length)
{
    (void)fd;
    return (ssize_t)fwrite(data, 1, length, terminal_output);
}

static int test_fsync(int fd)
{
    (void)fd;
    return 0;
}
static int test_fileno(FILE* stream)
{
    (void)stream;
    return 0;
}
static int test_fcntl(int fd, int command, ...)
{
    (void)fd;
    (void)command;
    return 0;
}
static int test_usleep(unsigned delay)
{
    ticks += delay / 1000;
    return 0;
}
static int test_gettimeofday(struct timeval* time, void* zone)
{
    (void)zone;
    time->tv_sec = ticks / 1000;
    time->tv_usec = (ticks % 1000) * 1000;
    return 0;
}

size_t mp_console_io_read(char* out, size_t capacity, uint32_t* dropped)
{
    return mp_console_buffer_pop(&logs, out, capacity, ticks, dropped);
}

#undef stdout
#define stdout terminal_output
#define printf(...) fprintf(terminal_output, __VA_ARGS__)
#define read test_read
#define write test_write
#define fsync test_fsync
#define fileno test_fileno
#define fcntl test_fcntl
#define usleep test_usleep
#define gettimeofday test_gettimeofday
#include "../../components/mp_cli/mp_linenoise.c"
#undef printf
#undef stdout

static char screen[256][128];

static void render(size_t width)
{
    fflush(terminal_output);
    rewind(terminal_output);
    memset(screen, ' ', sizeof(screen));
    cursor_row = cursor_column = 0;
    bool wrap = false;
    int byte;
    while ((byte = fgetc(terminal_output)) != EOF) {
        if (byte == 27) {
            assert(fgetc(terminal_output) == '[');
            unsigned count = 0;
            int final;
            while ((final = fgetc(terminal_output)) >= '0' && final <= '9')
                count = count * 10 + final - '0';
            if (final == ';') {
                while ((final = fgetc(terminal_output)) != EOF &&
                       final != 'm') {
                }
            }
            if (final == 'A')
                cursor_row = count > cursor_row ? 0 : cursor_row - count;
            if (final == 'C')
                cursor_column += count ? count : 1;
            if (final == 'J') {
                memset(screen[cursor_row] + cursor_column, ' ',
                       128 - cursor_column);
                for (size_t row = cursor_row + 1; row < 256; row++)
                    memset(screen[row], ' ', 128);
            }
            wrap = false;
        } else if (byte == 13) {
            cursor_column = 0;
            wrap = false;
        } else if (byte == 10) {
            cursor_row++;
            cursor_column = 0;
            wrap = false;
        } else if (byte >= 32) {
            if (wrap) {
                cursor_row++;
                cursor_column = 0;
                wrap = false;
            }
            assert(cursor_row < 256 && cursor_column < width);
            screen[cursor_row][cursor_column] = (char)byte;
            if (cursor_column + 1 == width)
                wrap = true;
            else
                cursor_column++;
        }
    }
    fseek(terminal_output, 0, SEEK_END);
}

static void begin(const char* keys, size_t width)
{
    if (terminal_output)
        fclose(terminal_output);
    terminal_output = tmpfile();
    assert(terminal_output);
    input = keys;
    input_position = 0;
    log_at = SIZE_MAX;
    inspect_at = SIZE_MAX;
    ticks += 1000;
    logs = (mp_console_buffer_t){0};
    pending_count = pending_read = 0;
    cached_columns = width;
    mp_linenoiseSetReadFunction(test_read);
    mp_linenoiseSetMaxLineLen(256);
    mp_linenoiseSetMultiLine(1);
    mp_linenoiseSetDumbMode(0);
    mp_linenoiseSetHintsCallback(NULL);
}

static void check_line(const char* keys, const char* expected)
{
    begin(keys, 20);
    char* line = mp_linenoise("micropot> ");
    CHECK(line != NULL);
    if (line) {
        CHECK_STR(line, expected);
        free(line);
    }
}

static char* long_hint(const char* line, int* color, int* bold)
{
    (void)line;
    *color = 90;
    *bold = 0;
    return " a deliberately long hint";
}

int main(void)
{
    for (size_t width = 20; width <= 80; width *= 2) {
        for (size_t length = width - 10; length <= 2 * width - 8; length++) {
            char keys[256];
            memset(keys, 'x', length);
            keys[length] = 0;
            begin(keys, width);
            log_at = length / 2;
            char* line = mp_linenoise("micropot> ");
            CHECK(line == NULL);
            render(width);
            CHECK(memcmp(screen[0], "log arrived", 11) == 0);
            CHECK(memcmp(screen[1], "micropot> ", 10) == 0);
            CHECK(cursor_row == 2 + (length + 10) / width);
            CHECK(cursor_column == 0);
        }
    }
    check_line("abcd\x1b[D\x1b[DX\r", "abXcd");
    check_line("abcd\x1b[H\x1b[3~X\x1b[FY\r", "XbcdY");
    begin("abc\x1b[D\x1b[DX\r", 20);
    log_at = 6;
    char* line = mp_linenoise("micropot> ");
    CHECK_STR(line, "aXbc");
    free(line);
    begin("first\r\nsecond\r", 20);
    line = mp_linenoise("micropot> ");
    CHECK_STR(line, "first");
    free(line);
    line = mp_linenoise("micropot> ");
    CHECK_STR(line, "second");
    free(line);
    mp_linenoiseHistoryAdd("original");
    check_line("draft\x1b[A!\x1b[B\r", "draft");
    check_line("\x1b[A\r", "original");
    begin("\x1b[A!\x03", 20);
    CHECK(mp_linenoise("micropot> ") == NULL);
    CHECK(errno == EAGAIN);
    check_line("\x1b[A\r", "original");
    char overlong[280];
    memset(overlong, 'x', sizeof(overlong));
    memcpy(overlong + 270, "\rok\r", 5);
    begin(overlong, 40);
    CHECK(mp_linenoise("micropot> ") == NULL);
    CHECK(errno == E2BIG);
    line = mp_linenoise("micropot> ");
    CHECK_STR(line, "ok");
    free(line);
    begin("\r", 20);
    memcpy(pending, "ab\x1b[DX", 6);
    pending_count = 6;
    line = mp_linenoise("micropot> ");
    CHECK_STR(line, "aXb");
    free(line);
    begin("abc", 20);
    mp_linenoiseSetHintsCallback(long_hint);
    inspect_at = 3;
    expected_row = 0;
    expected_column = 13;
    CHECK(mp_linenoise("micropot> ") == NULL);
    render(20);
    CHECK(cursor_row == 1);
    CHECK(cursor_column == 0);
    char middle[64];
    memset(middle, 'x', 30);
    strcpy(middle + 30, "\x1b[D\x1b[DXY\r");
    begin(middle, 20);
    log_at = 36;
    inspect_at = 37;
    expected_row = 2;
    expected_column = 19;
    line = mp_linenoise("\x1b[36mmicropot\x1b[0m> ");
    CHECK(line != NULL);
    if (line) {
        CHECK(strlen(line) == 32);
        CHECK(memcmp(line + 28, "XYxx", 4) == 0);
        free(line);
    }
    begin("plain\r", 20);
    mp_linenoiseSetDumbMode(1);
    log_at = 1;
    line = mp_linenoise("micropot> ");
    CHECK_STR(line, "plain");
    free(line);
    render(20);
    CHECK(memcmp(screen[0], "micropot> plain", 14) == 0);
    CHECK(logs.used == 12);
    mp_linenoiseFlushLogs();
    render(20);
    CHECK(memcmp(screen[1], "log arrived", 11) == 0);
    mp_linenoiseHistoryFree();
    fclose(terminal_output);
    TEST_SUMMARY("console_editor");
}
