/* mp_linenoise.c -- guerrilla line editing library against the idea that a
 * line editing lib needs to be 20,000 lines of C code.
 *
 * You can find the latest source code at:
 *
 *   http://github.com/antirez/linenoise
 *
 * Does a number of crazy assumptions that happen to be true in 99.9999% of
 * the 2010 UNIX computers around.
 *
 * ------------------------------------------------------------------------
 *
 * Copyright (c) 2010-2016, Salvatore Sanfilippo <antirez at gmail dot com>
 * Copyright (c) 2010-2013, Pieter Noordhuis <pcnoordhuis at gmail dot com>
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *  *  Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *
 *  *  Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in the
 *     documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * ------------------------------------------------------------------------
 *
 * References:
 * - http://invisible-island.net/xterm/ctlseqs/ctlseqs.html
 * - http://www.3waylabs.com/nw/WWW/products/wizcon/vt220.html
 *
 * Todo list:
 * - Filter bogus Ctrl+<char> combinations.
 * - Win32 support
 *
 * Bloat:
 * - History search like Ctrl+r in readline?
 *
 * List of escape sequences used by this program, we do everything just
 * with three sequences. In order to be so cheap we may have some
 * flickering effect with some slow terminal, but the lesser sequences
 * the more compatible.
 *
 * EL (Erase Line)
 *    Sequence: ESC [ n K
 *    Effect: if n is 0 or missing, clear from cursor to end of line
 *    Effect: if n is 1, clear from beginning of line to cursor
 *    Effect: if n is 2, clear entire line
 *
 * CUF (CUrsor Forward)
 *    Sequence: ESC [ n C
 *    Effect: moves cursor forward n chars
 *
 * CUB (CUrsor Backward)
 *    Sequence: ESC [ n D
 *    Effect: moves cursor backward n chars
 *
 * The following is used to get the terminal width if getting
 * the width with the TIOCGWINSZ ioctl fails
 *
 * DSR (Device Status Report)
 *    Sequence: ESC [ 6 n
 *    Effect: reports the current cusor position as ESC [ n ; m R
 *            where n is the row and m is the column
 *
 * When multi line mode is enabled, we also use an additional escape
 * sequence. However multi line editing is disabled by default.
 *
 * CUU (Cursor Up)
 *    Sequence: ESC [ n A
 *    Effect: moves cursor up of n chars.
 *
 * CUD (Cursor Down)
 *    Sequence: ESC [ n B
 *    Effect: moves cursor down of n chars.
 *
 * When mp_linenoiseClearScreen() is called, two additional escape sequences
 * are used in order to clear the screen and position the cursor at home
 * position.
 *
 * CUP (Cursor position)
 *    Sequence: ESC [ H
 *    Effect: moves the cursor to upper left corner
 *
 * ED (Erase display)
 *    Sequence: ESC [ 2 J
 *    Effect: clear the whole screen
 *
 */

#include <unistd.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include "sdkconfig.h"
#if !CONFIG_IDF_TARGET_LINUX
// On Linux, we don't need __fbufsize (see comments below), and
// __fbufsize not available on MacOS (which is also considered "Linux" target)
#include <stdio_ext.h> // for __fbufsize
#endif                 // !CONFIG_IDF_TARGET_LINUX
#include <stddef.h>
#include <errno.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/fcntl.h>
#include <sys/time.h>
#include <sys/param.h>
#include <assert.h>
#include "mp_linenoise.h"
#include "mp_console_io.h"
#if !CONFIG_IDF_TARGET_LINUX
#if CONFIG_LIBC_PICOLIBC
#include <stdio-bufio.h>
#endif
#endif // !CONFIG_IDF_TARGET_LINUX

#if CONFIG_LIBC_PICOLIBC && !CONFIG_LIBC_PICOLIBC_NEWLIB_COMPATIBILITY
__thread FILE* mp_linenoise_stdin;
__thread FILE* mp_linenoise_stdout;
#endif

#define LINENOISE_DEFAULT_HISTORY_MAX_LEN 100
#define LINENOISE_DEFAULT_MAX_LINE 4096
#define LINENOISE_MINIMAL_MAX_LINE 64
#define LINENOISE_COMMAND_MAX_LEN 32
#define LINENOISE_PASTE_KEY_DELAY                                              \
    30 /* Delay, in milliseconds, between two characters being pasted from     \
          clipboard */
#define LINENOISE_DEFAULT_COLS                                                 \
    80 /* Minimum sensible terminal width; used as fallback */

static mp_linenoiseCompletionCallback* completionCallback = NULL;
static mp_linenoiseHintsCallback* hintsCallback = NULL;
static mp_linenoiseFreeHintsCallback* freeHintsCallback = NULL;

static size_t max_cmdline_length = LINENOISE_DEFAULT_MAX_LINE;
static int mlmode = 0; /* Multi line mode. Default is single line. */
static int dumbmode =
    0; /* Dumb mode where line editing is disabled. Off by default */
static int history_max_len = LINENOISE_DEFAULT_HISTORY_MAX_LEN;
static int history_len = 0;
static char** history = NULL;
static bool allow_empty = true;

/* The mp_linenoiseState structure represents the state during line editing.
 * We pass this state to functions implementing specific editing
 * functionalities. */
struct mp_linenoiseState {
    char* buf;          /* Edited line buffer. */
    size_t buflen;      /* Edited line buffer size. */
    const char* prompt; /* Prompt to display. */
    size_t plen;        /* Prompt length. */
    size_t pos;         /* Current cursor position. */
    size_t oldpos;      /* Previous refresh cursor position. */
    size_t len;         /* Current edited line length. */
    size_t cols;        /* Number of columns in terminal. */
    size_t maxrows;     /* Maximum num of rows used so far (multiline mode) */
    bool hint_visible;
    int history_index; /* The history index we are currently editing. */
};

enum KEY_ACTION {
    KEY_NULL = 0,   /* NULL */
    CTRL_A = 1,     /* Ctrl+a */
    CTRL_B = 2,     /* Ctrl-b */
    CTRL_C = 3,     /* Ctrl-c */
    CTRL_D = 4,     /* Ctrl-d */
    CTRL_E = 5,     /* Ctrl-e */
    CTRL_F = 6,     /* Ctrl-f */
    CTRL_H = 8,     /* Ctrl-h */
    TAB = 9,        /* Tab */
    CTRL_K = 11,    /* Ctrl+k */
    CTRL_L = 12,    /* Ctrl+l */
    ENTER = 10,     /* Enter */
    CTRL_N = 14,    /* Ctrl-n */
    CTRL_P = 16,    /* Ctrl-p */
    CTRL_T = 20,    /* Ctrl-t */
    CTRL_U = 21,    /* Ctrl+u */
    CTRL_W = 23,    /* Ctrl+w */
    ESC = 27,       /* Escape */
    UNIT_SEP = 31,  /* ctrl-_ */
    BACKSPACE = 127 /* Backspace */
};

int mp_linenoiseHistoryAdd(const char* line);
static void refreshLine(struct mp_linenoiseState* l);
static struct mp_linenoiseState* active_line;
static size_t cached_columns = 80;
static bool probe_ok;
static bool overflow;
static char draft[256];
static char pending[256];
static size_t pending_count;
static size_t pending_read;
static void pumpLogs(bool force);
static ssize_t readKey(int fd, void* out, size_t size);
static ssize_t readTimed(int fd, void* out, unsigned timeout_ms);
static ssize_t readInput(int fd, void* out, unsigned timeout_ms);
static uint32_t getMillis(void);

/* Debugging macro. */
#if 0
FILE *lndebug_fp = NULL;
#define lndebug(...)                                                           \
    do {                                                                       \
        if (lndebug_fp == NULL) {                                              \
            lndebug_fp = fopen("/tmp/lndebug.txt", "a");                       \
            fprintf(                                                           \
                lndebug_fp,                                                    \
                "[%d %d %d] p: %d, rows: %d, rpos: %d, max: %d, oldmax: %d\n", \
                (int)l->len, (int)l->pos, (int)l->oldpos, plen, rows, rpos,    \
                (int)l->maxrows, old_rows);                                    \
        }                                                                      \
        fprintf(lndebug_fp, ", " __VA_ARGS__);                                 \
        fflush(lndebug_fp);                                                    \
    } while (0)
#else
#define lndebug(fmt, ...)
#endif

/* ======================= Low level terminal handling ====================== */

/* Set if to use or not the multi line mode. */
void mp_linenoiseSetMultiLine(int ml)
{
    mlmode = ml;
}

/* Set if terminal does not recognize escape sequences */
void mp_linenoiseSetDumbMode(int set)
{
    dumbmode = set;
}

/* Returns whether the current mode is dumbmode or not. */
bool mp_linenoiseIsDumbMode(void)
{
    return dumbmode;
}

static void flushWrite(void)
{
// On Linux, we set stdout to unbuffered mode to facilitate interaction with
// tools. Performance on Linux is not considered as critical as on chip targets.
// Additionally, MacOS does not have __fbufsize.
#if !CONFIG_IDF_TARGET_LINUX
#if CONFIG_LIBC_PICOLIBC
    if (((struct __file_bufio*)(stdout))->len > 0)
#else  // CONFIG_LIBC_PICOLIBC
    if (__fbufsize(stdout) > 0)
#endif // CONFIG_LIBC_PICOLIBC
    {
        fflush(stdout);
    }
#endif // !CONFIG_IDF_TARGET_LINUX
    fsync(fileno(stdout));
}

static mp_linenoise_read_bytes_fn read_func = read;
void mp_linenoiseSetReadFunction(mp_linenoise_read_bytes_fn read_fn)
{
    read_func = read_fn;
}

__attribute__((weak)) void mp_linenoiseSetReadCharacteristics(void)
{
    /* By default mp_linenoise uses blocking reads */
    int stdin_fileno = fileno(stdin);
    int flags = fcntl(stdin_fileno, F_GETFL);
    flags &= ~O_NONBLOCK;
    (void)fcntl(stdin_fileno, F_SETFL, flags);

    mp_linenoiseSetReadFunction(read);
}

/* Use the ESC [6n escape sequence to query the horizontal cursor position
 * and return it. On error -1 is returned, on success the position of the
 * cursor. */
static int getCursorPosition(void)
{
    char response[32];
    size_t used = 0;
    int rows = 0, columns = 0;
    uint32_t start = getMillis();
    fputs("\x1b[6n", stdout);
    flushWrite();
    while ((uint32_t)(getMillis() - start) < 250) {
        char byte;
        if (readTimed(fileno(stdin), &byte, 10) != 1)
            continue;
        if (!used && byte != 27) {
            if (pending_count < sizeof(pending))
                pending[pending_count++] = byte;
            continue;
        }
        response[used++] = byte;
        if (byte == 'R' || used == sizeof(response) - 1) {
            response[used] = 0;
            if (sscanf(response, "\x1b[%d;%dR", &rows, &columns) == 2 &&
                columns > 0 && columns <= 1000)
                return columns;
            break;
        }
    }
    for (size_t index = 0; index < used && pending_count < sizeof(pending);
         index++)
        pending[pending_count++] = response[index];
    return -1;
}

static int getColumns(void)
{
    fputs("\r\x1b[999C", stdout);
    int columns = getCursorPosition();
    fputs("\r", stdout);
    flushWrite();
    probe_ok = columns >= 20;
    if (probe_ok)
        cached_columns = (size_t)columns;
    return (int)cached_columns;
}

/* Clear the screen. Used to handle ctrl+l */
void mp_linenoiseClearScreen(void)
{
    fprintf(stdout, "\x1b[H\x1b[2J");
    flushWrite();
}

/* Beep, used for completion when there is nothing to complete or when all
 * the choices were already shown. */
static void mp_linenoiseBeep(void)
{
    fprintf(stdout, "\x7");
    flushWrite();
}

/* ============================== Completion ================================ */

/* Free a list of completion option populated by mp_linenoiseAddCompletion(). */
static void freeCompletions(mp_linenoiseCompletions* lc)
{
    size_t i;
    for (i = 0; i < lc->len; i++)
        free(lc->cvec[i]);
    if (lc->cvec != NULL)
        free(lc->cvec);
}

/* This is an helper function for mp_linenoiseEdit() and is called when the
 * user types the <tab> key in order to complete the string currently in the
 * input.
 *
 * The state of the editing is encapsulated into the pointed mp_linenoiseState
 * structure as described in the structure definition. */
static void eraseLine(struct mp_linenoiseState* line)
{
    size_t row = (line->plen + line->oldpos) / line->cols;
    if (row)
        fprintf(stdout, "\x1b[%uA", (unsigned)row);
    fputs("\r\x1b[J", stdout);
    line->maxrows = 0;
    line->oldpos = 0;
}

static int completeLine(struct mp_linenoiseState* line)
{
    if (line->pos != line->len)
        return 0;
    mp_linenoiseCompletions choices = {0, NULL};
    completionCallback(line->buf, &choices);
    if (!choices.len) {
        mp_linenoiseBeep();
        return 0;
    }
    size_t common = strlen(choices.cvec[0]);
    for (size_t index = 1; index < choices.len; index++) {
        size_t offset = 0;
        while (offset < common &&
               choices.cvec[0][offset] == choices.cvec[index][offset])
            offset++;
        common = offset;
    }
    if (common > line->len && common <= line->buflen) {
        memcpy(line->buf, choices.cvec[0], common);
        line->buf[common] = 0;
        line->len = line->pos = common;
        refreshLine(line);
    } else if (choices.len > 1) {
        eraseLine(line);
        for (size_t index = 0; index < choices.len; index++)
            printf("  %s\n", choices.cvec[index]);
        refreshLine(line);
    }
    freeCompletions(&choices);
    return 0;
}

/* Register a callback function to be called for tab-completion. */
void mp_linenoiseSetCompletionCallback(mp_linenoiseCompletionCallback* fn)
{
    completionCallback = fn;
}

/* Register a hits function to be called to show hits to the user at the
 * right of the prompt. */
void mp_linenoiseSetHintsCallback(mp_linenoiseHintsCallback* fn)
{
    hintsCallback = fn;
}

/* Register a function to free the hints returned by the hints callback
 * registered with mp_linenoiseSetHintsCallback(). */
void mp_linenoiseSetFreeHintsCallback(mp_linenoiseFreeHintsCallback* fn)
{
    freeHintsCallback = fn;
}

/* This function is used by the callback function registered by the user
 * in order to add completion options given the input string when the
 * user typed <tab>. See the example.c source code for a very easy to
 * understand example. */
void mp_linenoiseAddCompletion(mp_linenoiseCompletions* lc, const char* str)
{
    size_t len = strlen(str);
    char *copy, **cvec;

    copy = malloc(len + 1);
    if (copy == NULL)
        return;
    memcpy(copy, str, len + 1);
    cvec = realloc(lc->cvec, sizeof(char*) * (lc->len + 1));
    if (cvec == NULL) {
        free(copy);
        return;
    }
    lc->cvec = cvec;
    lc->cvec[lc->len++] = copy;
}

/* =========================== Line editing ================================= */

/* We define a very simple "append buffer" structure, that is an heap
 * allocated string where we can append to. This is useful in order to
 * write all the escape sequences in a buffer and flush them to the standard
 * output in a single call, to avoid flickering effects. */
struct abuf {
    char* b;
    int len;
};

static void abInit(struct abuf* ab)
{
    ab->b = NULL;
    ab->len = 0;
}

static void abAppend(struct abuf* ab, const char* s, int len)
{
    char* new = realloc(ab->b, ab->len + len);

    if (new == NULL)
        return;
    memcpy(new + ab->len, s, len);
    ab->b = new;
    ab->len += len;
}

static void abFree(struct abuf* ab)
{
    free(ab->b);
}

/* Helper of refreshSingleLine() and refreshMultiLine() to show hints
 * to the right of the prompt. */
static void refreshShowHints(struct abuf* ab, struct mp_linenoiseState* l,
                             int plen)
{
    char seq[64];
    l->hint_visible = false;
    if (hintsCallback && plen + l->len < l->cols) {
        int color = -1, bold = 0;
        char* hint = hintsCallback(l->buf, &color, &bold);
        if (hint) {
            l->hint_visible = true;
            int hintlen = strlen(hint);
            int hintmaxlen = l->cols - (plen + l->len) - 1;
            if (hintlen > hintmaxlen)
                hintlen = hintmaxlen;
            if (bold == 1 && color == -1)
                color = 37;
            if (color != -1 || bold != 0) {
                snprintf(seq, 64, "\033[%d;%d;49m", bold, color);
                abAppend(ab, seq, strlen(seq));
            }
            abAppend(ab, hint, hintlen);
            if (color != -1 || bold != 0)
                abAppend(ab, "\033[0m", 4);
            /* Call the function to free the hint returned. */
            if (freeHintsCallback)
                freeHintsCallback(hint);
        }
    }
}

/* Single line low level line refresh.
 *
 * Rewrite the currently edited line accordingly to the buffer content,
 * cursor position, and number of columns of the terminal. */
static void refreshSingleLine(struct mp_linenoiseState* l)
{
    if (l->cols < 20) {
        l->cols = 20;
    }
    char seq[64];
    size_t plen = l->plen;
    int fd = fileno(stdout);
    char* buf = l->buf;
    size_t len = l->len;
    size_t pos = l->pos;
    struct abuf ab;

    while ((plen + pos) >= l->cols) {
        buf++;
        len--;
        pos--;
    }
    while (plen + len > l->cols) {
        len--;
    }

    abInit(&ab);
    /* Cursor to left edge */
    snprintf(seq, 64, "\r");
    abAppend(&ab, seq, strlen(seq));
    /* Write the prompt and the current buffer content */
    abAppend(&ab, l->prompt, strlen(l->prompt));
    abAppend(&ab, buf, len);
    /* Show hits if any. */
    refreshShowHints(&ab, l, plen);
    /* Erase to right */
    snprintf(seq, 64, "\x1b[0K");
    abAppend(&ab, seq, strlen(seq));
    /* Move cursor to original position. */
    snprintf(seq, 64, "\r\x1b[%dC", (int)(pos + plen));
    abAppend(&ab, seq, strlen(seq));
    if (write(fd, ab.b, ab.len) == -1) {
    } /* Can't recover from write error. */
    flushWrite();
    abFree(&ab);
}

/* Multi line low level line refresh.
 *
 * Rewrite the currently edited line accordingly to the buffer content,
 * cursor position, and number of columns of the terminal. */
static void refreshMultiLine(struct mp_linenoiseState* line)
{
    char seq[64];
    struct abuf output;
    abInit(&output);
    size_t old_row =
        line->maxrows ? (line->plen + line->oldpos) / line->cols : 0;
    if (old_row) {
        snprintf(seq, sizeof(seq), "\x1b[%uA", (unsigned)old_row);
        abAppend(&output, seq, strlen(seq));
    }
    abAppend(&output, "\r\x1b[J", 4);
    abAppend(&output, line->prompt, strlen(line->prompt));
    abAppend(&output, line->buf, line->len);
    refreshShowHints(&output, line, line->plen);
    size_t end_row = (line->plen + line->len) / line->cols;
    if ((line->plen + line->len) % line->cols == 0)
        abAppend(&output, "\r\n", 2);
    size_t cursor_row = (line->plen + line->pos) / line->cols;
    if (end_row > cursor_row) {
        snprintf(seq, sizeof(seq), "\x1b[%uA",
                 (unsigned)(end_row - cursor_row));
        abAppend(&output, seq, strlen(seq));
    }
    abAppend(&output, "\r", 1);
    size_t column = (line->plen + line->pos) % line->cols;
    if (column) {
        snprintf(seq, sizeof(seq), "\x1b[%uC", (unsigned)column);
        abAppend(&output, seq, strlen(seq));
    }
    line->oldpos = line->pos;
    line->maxrows = end_row + 1;
    if (write(fileno(stdout), output.b, output.len) == -1) {
    }
    flushWrite();
    abFree(&output);
}

/* Calls the two low level functions refreshSingleLine() or
 * refreshMultiLine() according to the selected mode. */
static void refreshLine(struct mp_linenoiseState* l)
{
    if (mlmode)
        refreshMultiLine(l);
    else
        refreshSingleLine(l);
}

/* Insert the character 'c' at cursor current position.
 *
 * On error writing to the terminal -1 is returned, otherwise 0. */
int mp_linenoiseEditInsert(struct mp_linenoiseState* l, char c)
{
    int fd = fileno(stdout);
    if (l->len < l->buflen) {
        if (l->len == l->pos) {
            l->buf[l->pos] = c;
            l->pos++;
            l->len++;
            l->buf[l->len] = '\0';
            int color = -1, bold = 0;
            char* hint =
                hintsCallback ? hintsCallback(l->buf, &color, &bold) : NULL;
            bool has_hint = hint != NULL;
            if (hint && freeHintsCallback)
                freeHintsCallback(hint);
            if (!l->hint_visible && !has_hint &&
                (l->plen + l->len) % l->cols != 0) {
                /* Avoid a full update of the line in the
                 * trivial case. */
                if (write(fd, &c, 1) == -1) {
                    return -1;
                }
                flushWrite();
                l->oldpos = l->pos;
                l->maxrows = (l->plen + l->len) / l->cols + 1;
            } else {
                refreshLine(l);
            }
        } else {
            memmove(l->buf + l->pos + 1, l->buf + l->pos, l->len - l->pos);
            l->buf[l->pos] = c;
            l->len++;
            l->pos++;
            l->buf[l->len] = '\0';
            refreshLine(l);
        }
    }
    return 0;
}

int mp_linenoiseInsertPastedChar(struct mp_linenoiseState* l, char c)
{
    int fd = fileno(stdout);
    if (l->len < l->buflen && l->len == l->pos) {
        l->buf[l->pos] = c;
        l->pos++;
        l->len++;
        l->buf[l->len] = '\0';
        if (write(fd, &c, 1) == -1) {
            return -1;
        }
        flushWrite();
    }
    return 0;
}

/* Move cursor on the left. */
void mp_linenoiseEditMoveLeft(struct mp_linenoiseState* l)
{
    if (l->pos > 0) {
        l->pos--;
        refreshLine(l);
    }
}

/* Move cursor on the right. */
void mp_linenoiseEditMoveRight(struct mp_linenoiseState* l)
{
    if (l->pos != l->len) {
        l->pos++;
        refreshLine(l);
    }
}

/* Move cursor to the start of the line. */
void mp_linenoiseEditMoveHome(struct mp_linenoiseState* l)
{
    if (l->pos != 0) {
        l->pos = 0;
        refreshLine(l);
    }
}

/* Move cursor to the end of the line. */
void mp_linenoiseEditMoveEnd(struct mp_linenoiseState* l)
{
    if (l->pos != l->len) {
        l->pos = l->len;
        refreshLine(l);
    }
}

/* Substitute the currently edited line with the next or previous history
 * entry as specified by 'dir'. */
#define MP_LINENOISE_HISTORY_NEXT 0
#define MP_LINENOISE_HISTORY_PREV 1
void mp_linenoiseEditHistoryNext(struct mp_linenoiseState* line, int direction)
{
    if (!history_len)
        return;
    if (!line->history_index)
        snprintf(draft, sizeof(draft), "%s", line->buf);
    int next =
        line->history_index + (direction == MP_LINENOISE_HISTORY_PREV ? 1 : -1);
    if (next < 0 || next > history_len)
        return;
    line->history_index = next;
    snprintf(line->buf, line->buflen + 1, "%s",
             next ? history[history_len - next] : draft);
    line->len = line->pos = strlen(line->buf);
    refreshLine(line);
}

/* Delete the character at the right of the cursor without altering the cursor
 * position. Basically this is what happens with the "Delete" keyboard key. */
void mp_linenoiseEditDelete(struct mp_linenoiseState* l)
{
    if (l->len > 0 && l->pos < l->len) {
        memmove(l->buf + l->pos, l->buf + l->pos + 1, l->len - l->pos - 1);
        l->len--;
        l->buf[l->len] = '\0';
        refreshLine(l);
    }
}

/* Backspace implementation. */
void mp_linenoiseEditBackspace(struct mp_linenoiseState* l)
{
    if (l->pos > 0 && l->len > 0) {
        memmove(l->buf + l->pos - 1, l->buf + l->pos, l->len - l->pos);
        l->pos--;
        l->len--;
        l->buf[l->len] = '\0';
        refreshLine(l);
    }
}

/* Delete the previous word, maintaining the cursor at the start of the
 * current word. */
void mp_linenoiseEditDeletePrevWord(struct mp_linenoiseState* l)
{
    size_t old_pos = l->pos;
    size_t diff;

    while (l->pos > 0 && l->buf[l->pos - 1] == ' ')
        l->pos--;
    while (l->pos > 0 && l->buf[l->pos - 1] != ' ')
        l->pos--;
    diff = old_pos - l->pos;
    memmove(l->buf + l->pos, l->buf + old_pos, l->len - old_pos + 1);
    l->len -= diff;
    refreshLine(l);
}

static uint32_t getMillis(void)
{
    struct timeval tv = {0};
    gettimeofday(&tv, NULL);
    return tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static inline size_t prompt_len_ignore_escape_seq(const char* prompt)
{
    size_t plen = 0;
    bool in_escape_sequence = false;

    for (; *prompt != '\0'; ++prompt) {
        if (*prompt == '\033') {
            in_escape_sequence = true;
        } else if (in_escape_sequence && *prompt == 'm') {
            in_escape_sequence = false;
        } else if (!in_escape_sequence) {
            ++plen;
        }
    }

    return plen;
}

/* This function is the core of the line editing capability of mp_linenoise.
 * It expects 'fd' to be already in "raw mode" so that every key pressed
 * will be returned ASAP to read().
 *
 * The resulting string is put into 'buf' when the user type enter, or
 * when ctrl+d is typed.
 *
 * The function returns the length of the current buffer. */
static int mp_linenoiseEdit(char* buf, size_t buflen, const char* prompt)
{
    static struct mp_linenoiseState l;
    int out_fd = fileno(stdout);
    int in_fd = fileno(stdin);

    /* Populate the mp_linenoise state that we pass to functions implementing
     * specific editing functionalities. */
    l.buf = buf;
    l.buflen = buflen;
    l.prompt = prompt;
    l.plen = strlen(prompt);
    l.oldpos = l.pos = 0;
    l.len = 0;
    l.cols = cached_columns;
    if (l.cols < 20) {
        l.cols = 20;
    }
    l.maxrows = 0;
    l.hint_visible = false;
    l.history_index = 0;
    overflow = false;
    memset(draft, 0, sizeof(draft));

    /* Buffer starts empty. */
    l.buf[0] = '\0';
    l.buflen--; /* Make sure there is always space for the nulterm */

    /* The latest history entry is always our current buffer, that
     * initially is just an empty string. */
    active_line = &l;

    if (write(out_fd, prompt, l.plen) == -1) {
        return -1;
    }
    flushWrite();

    /* If the prompt has been registered with ANSI escape sequences
     * for terminal colors then we remove them from the prompt length
     * calculation. */
    l.plen = prompt_len_ignore_escape_seq(prompt);

    while (1) {
        char c;

        int nread = readKey(in_fd, &c, 1);
        if (nread != 1)
            return -1;
        if (overflow && c != 10 && c != 13 && c != CTRL_C)
            continue;

        /* Only autocomplete when the callback is set. It returns < 0 when
         * there was an error reading from fd. Otherwise it will return the
         * character that should be handled next. */
        if (c == 9 && completionCallback != NULL) {
            int c2 = completeLine(&l);
            /* Return on errors */
            if (c2 < 0)
                return l.len;
            /* Read next character when 0 */
            if (c2 == 0)
                continue;
            c = c2;
        }

        switch (c) {
        case 13:
        case ENTER: /* enter */
            if (overflow) {
                errno = E2BIG;
                return -1;
            }
            if (mlmode)
                mp_linenoiseEditMoveEnd(&l);
            if (hintsCallback) {
                /* Force a refresh without hints to leave the previous
                 * line as the user typed it after a newline. */
                mp_linenoiseHintsCallback* hc = hintsCallback;
                hintsCallback = NULL;
                refreshLine(&l);
                hintsCallback = hc;
            }
            return (int)l.len;
        case CTRL_C: /* ctrl-c */
            errno = EAGAIN;
            return -1;
        case BACKSPACE: /* backspace */
        case CTRL_H:    /* ctrl-h */
            mp_linenoiseEditBackspace(&l);
            break;
        case CTRL_D: /* ctrl-d, remove char at right of cursor, or if the
                        line is empty, act as end-of-file. */
            if (l.len > 0) {
                mp_linenoiseEditDelete(&l);
            } else {

                return -1;
            }
            break;
        case CTRL_T: /* ctrl-t, swaps current character with previous. */
            if (l.pos > 0 && l.pos < l.len) {
                int aux = buf[l.pos - 1];
                buf[l.pos - 1] = buf[l.pos];
                buf[l.pos] = aux;
                if (l.pos != l.len - 1)
                    l.pos++;
                refreshLine(&l);
            }
            break;
        case CTRL_B: /* ctrl-b */
            mp_linenoiseEditMoveLeft(&l);
            break;
        case CTRL_F: /* ctrl-f */
            mp_linenoiseEditMoveRight(&l);
            break;
        case CTRL_P: /* ctrl-p */
            mp_linenoiseEditHistoryNext(&l, MP_LINENOISE_HISTORY_PREV);
            break;
        case CTRL_N: /* ctrl-n */
            mp_linenoiseEditHistoryNext(&l, MP_LINENOISE_HISTORY_NEXT);
            break;
        case CTRL_U: /* Ctrl+u, delete the whole line. */
            buf[0] = '\0';
            l.pos = l.len = 0;
            refreshLine(&l);
            break;
        case CTRL_K: /* Ctrl+k, delete from current to end of line. */
            buf[l.pos] = '\0';
            l.len = l.pos;
            refreshLine(&l);
            break;
        case CTRL_A: /* Ctrl+a, go to the start of the line */
            mp_linenoiseEditMoveHome(&l);
            break;
        case CTRL_E: /* ctrl+e, go to the end of the line */
            mp_linenoiseEditMoveEnd(&l);
            break;
        case CTRL_L: /* ctrl+l, clear screen */
            mp_linenoiseClearScreen();
            l.cols = getColumns();
            l.maxrows = l.oldpos = 0;
            refreshLine(&l);
            break;
        case CTRL_W: /* ctrl+w, delete previous word */
            mp_linenoiseEditDeletePrevWord(&l);
            break;
        case ESC: {
            char prefix, sequence[32];
            if (readInput(in_fd, &prefix, 150) != 1 ||
                (prefix != '[' && prefix != 'O'))
                break;
            size_t used = 0;
            char final = 0;
            while (readInput(in_fd, &final, 150) == 1) {
                if ((unsigned char) final >= 64 && (unsigned char) final <= 126)
                    break;
                if (used + 1 < sizeof(sequence))
                    sequence[used++] = final;
            }
            sequence[used] = 0;
            switch (final) {
            case 'A':
                mp_linenoiseEditHistoryNext(&l, MP_LINENOISE_HISTORY_PREV);
                break;
            case 'B':
                mp_linenoiseEditHistoryNext(&l, MP_LINENOISE_HISTORY_NEXT);
                break;
            case 'C':
                mp_linenoiseEditMoveRight(&l);
                break;
            case 'D':
                mp_linenoiseEditMoveLeft(&l);
                break;
            case 'H':
                mp_linenoiseEditMoveHome(&l);
                break;
            case 'F':
                mp_linenoiseEditMoveEnd(&l);
                break;
            case '~':
                if (!strcmp(sequence, "3"))
                    mp_linenoiseEditDelete(&l);
                else if (!strcmp(sequence, "1") || !strcmp(sequence, "7"))
                    mp_linenoiseEditMoveHome(&l);
                else if (!strcmp(sequence, "4") || !strcmp(sequence, "8"))
                    mp_linenoiseEditMoveEnd(&l);
                break;
            default:
                break;
            }
            break;
        }
        default:
            if ((unsigned char)c < 32)
                break;
            if (l.len == l.buflen) {
                overflow = true;
                break;
            }
            if (mp_linenoiseEditInsert(&l, c))
                return -1;
            break;
        }
        flushWrite();
    }
    return l.len;
}

void mp_linenoiseAllowEmpty(bool val)
{
    allow_empty = val;
}

int mp_linenoiseProbe(void)
{
    getColumns();
    return probe_ok ? 0 : -1;
}

static int mp_linenoiseRaw(char* buf, size_t buflen, const char* prompt)
{
    int count;

    if (buflen == 0) {
        errno = EINVAL;
        return -1;
    }

    count = mp_linenoiseEdit(buf, buflen, prompt);
    if (active_line)
        mp_linenoiseEditMoveEnd(active_line);
    active_line = NULL;
    memset(draft, 0, sizeof(draft));
    fputc('\n', stdout);
    flushWrite();
    return count;
}

static int mp_linenoiseDumb(char* buf, size_t capacity, const char* prompt)
{
    fputs(prompt, stdout);
    flushWrite();
    size_t count = 0;
    bool full = false;
    char byte;
    for (;;) {
        if (readKey(fileno(stdin), &byte, 1) != 1)
            return -1;
        if (byte == 10 || byte == 13 || byte == CTRL_C) {
            fputc(10, stdout);
            flushWrite();
            if (full || byte == CTRL_C) {
                errno = full ? E2BIG : EAGAIN;
                return -1;
            }
            buf[count] = 0;
            return (int)count;
        }
        if (full)
            continue;
        if (byte == BACKSPACE || byte == CTRL_H) {
            if (count) {
                count--;
                fputs("\b \b", stdout);
            }
        } else if (byte == ESC) {
            char escape;
            if (readInput(fileno(stdin), &escape, 150) == 1 &&
                (escape == '[' || escape == 'O')) {
                while (readInput(fileno(stdin), &escape, 150) == 1 &&
                       !(escape >= 64 && escape <= 126)) {
                }
            }
        } else if ((unsigned char)byte >= 32) {
            if (count + 1 == capacity)
                full = true;
            else {
                buf[count++] = byte;
                fputc(byte, stdout);
            }
        }
        flushWrite();
    }
}

static void sanitize(char* src)
{
    char* dst = src;
    for (int c = *src; c != 0; src++, c = *src) {
        if (isprint((unsigned char)c)) {
            *dst = c;
            ++dst;
        }
    }
    *dst = 0;
}

/* The high level function that is the main API of the mp_linenoise library. */
char* mp_linenoise(const char* prompt)
{
    char* buf = calloc(1, max_cmdline_length);
    int count = 0;
    if (buf == NULL) {
        return NULL;
    }
    if (!dumbmode) {
        count = mp_linenoiseRaw(buf, max_cmdline_length, prompt);
    } else {
        count = mp_linenoiseDumb(buf, max_cmdline_length, prompt);
    }
    if (count > 0) {
        sanitize(buf);
        count = strlen(buf);
    } else if (count == 0 && allow_empty) {
        /* will return an empty (0-length) string */
    } else {
        memset(buf, 0, max_cmdline_length);
        free(buf);
        return NULL;
    }
    return buf;
}

/* This is just a wrapper the user may want to call in order to make sure
 * the mp_linenoise returned buffer is freed with the same allocator it was
 * created with. Useful when the main program is using an alternative
 * allocator. */
void mp_linenoiseFree(void* ptr)
{
    free(ptr);
}

/* ================================ History ================================= */

void mp_linenoiseHistoryFree(void)
{
    if (history) {
        for (int j = 0; j < history_len; j++) {
            free(history[j]);
        }
        free(history);
    }
    history = NULL;
    history_len = 0;
}

/* This is the API call to add a new entry in the mp_linenoise history.
 * It uses a fixed array of char pointers that are shifted (memmoved)
 * when the history max length is reached in order to remove the older
 * entry and make room for the new one, so it is not exactly suitable for huge
 * histories, but will work well for a few hundred of entries.
 *
 * Using a circular buffer is smarter, but a bit more complex to handle. */
int mp_linenoiseHistoryAdd(const char* line)
{
    char* linecopy;

    if (history_max_len == 0)
        return 0;

    /* Initialization on first call. */
    if (history == NULL) {
        history = malloc(sizeof(char*) * history_max_len);
        if (history == NULL)
            return 0;
        memset(history, 0, (sizeof(char*) * history_max_len));
    }

    /* Don't add duplicated lines. */
    if (history_len && !strcmp(history[history_len - 1], line))
        return 0;

    /* Add an heap allocated copy of the line in the history.
     * If we reached the max length, remove the older line. */
    linecopy = strdup(line);
    if (!linecopy)
        return 0;
    if (history_len == history_max_len) {
        free(history[0]);
        memmove(history, history + 1, sizeof(char*) * (history_max_len - 1));
        history_len--;
    }
    history[history_len] = linecopy;
    history_len++;
    return 1;
}

/* Set the maximum length for the history. This function can be called even
 * if there is already some history, the function will make sure to retain
 * just the latest 'len' elements if the new history length value is smaller
 * than the amount of items already inside the history. */
int mp_linenoiseHistorySetMaxLen(int len)
{
    char** new;

    if (len < 1)
        return 0;
    if (history) {
        int tocopy = history_len;

        new = malloc(sizeof(char*) * len);
        if (new == NULL)
            return 0;

        /* If we can't copy everything, free the elements we'll not use. */
        if (len < tocopy) {
            int j;

            for (j = 0; j < tocopy - len; j++)
                free(history[j]);
            tocopy = len;
        }
        memset(new, 0, sizeof(char*) * len);
        memcpy(new, history + (history_len - tocopy), sizeof(char*) * tocopy);
        free(history);
        history = new;
    }
    history_max_len = len;
    if (history_len > history_max_len)
        history_len = history_max_len;
    return 1;
}

/* Save the history in the specified file. On success 0 is returned
 * otherwise -1 is returned. */
int mp_linenoiseHistorySave(const char* filename)
{
    FILE* fp;
    int j;

    fp = fopen(filename, "w");
    if (fp == NULL)
        return -1;
    for (j = 0; j < history_len; j++)
        fprintf(fp, "%s\n", history[j]);
    fclose(fp);
    return 0;
}

/* Load the history from the specified file. If the file does not exist
 * zero is returned and no operation is performed.
 *
 * If the file exists and the operation succeeded 0 is returned, otherwise
 * on error -1 is returned. */
int mp_linenoiseHistoryLoad(const char* filename)
{
    FILE* fp = fopen(filename, "r");
    if (fp == NULL) {
        return -1;
    }

    char* buf = calloc(1, max_cmdline_length);
    if (buf == NULL) {
        fclose(fp);
        return -1;
    }

    while (fgets(buf, max_cmdline_length, fp) != NULL) {
        char* p;

        p = strchr(buf, '\r');
        if (!p)
            p = strchr(buf, '\n');
        if (p)
            *p = '\0';
        mp_linenoiseHistoryAdd(buf);
    }

    free(buf);
    fclose(fp);

    return 0;
}

/* Set line maximum length. If len parameter is smaller than
 * LINENOISE_MINIMAL_MAX_LINE, -1 is returned
 * otherwise 0 is returned. */
int mp_linenoiseSetMaxLineLen(size_t len)
{
    if (len < LINENOISE_MINIMAL_MAX_LINE) {
        return -1;
    }
    max_cmdline_length = len;
    return 0;
}
static ssize_t readTimed(int fd, void* out, unsigned timeout_ms)
{
    uint32_t start = getMillis();
    do {
        errno = 0;
        ssize_t count = read_func(fd, out, 1);
        if (count > 0)
            return count;
        if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK &&
            errno != EINTR)
            return -1;
        usleep(10000);
    } while ((uint32_t)(getMillis() - start) < timeout_ms);
    return 0;
}

static ssize_t readInput(int fd, void* out, unsigned timeout_ms)
{
    if (pending_read < pending_count) {
        *(char*)out = pending[pending_read++];
        if (pending_read == pending_count)
            pending_read = pending_count = 0;
        return 1;
    }
    return readTimed(fd, out, timeout_ms);
}

static ssize_t readKey(int fd, void* out, size_t size)
{
    static bool after_cr;
    (void)size;
    for (;;) {
        ssize_t count;
        if (!dumbmode)
            pumpLogs(false);
        count = readInput(fd, out, 10);
        if (count < 0)
            return count;
        if (count == 0)
            continue;
        char byte = *(char*)out;
        if (after_cr && byte == 10) {
            after_cr = false;
            continue;
        }
        after_cr = byte == 13;
        return 1;
    }
}

static void printLog(const char* data, size_t length)
{
    static int escape;
    for (size_t index = 0; index < length; index++) {
        unsigned char byte = (unsigned char)data[index];
        if (byte == 27) {
            escape = 1;
            continue;
        }
        if (escape == 1) {
            escape = byte == '[' ? 2 : 0;
            continue;
        }
        if (escape == 2) {
            if (byte >= 64 && byte <= 126)
                escape = 0;
            continue;
        }
        if (byte >= 32 || byte == 10 || byte == 9)
            fputc(byte, stdout);
    }
}

static void pumpLogs(bool force)
{
    static uint32_t previous;
    static char batch[MP_CONSOLE_BATCH_SIZE];
    uint32_t now = getMillis();
    if (!force && (uint32_t)(now - previous) < 50)
        return;
    previous = now;
    bool erased = false;
    bool newline = true;
    for (unsigned index = 0; index < (force ? 8U : 1U); index++) {
        uint32_t dropped;
        size_t length = mp_console_io_read(batch, sizeof(batch), &dropped);
        if (!length && !dropped)
            break;
        if (!erased && active_line)
            eraseLine(active_line);
        erased = true;
        if (dropped) {
            printf("\n[console: %lu log fragments dropped; collector "
                   "unaffected]\n",
                   (unsigned long)dropped);
        }
        if (length) {
            printLog(batch, length);
            newline = batch[length - 1] == 10;
        }
    }
    if (erased) {
        if (!newline)
            fputc(10, stdout);
        if (active_line)
            refreshLine(active_line);
        flushWrite();
    }
}

void mp_linenoiseFlushLogs(void)
{
    pumpLogs(true);
}
