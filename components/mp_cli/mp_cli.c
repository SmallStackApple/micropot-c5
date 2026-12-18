/*
 * Serial management CLI: the same configuration surface as mp_ctl over the
 * UART console (esp_console REPL). Physical access is trusted, so no HMAC;
 * every change still flows through mp_cfg and lands in the audit stream
 * with src="serial".
 */
#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"

#include "esp_app_desc.h"
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_stdio.h"
#if CONFIG_ESP_CONSOLE_UART
#include "driver/uart_vfs.h"
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag_vfs.h"
#elif CONFIG_ESP_CONSOLE_USB_CDC
#include "esp_vfs_cdcacm.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "mp_console_io.h"
#include "mp_linenoise.h"

#include "mp_cfg.h"
#include "mp_log.h"
#include "mp_net.h"
#include "mp_persona_cfg.h"
#include "mp_registry.h"
#include "mp_stack419.h"
#include "mp_util.h"
#include "mp_vdev.h"
#include "mp_xport.h"


static int cmd_help(int argc, char **argv);
static atomic_bool s_started;
static const char *s_terminal_mode = "auto";

static int config_result(int result)
{
    if (!result) return 0;
    const char *message = result == -1 ? "unknown key" :
                          result == -2 ? "validation failed" :
                          result == -3 ? "storage unavailable" :
                          result == -4 ? "storage write failed" :
                                         "configuration failed";
    printf("error: %s\n", message);
    return 1;
}

static const mp_cfg_key_t *find_key(const char *k)
{
    for (size_t i = 0; i < mp_cfg_count(); i++) {
        if (strcmp(mp_cfg_at(i)->key, k) == 0) {
            return mp_cfg_at(i);
        }
    }
    return NULL;
}

static int cmd_get(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: get <key>\n");
        return 1;
    }
    const mp_cfg_key_t *def = find_key(argv[1]);
    mp_cfg_value_t v;
    if (!def || !mp_cfg_get(argv[1], &v)) {
        printf("unknown key: %s\n", argv[1]);
        return 1;
    }
    if (def->secret) {
        printf("***\n");
        return 0;
    }
    char s[MP_CFG_STR_MAX + 12];
    mp_cfg_value_str(def->type, &v, s, sizeof(s));
    printf("%s%s\n", s, mp_cfg_is_overridden(argv[1]) ? " (override)" : " (default)");
    return 0;
}

static int cmd_set(int argc, char **argv)
{
    if (argc != 3) {
        printf("usage: set <key> <value>\n");
        return 1;
    }
    const mp_cfg_key_t *def = find_key(argv[1]);
    if (!def) {
        printf("unknown key: %s\n", argv[1]);
        return 1;
    }
    mp_cfg_value_t v = { 0 };
    if (mp_cfg_parse(def, argv[2], &v) != 0) {
        printf("invalid value for %s (%s)\n", argv[1], mp_cfg_type_str(def->type));
        return 1;
    }
    int r = mp_cfg_set(argv[1], &v, "serial");
    if (config_result(r)) return 1;
    printf("%s\n", def->needs_reboot ? "ok (applies after reboot)" : "ok");
    return 0;
}

static int cmd_unset(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: unset <key>\n");
        return 1;
    }
    const mp_cfg_key_t *def = find_key(argv[1]);
    if (config_result(mp_cfg_unset(argv[1], "serial"))) return 1;
    printf("%s\n", def && def->needs_reboot ?
           "ok (applies after reboot)" : "ok");
    return 0;
}

static int cmd_list(int argc, char **argv)
{
    const char *prefix = NULL;
    bool overrides = false;
    for (int index = 1; index < argc; index++) {
        if (!strcmp(argv[index], "--overrides") && !overrides) overrides = true;
        else if (!prefix && strncmp(argv[index], "--", 2)) prefix = argv[index];
        else { puts("usage: list [prefix] [--overrides]"); return 1; }
    }
    size_t matches = 0;
    for (size_t i = 0; i < mp_cfg_count(); i++) {
        const mp_cfg_key_t *def = mp_cfg_at(i);
        if ((prefix && strncmp(def->key, prefix, strlen(prefix))) ||
            (overrides && !mp_cfg_is_overridden(def->key))) continue;
        matches++;
        const char *mark = mp_cfg_is_overridden(def->key) ? "*" : " ";
        if (def->secret) {
            printf("%s %-16s ***\n", mark, def->key);
            continue;
        }
        mp_cfg_value_t v;
        char s[MP_CFG_STR_MAX + 12];
        if (mp_cfg_get(def->key, &v)) {
            mp_cfg_value_str(def->type, &v, s, sizeof(s));
        } else {
            s[0] = '\0';
        }
        printf("%s %-16s %-24s %s\n", mark, def->key, s,
               def->needs_reboot ? "[reboot]" : "");
    }
    if (!matches) puts("no matching keys");
    return 0;
}

static int cmd_schema(int argc, char **argv)
{
    if (argc > 2) {
        printf("usage: schema [prefix]\n");
        return 1;
    }
    size_t matches = 0;
    const char *prefix = argc == 2 ? argv[1] : NULL;
    for (size_t i = 0; i < mp_cfg_count(); i++) {
        const mp_cfg_key_t *def = mp_cfg_at(i);
        if (prefix && strncmp(def->key, prefix, strlen(prefix)) != 0) {
            continue;
        }
        matches++;
        printf("%s %s %s", def->key, mp_cfg_type_str(def->type),
               mp_cfg_scope_str(def->scope));
        if (def->type == MP_CFG_T_U32) {
            printf(" [%lu..%lu]", (unsigned long)def->u32_min,
                   (unsigned long)def->u32_max);
        }
        if (def->options) {
            printf(" {");
            for (size_t j = 0; def->options[j]; j++) {
                printf("%s%s", j ? "|" : "", def->options[j]);
            }
            printf("}");
        }
        if (def->unit) printf(" %s", def->unit);
        if (def->needs_reboot) printf(" reboot");
        if (def->secret) printf(" secret");
        if (def->advanced) printf(" advanced");
        if (def->dangerous) printf(" dangerous");
        printf("\n  default=");
        if (def->secret) {
            printf("***");
        } else {
            char value[MP_CFG_STR_MAX + 12];
            mp_cfg_value_str(def->type, &def->dflt, value, sizeof(value));
            printf("%s", value);
        }
        if (def->description) printf(" — %s", def->description);
        printf("\n");
    }
    if (!matches) puts("no matching keys");
    return 0;
}

static int cmd_personas(int argc, char **argv)
{
    (void)argc; (void)argv;
    for (size_t i = 0; i < mp_persona_count(); i++) {
        const mp_persona_t *p = mp_persona_by_index(i);
        char host[MP_CFG_STR_MAX + 1], wire[MP_CFG_STR_MAX + 1], preset[16];
        char exposure[12], wmac[24], emac[24];
        printf("%s (%s, ns=%s%s%s) preset=%s\n", p->id, p->brand_id, p->cfg_ns,
               p->dynamic ? ", custom" : "",
               !p->enabled ? ", disabled" : "",
               mp_persona_preset(p, preset, sizeof(preset)));
        const char *selected = mp_persona_wire(p, wire, sizeof(wire));
        mp_persona_net_scope(p, exposure, sizeof(exposure));
        mp_persona_net_mac(p, true, wmac, sizeof(wmac));
        mp_persona_net_mac(p, false, emac, sizeof(emac));
        printf("  host=%s wire=%s net=%s wmac=%s emac=%s\n",
               mp_persona_hostname(p, host, sizeof(host)),
               selected && selected[0] ? selected : "auto",
               exposure[0] ? exposure : "global",
               wmac[0] ? wmac : "auto", emac[0] ? emac : "auto");
        printf("  services:");
        bool any = false;
        for (size_t slot = 0; slot < MP_REGISTRY_PERSONA_SLOTS; slot++) {
            mp_registry_binding_t b;
            if (mp_registry_resolve_service_at(p, slot, &b)) {
                printf(" [%u]%s=%s", (unsigned)slot, b.kind,
                       b.release ? b.release->id : b.ops->name);
                if (b.release) printf("@%s", b.release->version);
                printf(":%u", b.port);
                any = true;
            }
        }
        printf("%s\n", any ? "" : " (none)");
    }
    return 0;
}

static int cmd_services(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (size_t i = 0; i < mp_registry_release_count(); i++) {
        const mp_service_release_t *r = mp_registry_release_at(i);
        printf("%-20s %-6s %-16s port=%u multi=%s\n", r->id, r->kind,
               r->version, (unsigned)r->default_port,
               r->multi_instance ? "yes" : "no");
    }
    return 0;
}

static int cmd_preset(int argc, char **argv)
{
    if (argc != 3) {
        printf("usage: preset <persona-id> <recommended|minimal|full>\n");
        return 1;
    }
    const mp_persona_t *p = mp_persona_find(argv[1]);
    if (!p || mp_persona_apply_preset(p, argv[2], "serial") != ESP_OK) {
        printf("unknown persona or preset\n");
        return 1;
    }
    printf("ok (applies after reboot)\n");
    return 0;
}

static int cmd_reset(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "CONFIRM") != 0) {
        printf("this erases ALL runtime overrides; repeat: reset CONFIRM\n");
        return 1;
    }
    if (config_result(mp_cfg_unset_all("serial"))) return 1;
    puts("ok (reboot to apply all defaults)");
    return 0;
}

static int cmd_status(int argc, char **argv)
{
    (void)argc; (void)argv;
    const esp_app_desc_t *app = esp_app_get_description();
    printf("version   %s (idf %s)\n", app->version, app->idf_ver);
    printf("uptime    %lld s, boot #%lu\n",
           (long long)(esp_timer_get_time() / 1000000),
           (unsigned long)mp_log_boot_count());
    printf("heap      free %u, min-ever %u; psram free %u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    printf("sessions  %lu active\n", (unsigned long)mp_xport_active());
    printf("network   default=%s services=%s\n",
           mp_net_if_name(mp_net_default_if()),
           mp_net_service_both() ? "both" : mp_net_if_name(mp_net_service_if()));
    for (int i = 0; i < MP_NET_IF_COUNT; i++) {
        if (!mp_net_if_enabled(i)) {
            continue;
        }
        char ip[16], gw[16];
        mp_ip4_str(mp_net_if_ip(i), ip, sizeof(ip));
        mp_ip4_str(mp_net_if_gw(i), gw, sizeof(gw));
        printf("  %-7s ip=%s gw=%s %s\n", mp_net_if_name(i), ip, gw,
               mp_net_if_connected(i) ? "connected" : "waiting");
    }
    printf("vdevs:\n");
    for (size_t i = 0; i < mp_vdev_count(); i++) {
        const mp_vdev_t *v = mp_vdev_at(i);
        char ip[16];
        if (v->vaddr == 0) {
            snprintf(ip, sizeof(ip), "primary");
        } else {
            mp_ip4_str(v->vaddr, ip, sizeof(ip));
        }
        printf("  %-16s %s\n", ip, v->persona ? v->persona->id : "mgmt");
    }
    return 0;
}

static int cmd_listeners(int argc, char **argv)
{
    (void)argc; (void)argv;
    mp_s419_dump_listeners();
    return 0;
}

static int cmd_logstats(int argc, char **argv)
{
    (void)argc; (void)argv;
    uint32_t dropped, queued;
    mp_log_stats(&dropped, &queued);
    printf("dropped %lu, queued %lu\n",
           (unsigned long)dropped, (unsigned long)queued);
    return 0;
}

static int cmd_logtest(int argc, char **argv)
{
    (void)argc; (void)argv;
    mp_evt_t e;
    mp_evt_begin(&e, NULL, "system", "log.test");
    mp_evt_str(&e, "src", "serial");
    mp_evt_send(&e);
    printf("sent\n");
    return 0;
}

static int cmd_reboot(int argc, char **argv)
{
    (void)argc; (void)argv;
    printf("rebooting\n");
    esp_restart();
    return 0;
}

static int cmd_quiet(int argc, char **argv)
{
    if (argc == 2) {
        if (strcmp(argv[1], "on") && strcmp(argv[1], "off")) {
            puts("usage: quiet [on|off]");
            return 1;
        }
        mp_console_io_set_quiet(!strcmp(argv[1], "on"));
    }
    printf("local log display: %s\n", mp_console_io_is_quiet() ? "off" : "on");
    return 0;
}

static int cmd_terminal(int argc, char **argv)
{
    if (argc == 2) {
        if (!strcmp(argv[1], "auto")) {
            s_terminal_mode = "auto";
            mp_linenoiseSetDumbMode(mp_linenoiseProbe() != 0);
        } else if (!strcmp(argv[1], "ansi")) {
            s_terminal_mode = "ansi";
            mp_linenoiseSetDumbMode(0);
        } else if (!strcmp(argv[1], "plain")) {
            s_terminal_mode = "plain";
            mp_linenoiseSetDumbMode(1);
        } else {
            puts("usage: terminal [auto|ansi|plain]");
            return 1;
        }
    }
    printf("terminal: %s (%s); Ctrl-L rechecks width in ANSI mode\n",
           s_terminal_mode, mp_linenoiseIsDumbMode() ? "plain" : "ansi");
    return 0;
}

typedef struct {
    const char *name;
    const char *arguments;
    const char *description;
    int (*handler)(int, char **);
    int min_args;
    int max_args;
} command_t;

static const command_t s_commands[] = {
    {"help", " [command]", "show commands or command usage", cmd_help, 1, 2},
    {"get", " <key>", "effective value (secrets redacted)", cmd_get, 2, 2},
    {"set", " <key> <value>", "validate, persist and audit an override", cmd_set, 3, 3},
    {"unset", " <key>", "restore the registered default", cmd_unset, 2, 2},
    {"list", " [prefix] [--overrides]", "list keys; *=override, [reboot]=restart needed", cmd_list, 1, 3},
    {"schema", " [prefix]", "types, defaults and constraints", cmd_schema, 1, 2},
    {"personas", "", "effective personas and service instances", cmd_personas, 1, 1},
    {"services", "", "identity-independent service/version catalog", cmd_services, 1, 1},
    {"preset", " <persona-id> <recommended|minimal|full>", "apply a persona preset after reboot", cmd_preset, 3, 3},
    {"reset", " CONFIRM", "erase all overrides", cmd_reset, 1, 2},
    {"status", "", "device, network and heap snapshot", cmd_status, 1, 1},
    {"listeners", "", "dump s419 listener tables", cmd_listeners, 1, 1},
    {"logstats", "", "log pipeline counters", cmd_logstats, 1, 1},
    {"logtest", "", "emit a test event", cmd_logtest, 1, 1},
    {"quiet", " [on|off]", "pause local logs only; boot-local", cmd_quiet, 1, 2},
    {"terminal", " [auto|ansi|plain]", "select terminal editing; boot-local", cmd_terminal, 1, 2},
    {"reboot", "", "restart the device", cmd_reboot, 1, 1},
};

static int cmd_help(int argc, char **argv)
{
    for (size_t index = 0; index < sizeof(s_commands) / sizeof(s_commands[0]); index++) {
        const command_t *command = &s_commands[index];
        if (argc == 2 && strcmp(argv[1], command->name)) continue;
        printf("  %s%s\n      %s\n", command->name, command->arguments, command->description);
        if (argc == 2) return 0;
    }
    if (argc == 2) { puts("unknown command; type help"); return 1; }
    puts("  Tab complete | Up/Down history | Ctrl-C cancel | Ctrl-L redraw");
    return 0;
}

static int dispatch(void *context, int argc, char **argv)
{
    const command_t *command = context;
    if (argc < command->min_args || argc > command->max_args) {
        printf("usage: %s%s\n", command->name, command->arguments);
        return 1;
    }
    return command->handler(argc, argv);
}

static char *command_hint(const char *line, int *color, int *bold)
{
    *color = 90;
    *bold = 0;
    for (size_t index = 0; index < sizeof(s_commands) / sizeof(s_commands[0]); index++) {
        if (!strcmp(line, s_commands[index].name))
            return (char *)s_commands[index].arguments;
    }
    return NULL;
}

static void add_choice(mp_linenoiseCompletions *choices, const char *line,
                       size_t start, const char *word)
{
    size_t partial = strlen(line + start);
    if (strncmp(line + start, word, partial)) return;
    char result[256];
    if (start + strlen(word) >= sizeof(result)) return;
    memcpy(result, line, start);
    strcpy(result + start, word);
    mp_linenoiseAddCompletion(choices, result);
}

static void complete_command(const char *line, mp_linenoiseCompletions *choices)
{
    char copy[256];
    size_t length = strlen(line);
    if (length >= sizeof(copy) || strpbrk(line, "\\\"'")) return;
    memcpy(copy, line, length + 1);
    char *words[4];
    size_t count = 0, start = 0;
    bool in_word = false;
    for (size_t index = 0; index <= length; index++) {
        if (copy[index] && copy[index] != ' ' && copy[index] != '\t') {
            if (!in_word) {
                if (count == 4) return;
                words[count++] = copy + index;
                start = index;
                in_word = true;
            }
        } else {
            copy[index] = 0;
            in_word = false;
        }
    }
    if (!length || line[length - 1] == ' ' || line[length - 1] == '\t') {
        if (count == 4) return;
        start = length;
        words[count++] = copy + length;
    }
    const char *command = words[0];
    if (count == 1 || (count == 2 && !strcmp(command, "help"))) {
        for (size_t index = 0; index < sizeof(s_commands) / sizeof(s_commands[0]); index++)
            add_choice(choices, line, start, s_commands[index].name);
    } else if (count == 2 && (!strcmp(command, "get") || !strcmp(command, "set") ||
               !strcmp(command, "unset") || !strcmp(command, "schema") || !strcmp(command, "list"))) {
        for (size_t index = 0; index < mp_cfg_count(); index++)
            add_choice(choices, line, start, mp_cfg_at(index)->key);
        if (!strcmp(command, "list")) add_choice(choices, line, start, "--overrides");
    } else if (count == 3 && !strcmp(command, "set")) {
        const mp_cfg_key_t *key = find_key(words[1]);
        if (!key || key->secret) return;
        if (key->options) {
            for (size_t index = 0; key->options[index]; index++)
                add_choice(choices, line, start, key->options[index]);
        } else if (key->type == MP_CFG_T_BOOL) {
            add_choice(choices, line, start, "true");
            add_choice(choices, line, start, "false");
        }
    } else if (count == 2 && !strcmp(command, "preset")) {
        for (size_t index = 0; index < mp_persona_count(); index++)
            add_choice(choices, line, start, mp_persona_by_index(index)->id);
    } else if (count == 3 && !strcmp(command, "preset")) {
        add_choice(choices, line, start, "recommended");
        add_choice(choices, line, start, "minimal");
        add_choice(choices, line, start, "full");
    } else if (count == 2 && !strcmp(command, "quiet")) {
        add_choice(choices, line, start, "on");
        add_choice(choices, line, start, "off");
    } else if (count == 2 && !strcmp(command, "terminal")) {
        add_choice(choices, line, start, "auto");
        add_choice(choices, line, start, "ansi");
        add_choice(choices, line, start, "plain");
    } else if (count == 3 && !strcmp(command, "list")) {
        if (!strcmp(words[1], "--overrides")) {
            for (size_t index = 0; index < mp_cfg_count(); index++)
                add_choice(choices, line, start, mp_cfg_at(index)->key);
        } else add_choice(choices, line, start, "--overrides");
    }
}

static bool safe_history(const char *line)
{
    char copy[256];
    snprintf(copy, sizeof(copy), "%s", line);
    char *args[8];
    size_t count = esp_console_split_argv(copy, args, 8);
    bool safe = count > 0;
    if (safe && !strcmp(args[0], "set")) {
        const mp_cfg_key_t *key = count == 3 ? find_key(args[1]) : NULL;
        safe = key && !key->secret;
    }
    memset(copy, 0, sizeof(copy));
    return safe;
}

static void console_task(void *argument)
{
    (void)argument;
    setvbuf(stdin, NULL, _IONBF, 0);
    mp_linenoiseSetReadFunction(read);
    mp_linenoiseSetMaxLineLen(256);
    mp_linenoiseHistorySetMaxLen(32);
    mp_linenoiseSetMultiLine(1);
    mp_linenoiseSetCompletionCallback(complete_command);
    mp_linenoiseSetHintsCallback(command_hint);
    mp_linenoiseSetDumbMode(mp_linenoiseProbe() != 0);
    puts("\nMicroPot console | help | Tab complete | Ctrl-C cancel");
    printf("terminal: %s; logs enabled (quiet on to pause local display)\n",
           mp_linenoiseIsDumbMode() ? "plain; terminal ansi to enable editing" : "ansi");
    for (;;) {
        mp_linenoiseFlushLogs();
        const char *prompt = mp_linenoiseIsDumbMode() ? "micropot> " :
                             "\x1b[36mmicropot\x1b[0m> ";
        errno = 0;
        char *line = mp_linenoise(prompt);
        if (!line) {
            if (errno == E2BIG) puts("error: line too long (maximum 255 bytes); discarded");
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (safe_history(line)) mp_linenoiseHistoryAdd(line);
        int result = 0;
        esp_err_t error = esp_console_run(line, &result);
        if (error == ESP_ERR_NOT_FOUND) puts("unknown command; type help");
        else if (error != ESP_OK && error != ESP_ERR_INVALID_ARG)
            printf("console error: %s\n", esp_err_to_name(error));
        memset(line, 0, 256);
        mp_linenoiseFree(line);
    }
}

esp_err_t mp_cli_start(void)
{
    bool expected = false;
    if (!atomic_compare_exchange_strong(&s_started, &expected, true))
        return ESP_ERR_INVALID_STATE;
    esp_err_t error = esp_stdio_install_io_driver();
    if (error != ESP_OK) goto failed;
#if CONFIG_ESP_CONSOLE_UART
    if (uart_vfs_dev_port_set_rx_line_endings(CONFIG_ESP_CONSOLE_UART_NUM, ESP_LINE_ENDINGS_LF) != 0) {
        error = ESP_FAIL;
        goto uninstall;
    }
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    usb_serial_jtag_vfs_set_rx_line_endings(ESP_LINE_ENDINGS_LF);
#elif CONFIG_ESP_CONSOLE_USB_CDC
    esp_vfs_dev_cdcacm_set_rx_line_endings(ESP_LINE_ENDINGS_LF);
#endif
    int flags = fcntl(fileno(stdin), F_GETFL);
    if (flags < 0 || fcntl(fileno(stdin), F_SETFL, flags | O_NONBLOCK) < 0) {
        error = ESP_FAIL;
        goto uninstall;
    }
    esp_console_config_t config = ESP_CONSOLE_CONFIG_DEFAULT();
    config.max_cmdline_args = 8;
    config.max_cmdline_length = 256;
    error = esp_console_init(&config);
    if (error != ESP_OK) goto uninstall;
    for (size_t index = 0; index < sizeof(s_commands) / sizeof(s_commands[0]); index++) {
        const command_t *command = &s_commands[index];
        esp_console_cmd_t registration = {
            .command = command->name,
            .help = command->description,
            .hint = command->arguments,
            .func_w_context = dispatch,
            .context = (void *)command,
        };
        error = esp_console_cmd_register(&registration);
        if (error != ESP_OK) goto deinit;
    }
    error = mp_console_io_start();
    if (error != ESP_OK) goto deinit;
    if (xTaskCreate(console_task, "console", 5120, NULL, 5, NULL) != pdPASS) {
        mp_console_io_stop();
        error = ESP_ERR_NO_MEM;
        goto deinit;
    }
    return ESP_OK;
deinit:
    esp_console_deinit();
uninstall:
    esp_stdio_uninstall_io_driver();
failed:
    atomic_store(&s_started, false);
    return error;
}
