#pragma once

#include <stddef.h>

#include "esp_err.h"
#include "mp_service.h"
#include "mp_persona.h"
#include "mp_xport.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char             *kind;    /* telnet/http/ssh/ftp */
    const mp_service_ops_t *ops;     /* concrete implementation */
    const mp_brand_t       *brand;   /* behaviour provider */
    uint16_t                port;
} mp_registry_binding_t;

/** Resolve one canonical service kind for a persona, including cross-brand
 *  provider overrides. Returns false when the service is disabled or the
 *  configured implementation does not exist. */
bool mp_registry_resolve_service(const mp_persona_t *persona, const char *kind,
                                 mp_registry_binding_t *out);

/** NULL-terminated canonical service kinds. */
const char *const *mp_registry_service_kinds(size_t *count);

/**
 * Register a protocol service together with the address it should bind to.
 * Registration by itself does not start anything.
 */
esp_err_t mp_registry_register(const mp_service_ops_t *ops, mp_bind_t bind);

/** Restrict primary-address listeners to this lwIP interface name. Pass NULL
 *  to expose the primary persona on every enabled physical interface. */
void mp_registry_set_primary_if(const char *if_name);

/** Backend a service instance should listen through: the persona's wire
 *  profile backend, or NULL for the active default. */
const mp_xport_backend_t *mp_service_xport(const mp_service_t *svc);

/**
 * Start one service instance per (vdev, persona service) pair. Persona,
 * brand and wire profile are resolved per vdev; a failing instance is
 * skipped (logged) instead of aborting the rest.
 */
esp_err_t mp_registry_start_all(void);

void      mp_registry_stop_all(void);

size_t       mp_registry_count(void);
mp_service_t *mp_registry_at(size_t index);

#ifdef __cplusplus
}
#endif
