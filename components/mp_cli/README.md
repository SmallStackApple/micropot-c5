# Serial editor

`mp_linenoise.c` and `mp_linenoise.h` are a local fork of ESP-IDF v6.1's
`components/console/linenoise/linenoise.c` and `linenoise.h`, with exported
symbols prefixed `mp_`. The original license notices remain in both files.
The installed ESP-IDF sources are not modified.

The fork adds a single console task that renders queued logs above the
current edit area, restores wrapped input and cursor position, and batches
output. It also handles bounded input, independent history drafts, common
prefix completion, terminal probing and a plain fallback.

The public firmware CLI uses 255-byte ASCII commands, 32 history entries
and multiline editing. Its local log queue lives in `mp_console_io`. See
`docs/OPERATIONS.md` for commands and `docs/TESTING.md` for host tests and
the terminal hardware checklist.
