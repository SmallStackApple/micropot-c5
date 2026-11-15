#include <string.h>

#include "esp_log.h"
#include "mp_persona.h"

/*
 * Phase 1 persona table. Each entry selects a brand module and the protocol
 * services it exposes. Phase 2 will extend this with one entry per virtual IP
 * and replace the Kconfig choice with a runtime lookup.
 */
static const mp_persona_t s_builtins[] = {
    {
        .id = "ipcam-01",
        .brand_id = "hikvision_ipcam",
        .bind = { .vaddr = 0, .port = 0 },
        .services = { "telnet", "http", "ssh" },
        .n_services = 3,
        .hostname = "IPCAM-01",
        .cfg_ns = "cam",
        .minimal_service = "http",
        .enabled = true,
    },
    {
        .id = "router-01",
        .brand_id = "tplink_router",
        .bind = { .vaddr = 0, .port = 0 },
        .services = { "telnet", "http", "ssh" },
        .n_services = 3,
        .hostname = "TP-LINK_WR841N",
        .cfg_ns = "rtr",
        .minimal_service = "http",
        .enabled = true,
    },
    {
        .id = "printer-01",
        .brand_id = "hp_printer",
        .bind = { .vaddr = 0, .port = 0 },
        .services = { "telnet", "http", "ssh" },
        .n_services = 3,
        .hostname = "HP-LaserJet-M428",
        .cfg_ns = "prt",
        .minimal_service = "http",
        .enabled = true,
    },
    {
        .id = "linux-419",
        .brand_id = "linux_419",
        .bind = { .vaddr = 0, .port = 0 },
        .services = { "telnet", "httpd", "sshd", "ftpd" },
        .n_services = 4,
        .hostname = "linux",
        .wire = "linux419",
        .cfg_ns = "lnx",
        .minimal_service = "sshd",
        .enabled = true,
    },
};

#if CONFIG_MICROPOT_PERSONA_ROUTER
#define MP_ACTIVE_PERSONA_INDEX 1
#elif CONFIG_MICROPOT_PERSONA_PRINTER
#define MP_ACTIVE_PERSONA_INDEX 2
#elif CONFIG_MICROPOT_PERSONA_LINUX419
#define MP_ACTIVE_PERSONA_INDEX 3
#else
#define MP_ACTIVE_PERSONA_INDEX 0
#endif

/* Runtime override set by phase-2 config loading; NULL = Kconfig choice. */
static const mp_persona_t *s_active_override;

static const mp_persona_t *s_runtime[MP_MAX_PERSONAS] = {
    &s_builtins[0], &s_builtins[1], &s_builtins[2], &s_builtins[3],
};
static size_t s_n_runtime = sizeof(s_builtins) / sizeof(s_builtins[0]);

void mp_persona_set_active(const mp_persona_t *persona)
{
    s_active_override = persona;
}

void mp_persona_reset_runtime(void)
{
    s_n_runtime = sizeof(s_builtins) / sizeof(s_builtins[0]);
    s_active_override = NULL;
}

esp_err_t mp_persona_add_runtime(const mp_persona_t *persona)
{
    if (!persona || !persona->id || !persona->brand_id ||
        !persona->cfg_ns || s_n_runtime >= MP_MAX_PERSONAS) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < s_n_runtime; i++) {
        if (strcmp(s_runtime[i]->id, persona->id) == 0) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    s_runtime[s_n_runtime++] = persona;
    return ESP_OK;
}

const mp_persona_t *mp_persona_active(void)
{
    return s_active_override ? s_active_override
                             : s_runtime[MP_ACTIVE_PERSONA_INDEX];
}

const mp_persona_t *mp_persona_by_vaddr(uint32_t vaddr)
{
    if (vaddr == 0) {
        return NULL; /* 0 == "any": not a per-IP persona (phase 1 default) */
    }
    for (size_t i = 0; i < s_n_runtime; i++) {
        if (s_runtime[i]->bind.vaddr == vaddr) {
            return s_runtime[i];
        }
    }
    return NULL;
}

const mp_persona_t *mp_persona_by_index(size_t index)
{
    return index < s_n_runtime ? s_runtime[index] : NULL;
}

size_t mp_persona_count(void)
{
    return s_n_runtime;
}

const mp_persona_t *mp_persona_find(const char *id)
{
    if (!id) {
        return NULL;
    }
    for (size_t i = 0; i < s_n_runtime; i++) {
        if (strcmp(s_runtime[i]->id, id) == 0) {
            return s_runtime[i];
        }
    }
    return NULL;
}

const mp_persona_t *mp_persona_find_enabled(const char *id)
{
    const mp_persona_t *p = mp_persona_find(id);
    return p && p->enabled ? p : NULL;
}

bool mp_persona_has_service(const mp_persona_t *p, const char *name)
{
    if (!p || p->n_services == 0) {
        return true; /* empty list => expose everything registered */
    }
    for (uint8_t i = 0; i < p->n_services; i++) {
        if (p->services[i] && strcmp(p->services[i], name) == 0) {
            return true;
        }
    }
    return false;
}
