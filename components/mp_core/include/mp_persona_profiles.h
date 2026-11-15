#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Load the fixed custom-persona slots (u1..u4) from NVS and append enabled
 * profiles to the runtime persona table.
 *
 * Call after brands are registered and before mp_persona_cfg_init(), vdev
 * loading, and fingerprint-profile registration. Every enabled slot is a
 * fully independent profile; the built-in personas remain its preset
 * templates. Changes require a reboot.
 */
esp_err_t mp_persona_profiles_init(void);

/** True when a custom slot is staged with this id and uN.enable=true.
 *  Lets management set the new primary id in the same reboot cycle as the
 *  id/enable change, without exposing a not-yet-materialised runtime profile
 *  to vdev/listener code. */
bool mp_persona_staged_enabled(const char *id);

#ifdef __cplusplus
}
#endif
