#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "mp_bind.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MP_MAX_SERVICES          4
#define MP_MAX_CUSTOM_PERSONAS   4
#define MP_MAX_PERSONAS          (4 + MP_MAX_CUSTOM_PERSONAS)

/**
 * A persona is one virtual device instance: it selects a brand and the set of
 * protocol services it exposes.
 *
 * Phase 1: exactly one persona is active, bound to the single device IP.
 * Phase 2: a table of personas is indexed by virtual IP.
 */
typedef struct {
    const char *id;
    const char *brand_id;
    mp_bind_t   bind;                 /* phase 2: virtual IP */
    const char *services[MP_MAX_SERVICES];
    uint8_t     n_services;
    const char *hostname;
    const char *wire;                 /* wire profile id (mp_wprof), NULL = lwIP */
    const char *cfg_ns;               /* short stable NVS namespace, e.g. "cam" */
    const char *minimal_service;      /* service retained by the minimal preset */
    bool        dynamic;              /* runtime profile from a custom slot */
    bool        enabled;              /* custom slot may be activated/bound */
} mp_persona_t;

/** Currently selected persona (chosen by Kconfig, or a runtime override). */
const mp_persona_t *mp_persona_active(void);

/**
 * Override the active persona at runtime (NULL clears the override and
 * restores the Kconfig default). Phase 2 uses this to select a persona
 * from NVS/JSON instead of the compile-time choice.
 */
void mp_persona_set_active(const mp_persona_t *persona);

/**
 * Persona bound to a virtual IPv4 address (network byte order), or NULL.
 * Phase 1 leaves every @c bind.vaddr zero (the single device IP); phase 2
 * assigns one address per persona and indexes the table with this.
 */
const mp_persona_t *mp_persona_by_vaddr(uint32_t vaddr);

const mp_persona_t *mp_persona_by_index(size_t index);
size_t              mp_persona_count(void);

/** Persona definition by id, or NULL. Includes disabled custom slots so
 *  management can stage their configuration before the next reboot. */
const mp_persona_t *mp_persona_find(const char *id);

/** Enabled persona by id, or NULL. Use for activation/vdev binding. */
const mp_persona_t *mp_persona_find_enabled(const char *id);

bool                mp_persona_has_service(const mp_persona_t *p, const char *name);

/** Register a runtime profile pointer for the current boot. The caller must
 *  keep the persona and all of its strings alive indefinitely. */
esp_err_t mp_persona_add_runtime(const mp_persona_t *persona);

/** Drop custom runtime profiles and restore the built-in preset table. */
void mp_persona_reset_runtime(void);

#ifdef __cplusplus
}
#endif
