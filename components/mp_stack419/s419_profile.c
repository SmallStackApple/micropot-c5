/* Per-persona stack419 fingerprint profiles and validated NVS overrides. */
#include <stddef.h>
#include <string.h>

#include "esp_log.h"

#include "mp_cfg.h"
#include "mp_persona_cfg.h"
#include "mp_stack419.h"

#define S419_MAX_PERSONAS 8

typedef enum { FP_U8, FP_U16, FP_U32, FP_BOOL } fp_kind_t;

typedef struct {
    const char* field;
    size_t offset;
    fp_kind_t kind;
    uint32_t min;
    uint32_t max;
    const char* description;
    const char* unit;
    bool dangerous;
} fp_field_t;

#define FP_U8(f, n, lo, hi, d)                                                 \
    {f, offsetof(mp_s419_params_t, n), FP_U8, lo, hi, d, NULL, false}
#define FP_U16(f, n, lo, hi, d, u, danger)                                     \
    {f, offsetof(mp_s419_params_t, n), FP_U16, lo, hi, d, u, danger}
#define FP_U32(f, n, lo, hi, d, u)                                             \
    {f, offsetof(mp_s419_params_t, n), FP_U32, lo, hi, d, u, false}
#define FP_BOOL(f, n, d, danger)                                               \
    {f, offsetof(mp_s419_params_t, n), FP_BOOL, 0, 1, d, NULL, danger}

static const fp_field_t s_fields[] = {
    FP_U8("fp.ttl", ttl, 1, 255, "IPv4 time to live"),
    FP_BOOL("fp.df", tcp_df, "TCP Do-Not-Fragment flag", true),
    FP_BOOL("fp.ipid0", tcp_ipid_zero, "Zero IP-ID on DF TCP packets", true),
    FP_BOOL("fp.icmpdf", icmp_df, "ICMP Do-Not-Fragment flag", true),
    FP_U16("fp.mss", mss, 88, 1460, "Advertised TCP MSS", "bytes", true),
    FP_U16("fp.wnd", rcv_wnd, 1, 65535, "Advertised TCP receive window",
           "bytes", true),
    FP_U8("fp.ws", wscale, 0, 14, "TCP window scale"),
    FP_BOOL("fp.sack", sack_perm, "Advertise SACK-permitted", true),
    FP_U8("fp.ecn", ecn_mode, 0, 2, "TCP ECN mode"),
    FP_U8("fp.cwnd", tx_cwnd_segs, 1, 32, "Initial congestion window"),
    FP_U32("fp.rto0", rto_initial_ms, 10, 10000,
           "Initial retransmission timeout", "ms"),
    FP_U32("fp.rtomin", rto_min_ms, 1, 5000, "Minimum retransmission timeout",
           "ms"),
    FP_U32("fp.rtomax", rto_max_ms, 1000, 600000,
           "Maximum retransmission timeout", "ms"),
    FP_U8("fp.synret", synack_retries, 0, 10, "SYN-ACK retransmit limit"),
    FP_U8("fp.dataret", data_retries, 0, 15,
          "Established data retransmit limit"),
    FP_U32("fp.delack", delack_ms, 0, 1000, "Delayed ACK interval", "ms"),
    FP_U32("fp.timewait", timewait_ms, 0, 600000, "TIME_WAIT duration", "ms"),
    FP_U32("fp.finwait", finwait2_ms, 0, 600000, "FIN_WAIT_2 duration", "ms"),
    /* timestamps stays profile-only until TS generation/PAWS is implemented;
     * exposing a boolean that does not affect packets would be misleading. */
};

static const char* TAG = "s419_profile";
static mp_s419_params_t s_effective[S419_MAX_PERSONAS];
static bool s_registered;

static int persona_index(const mp_persona_t* p)
{
    for (size_t i = 0; i < mp_persona_count() && i < S419_MAX_PERSONAS; i++) {
        if (mp_persona_by_index(i) == p) {
            return (int)i;
        }
    }
    return -1;
}

static uint32_t field_default(const mp_s419_params_t* base,
                              const fp_field_t* field)
{
    const uint8_t* p = (const uint8_t*)base + field->offset;
    switch (field->kind) {
    case FP_U8:
        return *(const uint8_t*)p;
    case FP_U16:
        return *(const uint16_t*)p;
    case FP_U32:
        return *(const uint32_t*)p;
    case FP_BOOL:
        return *(const bool*)p;
    default:
        return 0;
    }
}

static void field_set(mp_s419_params_t* out, const fp_field_t* field,
                      uint32_t value)
{
    uint8_t* p = (uint8_t*)out + field->offset;
    switch (field->kind) {
    case FP_U8:
        *(uint8_t*)p = (uint8_t)value;
        break;
    case FP_U16:
        *(uint16_t*)p = (uint16_t)value;
        break;
    case FP_U32:
        *(uint32_t*)p = value;
        break;
    case FP_BOOL:
        *(bool*)p = value != 0;
        break;
    }
}

static const mp_s419_params_t* base_for(const mp_persona_t* persona)
{
    char wire_buf[MP_CFG_STR_MAX + 1];
    const char* wire = mp_persona_wire(persona, wire_buf, sizeof(wire_buf));
    if (!wire || !wire[0]) {
        wire = "linux419"; /* alias/automatic fallback */
    }
    const mp_wprof_t* profile = mp_wprof_find(wire);
    if (profile && profile->xport == &mp_xport_s419 && profile->params) {
        return (const mp_s419_params_t*)profile->params;
    }
    return &mp_s419_params_linux419;
}

static esp_err_t register_persona(const mp_persona_t* persona)
{
    const mp_s419_params_t* base = base_for(persona);
    for (size_t i = 0; i < sizeof(s_fields) / sizeof(s_fields[0]); i++) {
        const fp_field_t* field = &s_fields[i];
        char key[MP_CFG_KEY_MAX + 1];
        if (!mp_persona_cfg_key(persona, field->field, key, sizeof(key))) {
            return ESP_ERR_INVALID_ARG;
        }
        mp_cfg_value_t dflt = {0};
        if (field->kind == FP_BOOL) {
            dflt.u.b = field_default(base, field) != 0;
        } else {
            dflt.u.u32 = field_default(base, field);
        }
        mp_cfg_key_t def = {
            .key = key,
            .type = field->kind == FP_BOOL ? MP_CFG_T_BOOL : MP_CFG_T_U32,
            .dflt = dflt,
            .u32_min = field->min,
            .u32_max = field->max,
            .needs_reboot = true,
            .scope = MP_CFG_SCOPE_FINGERPRINT,
            .scope_id = persona->id,
            .group = "fingerprint",
            .description = field->description,
            .unit = field->unit,
            .advanced = true,
            .dangerous = field->dangerous,
        };
        if (mp_cfg_register(&def, 1) != 0) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

static void resolve_persona(const mp_persona_t* persona, int index)
{
    const mp_s419_params_t* base = base_for(persona);
    mp_s419_params_t* out = &s_effective[index];
    *out = *base;
    for (size_t i = 0; i < sizeof(s_fields) / sizeof(s_fields[0]); i++) {
        const fp_field_t* field = &s_fields[i];
        char key[MP_CFG_KEY_MAX + 1];
        if (!mp_persona_cfg_key(persona, field->field, key, sizeof(key)) ||
            !mp_cfg_is_overridden(key)) {
            continue;
        }
        uint32_t value = field->kind == FP_BOOL
                             ? mp_cfg_bool(key, field_default(base, field) != 0)
                             : mp_cfg_u32(key, field_default(base, field));
        field_set(out, field, value);
    }
    if (out->rto_min_ms > out->rto_initial_ms ||
        out->rto_initial_ms > out->rto_max_ms) {
        char wire_buf[MP_CFG_STR_MAX + 1];
        const char *wire = mp_persona_wire(persona, wire_buf, sizeof(wire_buf));
        ESP_LOGW(TAG, "persona '%s': invalid RTO ordering; using '%s' defaults",
                 persona->id, wire && wire[0] ? wire : "auto");
        (void)wire;
        *out = *base;
    }
}

esp_err_t mp_s419_profiles_init(void)
{
    if (s_registered) {
        return ESP_OK;
    }
    for (size_t i = 0; i < mp_persona_count(); i++) {
        const mp_persona_t* persona = mp_persona_by_index(i);
        if (i >= S419_MAX_PERSONAS || register_persona(persona) != ESP_OK) {
            return ESP_FAIL;
        }
    }
    s_registered = true;
    for (size_t i = 0; i < mp_persona_count(); i++) {
        resolve_persona(mp_persona_by_index(i), (int)i);
    }
    return ESP_OK;
}

const mp_s419_params_t* mp_s419_params_for_persona(const mp_persona_t* persona)
{
    int index = persona_index(persona);
    if (s_registered && index >= 0) {
        resolve_persona(persona, index);
        return &s_effective[index];
    }
    return base_for(persona);
}

const mp_s419_params_t* mp_s419_default_params(void)
{
    return &mp_s419_params_linux419;
}
