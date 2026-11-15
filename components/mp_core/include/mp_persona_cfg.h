#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "mp_cfg.h"
#include "mp_brand.h"
#include "mp_persona.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Persona-scoped NVS overlays. Static persona/brand tables are the
 * recommended baseline; only explicit overrides are persisted. All scoped
 * keys are reboot-applied so listeners and brand-owned contexts cannot end
 * up half-reconfigured. */
esp_err_t mp_persona_cfg_init(void);

/* Build the short NVS key for a persona field, for example cam.port.http. */
bool mp_persona_cfg_key(const mp_persona_t* p, const char* field, char* out,
                        size_t cap);

const char* mp_persona_preset(const mp_persona_t* p, char* buf, size_t cap);
esp_err_t mp_persona_apply_preset(const mp_persona_t* p, const char* preset,
                                  const char* src);

bool mp_persona_service_enabled(const mp_persona_t* p, const char* service);
uint16_t mp_persona_service_port(const mp_persona_t* p, const char* service,
                                 uint16_t fallback);

/* Cross-brand service selection. @p kind is telnet/http/ssh/ftp. A provider
 * value is either "brand" (preferred implementation) or "brand/behaviour"
 * (for example "linux_419/sshd"). Empty means the profile's native brand. */
const char* mp_persona_service_provider(const mp_persona_t* p, const char* kind,
                                        char* buf, size_t cap);
uint16_t mp_persona_kind_port(const mp_persona_t* p, const char* kind,
                              uint16_t fallback);

const char* mp_persona_hostname(const mp_persona_t* p, char* buf, size_t cap);
const char* mp_persona_wire(const mp_persona_t* p, char* buf, size_t cap);

/* Primary-persona physical exposure and per-interface MAC defaults. Exposure
 * is wifi/eth/both and only applies to vdev0; aliases stay on the default
 * interface. Empty values inherit the global net.* configuration. */
const char* mp_persona_net_scope(const mp_persona_t* p, char* buf, size_t cap);
const char* mp_persona_net_mac(const mp_persona_t* p, bool wifi, char* buf,
                               size_t cap);

/* Generic scoped fallback helpers used by protocol and fingerprint engines.
 * Empty string overrides mean "inherit" rather than an empty identity. */
const char* mp_persona_cfg_str(const mp_persona_t* p, const char* field,
                               const char* fallback, char* buf, size_t cap);
uint32_t mp_persona_cfg_u32(const mp_persona_t* p, const char* field,
                            uint32_t fallback);
bool mp_persona_cfg_bool(const mp_persona_t* p, const char* field,
                         bool fallback);

/* Scoped credential first, then legacy cred.<user>, then brand credentials. */
const char* mp_persona_credential(const mp_persona_t* p, const char* user,
                                  const char* fallback, char* buf, size_t cap);
bool mp_persona_creds_match(const mp_persona_t* p, const mp_cred_t* creds,
                            uint8_t n, const char* user, const char* pass);

#ifdef __cplusplus
}
#endif
