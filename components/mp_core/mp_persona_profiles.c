/*
 * Fixed custom-persona slots.
 *
 * Built-in personas are compile-time preset templates.  These four slots let
 * an operator materialise independent profiles at boot without introducing a
 * dynamic allocator or unbounded NVS schema.  All profile strings are static
 * so listener tasks can retain persona pointers for the whole boot.
 */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "mp_brand.h"
#include "mp_cfg.h"
#include "mp_persona.h"
#include "mp_persona_profiles.h"

static const char *TAG = "mp_persona";

typedef struct {
    mp_persona_t persona;
    char id[32];
    char brand_id[32];
    char hostname[40];
    char wire[MP_CFG_STR_MAX + 1];
    char ns[3];
} custom_slot_t;

static custom_slot_t s_slots[MP_MAX_CUSTOM_PERSONAS];
static bool s_registered;
static bool s_loaded;

static const char *const s_slot_ns[MP_MAX_CUSTOM_PERSONAS] = {
    "u1", "u2", "u3", "u4",
};
static const char *const s_default_ids[MP_MAX_CUSTOM_PERSONAS] = {
    "custom-1", "custom-2", "custom-3", "custom-4",
};

static bool valid_id(const mp_cfg_value_t *v)
{
    size_t n = strlen(v->u.str);
    if (!n || n > 31) {
        return false;
    }
    for (const char *p = v->u.str; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '-' || c == '_' || c == '.')) {
            return false;
        }
    }
    return true;
}

static bool valid_brand(const mp_cfg_value_t *v)
{
    return v->u.str[0] && mp_brand_find(v->u.str) != NULL;
}

bool mp_persona_staged_enabled(const char *id)
{
    if (!id || !id[0] || !s_registered) {
        return false;
    }
    for (size_t i = 0; i < MP_MAX_CUSTOM_PERSONAS; i++) {
        char key[16], staged[MP_CFG_STR_MAX + 1];
        snprintf(key, sizeof(key), "%s.id", s_slot_ns[i]);
        if (!mp_cfg_str(key, staged, sizeof(staged)) ||
            strcmp(staged, id) != 0) {
            continue;
        }
        snprintf(key, sizeof(key), "%s.enable", s_slot_ns[i]);
        return mp_cfg_bool(key, false);
    }
    return false;
}

esp_err_t mp_persona_profiles_init(void)
{
    if (s_loaded) {
        return ESP_OK;
    }
    if (!s_registered) {
        /* Twelve descriptors occupy about 1.5 KiB. Registration happens on
         * app_main's small stack, followed by nested NVS reads, so keep this
         * temporary construction table out of the task stack. */
        static mp_cfg_key_t keys[MP_MAX_CUSTOM_PERSONAS * 3];
        size_t n = 0;
        for (size_t i = 0; i < MP_MAX_CUSTOM_PERSONAS; i++) {
            char *key_enable = NULL;
            char *key_id = NULL;
            char *key_brand = NULL;
            static char key_storage[MP_MAX_CUSTOM_PERSONAS][3][16];
            key_enable = key_storage[i][0];
            key_id = key_storage[i][1];
            key_brand = key_storage[i][2];
            snprintf(key_enable, 16, "%s.enable", s_slot_ns[i]);
            snprintf(key_id, 16, "%s.id", s_slot_ns[i]);
            snprintf(key_brand, 16, "%s.brand", s_slot_ns[i]);
            keys[n++] = (mp_cfg_key_t){
                .key = key_enable,
                .type = MP_CFG_T_BOOL,
                .dflt = { .u.b = false },
                .needs_reboot = true,
                .scope = MP_CFG_SCOPE_PERSONA,
                .scope_id = s_slot_ns[i],
                .group = "custom-persona",
                .description = "Enable this custom persona slot",
                .dangerous = true,
            };
            keys[n] = (mp_cfg_key_t){
                .key = key_id,
                .type = MP_CFG_T_STR,
                .validate = valid_id,
                .needs_reboot = true,
                .scope = MP_CFG_SCOPE_PERSONA,
                .scope_id = s_slot_ns[i],
                .group = "custom-persona",
                .description = "Independent persona id",
            };
            snprintf(keys[n].dflt.u.str, sizeof(keys[n].dflt.u.str), "%s",
                     s_default_ids[i]);
            n++;
            keys[n++] = (mp_cfg_key_t){
                .key = key_brand,
                .type = MP_CFG_T_STR,
                .dflt = { .u.str = "hikvision_ipcam" },
                .validate = valid_brand,
                .needs_reboot = true,
                .scope = MP_CFG_SCOPE_PERSONA,
                .scope_id = s_slot_ns[i],
                .group = "custom-persona",
                .description = "Base brand for OUI/default behaviour",
            };
        }
        if (mp_cfg_register(keys, n) != 0) {
            return ESP_FAIL;
        }
        s_registered = true;
    }

    mp_persona_reset_runtime();
    size_t added = 0, enabled = 0;
    for (size_t i = 0; i < MP_MAX_CUSTOM_PERSONAS; i++) {
        char key[16], id[32], brand[32];
        snprintf(key, sizeof(key), "%s.enable", s_slot_ns[i]);
        bool slot_enabled = mp_cfg_bool(key, false);
        snprintf(key, sizeof(key), "%s.id", s_slot_ns[i]);
        mp_cfg_str(key, id, sizeof(id));
        snprintf(key, sizeof(key), "%s.brand", s_slot_ns[i]);
        mp_cfg_str(key, brand, sizeof(brand));
        if (!id[0] || !brand[0] || !mp_brand_find(brand)) {
            ESP_LOGE(TAG, "%s: enabled custom slot has invalid id or brand",
                     s_slot_ns[i]);
            continue;
        }
        if (mp_persona_find(id)) {
            ESP_LOGE(TAG, "%s: duplicate persona id '%s', slot skipped",
                     s_slot_ns[i], id);
            continue;
        }

        custom_slot_t *slot = &s_slots[i];
        memset(slot, 0, sizeof(*slot));
        snprintf(slot->id, sizeof(slot->id), "%s", id);
        snprintf(slot->brand_id, sizeof(slot->brand_id), "%s", brand);
        snprintf(slot->hostname, sizeof(slot->hostname), "%s", id);
        snprintf(slot->ns, sizeof(slot->ns), "%s", s_slot_ns[i]);
        slot->persona = (mp_persona_t){
            .id = slot->id,
            .brand_id = slot->brand_id,
            .hostname = slot->hostname,
            .wire = slot->wire,
            .cfg_ns = slot->ns,
            .n_services = 0,
            .minimal_service = "",
            .dynamic = true,
            .enabled = slot_enabled,
        };
        if (mp_persona_add_runtime(&slot->persona) != ESP_OK) {
            ESP_LOGE(TAG, "%s: could not register custom persona '%s'",
                     s_slot_ns[i], id);
            continue;
        }
        added++;
        if (slot_enabled) {
            enabled++;
        }
        ESP_LOGI(TAG, "custom persona '%s' from %s (%s, base brand %s)",
                 id, s_slot_ns[i], slot_enabled ? "enabled" : "disabled",
                 brand);
    }
    s_loaded = true;
    ESP_LOGI(TAG, "%u custom profile(s), %u enabled",
             (unsigned)added, (unsigned)enabled);
    return ESP_OK;
}
