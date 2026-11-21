/* Persona-scoped configuration overlays and built-in service presets. */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "mp_cfg.h"
#include "mp_persona_cfg.h"
#include "mp_registry.h"
#include "mp_util.h"
#include "mp_wprof.h"

static const char* const s_presets[] = {"recommended", "minimal", "full", NULL};
static const char* const s_net_options[] = {"", "wifi", "eth", "both", NULL};
static const char* const s_service_kinds[] = {"telnet", "http", "ssh", "ftp"};

static bool valid_mac_or_empty(const mp_cfg_value_t* v)
{
    uint8_t mac[6];
    return !v->u.str[0] || mp_parse_mac(v->u.str, mac);
}

static bool provider_has_kind(const mp_brand_t* brand, const char* kind)
{
    if (strcmp(kind, "telnet") == 0) {
        return mp_brand_behavior(brand, "telnet") != NULL;
    }
    if (strcmp(kind, "http") == 0) {
        return mp_brand_behavior(brand, "httpd") != NULL ||
               mp_brand_behavior(brand, "http") != NULL;
    }
    if (strcmp(kind, "ssh") == 0) {
        return mp_brand_behavior(brand, "sshd") != NULL ||
               mp_brand_behavior(brand, "ssh") != NULL;
    }
    return mp_brand_behavior(brand, "ftpd") != NULL;
}

static bool provider_impl_kind(const char* kind, const char* impl)
{
    if (strcmp(kind, "telnet") == 0) return strcmp(impl, "telnet") == 0;
    if (strcmp(kind, "http") == 0)
        return strcmp(impl, "http") == 0 || strcmp(impl, "httpd") == 0;
    if (strcmp(kind, "ssh") == 0)
        return strcmp(impl, "ssh") == 0 || strcmp(impl, "sshd") == 0;
    return strcmp(impl, "ftpd") == 0;
}

static bool valid_service_spec(const mp_cfg_value_t* v)
{
    if (!v->u.str[0]) {
        return true;
    }
    bool seen_at = false;
    for (const char* p = v->u.str; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (*p == '@') {
            if (seen_at || p == v->u.str || !p[1]) return false;
            seen_at = true;
        } else if (!(isalnum(c) || *p == '-' || *p == '_' || *p == '.' ||
                     *p == '/')) {
            return false;
        }
    }
    return true;
}

static bool valid_extra_service(const mp_cfg_value_t* v)
{
    return valid_service_spec(v) &&
           (!v->u.str[0] || !mp_registry_release_count() ||
            mp_registry_release_exists(v->u.str, NULL));
}

static bool valid_provider_for_kind(const mp_cfg_value_t* v, const char* kind)
{
    if (!v->u.str[0]) {
        return true;
    }
    char brand_id[32];
    const char* slash = strchr(v->u.str, '/');
    size_t n = slash ? (size_t)(slash - v->u.str) : strlen(v->u.str);
    if (!n || n >= sizeof(brand_id)) {
        return false;
    }
    memcpy(brand_id, v->u.str, n);
    brand_id[n] = '\0';
    const mp_brand_t* brand = mp_brand_find(brand_id);
    if (!brand) {
        /* New identity-independent form: implementation[@version]. The
         * catalog is registered after the NVS schema, so detailed resolution
         * intentionally happens in mp_registry at service-start time. */
        return !slash && valid_service_spec(v) &&
               (!mp_registry_release_count() ||
                mp_registry_release_exists(v->u.str, kind));
    }
    if (!slash) {
        return provider_has_kind(brand, kind);
    }
    if (!slash[1] || strlen(slash + 1) > 16 ||
        !provider_impl_kind(kind, slash + 1)) {
        return false;
    }
    return mp_brand_behavior(brand, slash + 1) != NULL;
}

static bool valid_telnet_provider(const mp_cfg_value_t* v)
{
    return valid_provider_for_kind(v, "telnet");
}
static bool valid_http_provider(const mp_cfg_value_t* v)
{
    return valid_provider_for_kind(v, "http");
}
static bool valid_ssh_provider(const mp_cfg_value_t* v)
{
    return valid_provider_for_kind(v, "ssh");
}
static bool valid_ftp_provider(const mp_cfg_value_t* v)
{
    return valid_provider_for_kind(v, "ftp");
}

static uint32_t kind_default_port(const char* kind)
{
    if (strcmp(kind, "telnet") == 0) return 23;
    if (strcmp(kind, "ssh") == 0) return 22;
    if (strcmp(kind, "ftp") == 0) return 21;
    return 80;
}

bool mp_persona_cfg_key(const mp_persona_t* p, const char* field, char* out,
                        size_t cap)
{
    if (!p || !p->cfg_ns || !field || !out || !cap) {
        return false;
    }
    int n = snprintf(out, cap, "%s.%s", p->cfg_ns, field);
    return n > 0 && (size_t)n < cap && (size_t)n <= MP_CFG_KEY_MAX;
}

static bool valid_hostname(const mp_cfg_value_t* v)
{
    size_t n = strlen(v->u.str);
    if (!n || n > 32) {
        return false;
    }
    for (const char* p = v->u.str; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) {
            return false;
        }
    }
    return true;
}

static bool valid_wire(const mp_cfg_value_t* v)
{
    return !v->u.str[0] || mp_wprof_find(v->u.str) != NULL;
}

static esp_err_t add_key(const mp_persona_t* p, const char* field,
                         mp_cfg_type_t type, const mp_cfg_value_t* dflt,
                         uint32_t min, uint32_t max,
                         bool (*validate)(const mp_cfg_value_t*), bool secret,
                         const char* description, const char* unit,
                         const char* const* options, bool advanced,
                         bool dangerous)
{
    char key[MP_CFG_KEY_MAX + 1];
    if (!mp_persona_cfg_key(p, field, key, sizeof(key))) {
        return ESP_ERR_INVALID_ARG;
    }
    mp_cfg_key_t def = {
        .key = key,
        .type = type,
        .dflt = *dflt,
        .u32_min = min,
        .u32_max = max,
        .validate = validate,
        .secret = secret,
        .needs_reboot = true,
        .scope = MP_CFG_SCOPE_PERSONA,
        .scope_id = p->id,
        .group = "persona",
        .description = description,
        .unit = unit,
        .options = options,
        .advanced = advanced,
        .dangerous = dangerous,
    };
    return mp_cfg_register(&def, 1) == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t add_str(const mp_persona_t* p, const char* field,
                         const char* dflt, bool secret, const char* description,
                         const char* const* options,
                         bool (*validate)(const mp_cfg_value_t*),
                         bool dangerous)
{
    mp_cfg_value_t v = {0};
    snprintf(v.u.str, sizeof(v.u.str), "%s", dflt ? dflt : "");
    return add_key(p, field, MP_CFG_T_STR, &v, 0, 0, validate, secret,
                   description, NULL, options, true, dangerous);
}

static esp_err_t add_u32(const mp_persona_t* p, const char* field,
                         uint32_t dflt, uint32_t min, uint32_t max,
                         const char* description, const char* unit)
{
    mp_cfg_value_t v = {.u.u32 = dflt};
    return add_key(p, field, MP_CFG_T_U32, &v, min, max, NULL, false,
                   description, unit, NULL, true, false);
}

static esp_err_t add_bool(const mp_persona_t* p, const char* field, bool dflt,
                          const char* description)
{
    mp_cfg_value_t v = {.u.b = dflt};
    return add_key(p, field, MP_CFG_T_BOOL, &v, 0, 0, NULL, false, description,
                   NULL, NULL, false, false);
}

static bool supports(const mp_persona_t* p, const char* service)
{
    const mp_brand_t* brand = mp_brand_find(p ? p->brand_id : NULL);
    return brand && mp_brand_behavior(brand, service);
}

static uint32_t default_service_port(const char* service)
{
    if (strcmp(service, "telnet") == 0)
        return 23;
    if (strcmp(service, "ssh") == 0 || strcmp(service, "sshd") == 0)
        return 22;
    if (strcmp(service, "ftpd") == 0)
        return 21;
    return 80;
}

static esp_err_t register_persona(const mp_persona_t* p)
{
    esp_err_t err;
    if (!p->cfg_ns || !p->minimal_service) {
        return ESP_ERR_INVALID_ARG;
    }
    if ((err = add_str(p, "preset", "recommended", false, "Base service preset",
                       s_presets, NULL, false)) != ESP_OK ||
        (err = add_str(p, "host", p->hostname, false, "Persona hostname", NULL,
                       valid_hostname, false)) != ESP_OK ||
        (err = add_str(p, "wire", p->wire ? p->wire : "", false,
                       "Wire/fingerprint profile (empty = automatic)", NULL,
                       valid_wire, true)) != ESP_OK ||
        (err = add_str(p, "net", "", false,
                       "Primary exposure: wifi, eth or both (empty = global)",
                       s_net_options, NULL, true)) != ESP_OK ||
        (err = add_str(p, "wmac", "", false,
                       "WiFi MAC default for this primary persona", NULL,
                       valid_mac_or_empty, true)) != ESP_OK ||
        (err = add_str(p, "emac", "", false,
                       "Ethernet MAC default for this primary persona", NULL,
                       valid_mac_or_empty, true)) != ESP_OK) {
        return err;
    }

    /* Legacy brand[/behaviour] providers and identity-independent
     * implementation[@version] releases share the four canonical slots.
     * Empty keeps a built-in profile's native behaviour. */
    static bool (*const provider_validators[])(const mp_cfg_value_t*) = {
        valid_telnet_provider, valid_http_provider, valid_ssh_provider,
        valid_ftp_provider,
    };
    for (size_t i = 0; i < sizeof(s_service_kinds) / sizeof(s_service_kinds[0]);
         i++) {
        const char* kind = s_service_kinds[i];
        if ((err = add_str(p, kind, "", false,
                           "Service brand[/behaviour] or implementation[@version]",
                           NULL, provider_validators[i], true)) != ESP_OK) {
            return err;
        }
        char field[24];
        snprintf(field, sizeof(field), "%s.port", kind);
        if ((err = add_u32(p, field, kind_default_port(kind), 1, 65535,
                           "Cross-brand service listen port", "port")) != ESP_OK) {
            return err;
        }
    }

    /* Four bounded extra service slots per persona. Unlike the canonical
     * keys above, these are not indexed by protocol kind, so two HTTP or SSH
     * instances can coexist on different ports. */
    for (size_t i = 1; i <= 4; i++) {
        char field[24];
        snprintf(field, sizeof(field), "s%u", (unsigned)i);
        if ((err = add_str(p, field, "", false,
                           "Extra service: implementation[@version]", NULL,
                           valid_extra_service, true)) != ESP_OK) {
            return err;
        }
        snprintf(field, sizeof(field), "s%u.port", (unsigned)i);
        if ((err = add_u32(p, field, 0, 0, 65535,
                           "Extra service port (0 = release default)",
                           "port")) != ESP_OK) {
            return err;
        }
    }

    static const char* const services[] = {"telnet", "http", "httpd",
                                           "ssh",    "sshd", "ftpd"};
    for (size_t i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
        const char* svc = services[i];
        if (p->dynamic || !supports(p, svc)) {
            continue;
        }
        char field[24];
        snprintf(field, sizeof(field), "on.%s", svc);
        if ((err = add_bool(p, field, mp_persona_has_service(p, svc),
                            "Enable this service")) != ESP_OK) {
            return err;
        }
        snprintf(field, sizeof(field), "port.%s", svc);
        if ((err = add_u32(p, field, default_service_port(svc), 1, 65535,
                           "Service listen port", "port")) != ESP_OK) {
            return err;
        }
    }

    if (p->dynamic || supports(p, "telnet")) {
        if ((err = add_str(p, "tn.banner", "", false, "Telnet pre-login banner",
                           NULL, NULL, false)) != ESP_OK ||
            (err = add_str(p, "tn.login", "", false, "Telnet username prompt",
                           NULL, NULL, false)) != ESP_OK ||
            (err = add_str(p, "tn.pwprompt", "", false,
                           "Telnet password prompt", NULL, NULL, false)) !=
                ESP_OK ||
            (err = add_str(p, "tn.prompt", "", false, "Telnet shell prompt",
                           NULL, NULL, false)) != ESP_OK ||
            (err = add_u32(p, "tn.retries", 3, 1, 10, "Telnet login attempts",
                           "count")) != ESP_OK) {
            return err;
        }
    }
    if (p->dynamic || supports(p, "ssh") || supports(p, "sshd")) {
        if ((err = add_str(p, "ssh.banner", "", false,
                           "SSH protocol identification", NULL, NULL, true)) !=
                ESP_OK ||
            (err = add_u32(p, "ssh.linger", 0, 0, 60000,
                           "Banner SSH linger (0 = inherit)", "ms")) !=
                ESP_OK) {
            return err;
        }
    }
    if (p->dynamic || supports(p, "http") || supports(p, "httpd")) {
        if ((err = add_str(p, "http.server", "", false, "HTTP Server header",
                           NULL, NULL, true)) != ESP_OK ||
            (err = add_str(p, "http.realm", "", false,
                           "HTTP authentication realm", NULL, NULL, false)) !=
                ESP_OK) {
            return err;
        }
    }
    if (p->dynamic || supports(p, "httpd")) {
        if ((err = add_str(p, "http.name", "", false,
                           "HTTP error-page server name", NULL, NULL, false)) !=
            ESP_OK) {
            return err;
        }
    }
    if (p->dynamic || supports(p, "ftpd")) {
        if ((err = add_str(p, "ftp.version", "", false,
                           "vsFTPd version in greeting", NULL, NULL, true)) !=
                ESP_OK ||
            (err = add_u32(p, "ftp.maxcli", 6, 1, 32, "FTP global client limit",
                           "count")) != ESP_OK ||
            (err = add_u32(p, "ftp.maxip", 4, 1, 32,
                           "FTP per-source client limit", "count")) != ESP_OK) {
            return err;
        }
    }
    if ((err = add_str(p, "cred.root", "", true,
                       "Persona root password (empty = inherit)", NULL, NULL,
                       true)) != ESP_OK ||
        (err = add_str(p, "cred.admin", "", true,
                       "Persona admin password (empty = inherit)", NULL, NULL,
                       true)) != ESP_OK) {
        return err;
    }
    return ESP_OK;
}

esp_err_t mp_persona_cfg_init(void)
{
    for (size_t i = 0; i < mp_persona_count(); i++) {
        esp_err_t err = register_persona(mp_persona_by_index(i));
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}

const char* mp_persona_cfg_str(const mp_persona_t* p, const char* field,
                               const char* fallback, char* buf, size_t cap)
{
    char key[MP_CFG_KEY_MAX + 1];
    /* Callers frequently ignore the return value and read @p buf. Keep it
     * valid and NUL-terminated even when the effective value is the fallback
     * or the fallback is an empty string. */
    if (buf && cap) {
        snprintf(buf, cap, "%s", fallback ? fallback : "");
    }
    if (mp_persona_cfg_key(p, field, key, sizeof(key)) &&
        mp_cfg_is_overridden(key)) {
        mp_cfg_str(key, buf, cap);
        if (buf[0]) {
            return buf;
        }
    }
    return fallback;
}

uint32_t mp_persona_cfg_u32(const mp_persona_t* p, const char* field,
                            uint32_t fallback)
{
    char key[MP_CFG_KEY_MAX + 1];
    return mp_persona_cfg_key(p, field, key, sizeof(key)) &&
                   mp_cfg_is_overridden(key)
               ? mp_cfg_u32(key, fallback)
               : fallback;
}

bool mp_persona_cfg_bool(const mp_persona_t* p, const char* field,
                         bool fallback)
{
    char key[MP_CFG_KEY_MAX + 1];
    return mp_persona_cfg_key(p, field, key, sizeof(key)) &&
                   mp_cfg_is_overridden(key)
               ? mp_cfg_bool(key, fallback)
               : fallback;
}

const char* mp_persona_preset(const mp_persona_t* p, char* buf, size_t cap)
{
    return mp_persona_cfg_str(p, "preset", "recommended", buf, cap);
}

esp_err_t mp_persona_apply_preset(const mp_persona_t* p, const char* preset,
                                  const char* src)
{
    if (!p || !preset) {
        return ESP_ERR_INVALID_ARG;
    }
    bool valid = false;
    for (size_t i = 0; s_presets[i]; i++) {
        if (strcmp(preset, s_presets[i]) == 0) {
            valid = true;
        }
    }
    if (!valid) {
        return ESP_ERR_INVALID_ARG;
    }
    char key[MP_CFG_KEY_MAX + 1];
    if (!mp_persona_cfg_key(p, "preset", key, sizeof(key))) {
        return ESP_ERR_INVALID_ARG;
    }
    mp_cfg_value_t v = {0};
    snprintf(v.u.str, sizeof(v.u.str), "%s", preset);
    return mp_cfg_set(key, &v, src) == 0 ? ESP_OK : ESP_FAIL;
}

bool mp_persona_service_enabled(const mp_persona_t* p, const char* service)
{
    if (!p || !service || !supports(p, service)) {
        return false;
    }
    char field[24];
    snprintf(field, sizeof(field), "on.%s", service);
    char key[MP_CFG_KEY_MAX + 1];
    if (mp_persona_cfg_key(p, field, key, sizeof(key)) &&
        mp_cfg_is_overridden(key)) {
        return mp_cfg_bool(key, false);
    }

    char preset_buf[16];
    const char* preset = mp_persona_preset(p, preset_buf, sizeof(preset_buf));
    if (strcmp(preset, "full") == 0) {
        /* Prefer the real mp_xport implementations over legacy fallbacks. */
        if (strcmp(service, "http") == 0 && supports(p, "httpd"))
            return false;
        if (strcmp(service, "ssh") == 0 && supports(p, "sshd"))
            return false;
        return true;
    }
    if (strcmp(preset, "minimal") == 0) {
        return strcmp(service, p->minimal_service) == 0;
    }
    return mp_persona_has_service(p, service);
}

uint16_t mp_persona_service_port(const mp_persona_t* p, const char* service,
                                 uint16_t fallback)
{
    char field[24];
    snprintf(field, sizeof(field), "port.%s", service ? service : "");
    char scoped[MP_CFG_KEY_MAX + 1];
    if (mp_persona_cfg_key(p, field, scoped, sizeof(scoped)) &&
        mp_cfg_is_overridden(scoped)) {
        uint32_t port = mp_cfg_u32(scoped, fallback);
        return port >= 1 && port <= 65535 ? (uint16_t)port : fallback;
    }
    const char* legacy = service;
    if (service && strcmp(service, "httpd") == 0)
        legacy = "http";
    if (service && strcmp(service, "sshd") == 0)
        legacy = "ssh";
    if (service && strcmp(service, "ftpd") == 0)
        legacy = "ftp";
    char key[24];
    snprintf(key, sizeof(key), "port.%s", legacy ? legacy : "");
    uint32_t port = mp_cfg_u32(key, fallback);
    return port >= 1 && port <= 65535 ? (uint16_t)port : fallback;
}

const char* mp_persona_hostname(const mp_persona_t* p, char* buf, size_t cap)
{
    return mp_persona_cfg_str(p, "host", p ? p->hostname : NULL, buf, cap);
}

const char* mp_persona_wire(const mp_persona_t* p, char* buf, size_t cap)
{
    return mp_persona_cfg_str(p, "wire", p ? p->wire : NULL, buf, cap);
}

const char* mp_persona_service_provider(const mp_persona_t* p, const char* kind,
                                        char* buf, size_t cap)
{
    return mp_persona_cfg_str(p, kind, "", buf, cap);
}

uint16_t mp_persona_kind_port(const mp_persona_t* p, const char* kind,
                              uint16_t fallback)
{
    char field[24], key[MP_CFG_KEY_MAX + 1];
    snprintf(field, sizeof(field), "%s.port", kind ? kind : "");
    if (!mp_persona_cfg_key(p, field, key, sizeof(key)) ||
        !mp_cfg_is_overridden(key)) {
        return fallback;
    }
    uint32_t port = mp_cfg_u32(key, fallback);
    return port >= 1 && port <= 65535 ? (uint16_t)port : fallback;
}

const char* mp_persona_net_scope(const mp_persona_t* p, char* buf, size_t cap)
{
    return mp_persona_cfg_str(p, "net", "", buf, cap);
}

const char* mp_persona_net_mac(const mp_persona_t* p, bool wifi, char* buf,
                               size_t cap)
{
    return mp_persona_cfg_str(p, wifi ? "wmac" : "emac", "", buf, cap);
}

const char* mp_persona_credential(const mp_persona_t* p, const char* user,
                                  const char* fallback, char* buf, size_t cap)
{
    char field[24], key[MP_CFG_KEY_MAX + 1];
    snprintf(field, sizeof(field), "cred.%.15s", user ? user : "");
    if (mp_persona_cfg_key(p, field, key, sizeof(key)) &&
        mp_cfg_is_overridden(key)) {
        mp_cfg_str(key, buf, cap);
        if (buf[0]) {
            return buf;
        }
    }

    snprintf(key, sizeof(key), "cred.%.10s", user ? user : "");
    if (mp_cfg_is_overridden(key)) {
        mp_cfg_str(key, buf, cap);
        return buf; /* preserve legacy empty-override behaviour */
    }
    return fallback;
}

bool mp_persona_creds_match(const mp_persona_t* p, const mp_cred_t* creds,
                            uint8_t n, const char* user, const char* pass)
{
    if (!user || !pass) {
        return false;
    }
    char pw[MP_CFG_STR_MAX + 1];
    const char* configured =
        mp_persona_credential(p, user, NULL, pw, sizeof(pw));
    if (configured) {
        return configured[0] && strcmp(configured, pass) == 0;
    }
    return mp_creds_match(creds, n, user, pass);
}
