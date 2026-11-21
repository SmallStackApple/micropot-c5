#pragma once

#include <stddef.h>

#include "esp_err.h"
#include "mp_service.h"
#include "mp_persona.h"
#include "mp_xport.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A service release is independent of the virtual device's identity. The
 * brand pointer only owns behaviour data (pages, prompts, keys); it is not
 * the identity selected by the vdev. Multiple releases may share protocol
 * ops while supplying different versioned behaviour blobs. */
typedef struct {
    const char             *id;       /* stable catalog id, e.g. "apache" */
    const char             *kind;     /* telnet/http/ssh/ftp */
    const char             *version;
    const mp_service_ops_t *ops;
    const mp_brand_t       *brand;
    const void             *behavior; /* NULL = brand behavior named ops->name */
    uint16_t                default_port;
    bool                    multi_instance;
} mp_service_release_t;

typedef struct {
    const char             *kind;    /* telnet/http/ssh/ftp */
    const mp_service_ops_t *ops;     /* concrete protocol engine */
    const mp_brand_t       *brand;   /* behaviour-data owner */
    const mp_service_release_t *release; /* NULL for legacy brand/provider */
    uint16_t                port;
    uint8_t                 instance; /* stable per-persona slot, 0..7 */
} mp_registry_binding_t;

/** Resolve one canonical service kind for a persona, including cross-brand
 *  provider overrides. Returns false when the service is disabled or the
 *  configured implementation does not exist. */
bool mp_registry_resolve_service(const mp_persona_t *persona, const char *kind,
                                 mp_registry_binding_t *out);

/** Resolve one of the bounded persona service slots. Slots 0..3 are the
 * legacy canonical services; slots 4..7 are independent extra instances.
 * This permits multiple HTTP/SSH/etc. instances on different ports. */
#define MP_REGISTRY_PERSONA_SLOTS 8
bool mp_registry_resolve_service_at(const mp_persona_t *persona, size_t slot,
                                    mp_registry_binding_t *out);

/** Register an identity-independent implementation/version in the service
 * catalog. Registration order defines the default version for an id. */
esp_err_t mp_registry_register_release(const mp_service_release_t *release);
size_t mp_registry_release_count(void);
const mp_service_release_t *mp_registry_release_at(size_t index);
bool mp_registry_release_exists(const char *spec, const char *expected_kind);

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
