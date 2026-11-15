/*
 * Service registry: a catalog of available service ops plus one runtime
 * instance per (vdev, persona service). Instance backends come from the
 * persona's wire profile; lwIP-backed services only work on the primary
 * address (vaddr 0), packet-engine backends serve aliases too.
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "mp_cfg.h"
#include "mp_persona_cfg.h"
#include "mp_registry.h"
#include "mp_vdev.h"
#include "mp_wprof.h"

static const char *TAG = "mp_registry";

#define MP_MAX_REGISTERED 8
#define MP_MAX_INSTANCES  24

typedef struct {
    const mp_service_ops_t *ops;
    uint16_t                port;
} catalog_t;

static catalog_t     s_catalog[MP_MAX_REGISTERED];
static size_t        s_n_catalog;
static mp_service_t  s_instances[MP_MAX_INSTANCES];
static size_t        s_n_instances;
static const mp_brand_t *s_inited_brands[MP_MAX_INSTANCES];
static size_t        s_n_inited_brands;
static char          s_primary_if[6]; /* lwIP names are at most 5 + NUL */

static const char *const s_service_kinds[] = {
    "telnet", "http", "ssh", "ftp", NULL,
};

const char *const *mp_registry_service_kinds(size_t *count)
{
    if (count) {
        *count = sizeof(s_service_kinds) / sizeof(s_service_kinds[0]) - 1;
    }
    return s_service_kinds;
}

static const char *op_kind(const char *name)
{
    if (!name) return NULL;
    if (strcmp(name, "telnet") == 0) return "telnet";
    if (strcmp(name, "http") == 0 || strcmp(name, "httpd") == 0) return "http";
    if (strcmp(name, "ssh") == 0 || strcmp(name, "sshd") == 0) return "ssh";
    if (strcmp(name, "ftpd") == 0) return "ftp";
    return NULL;
}

static const catalog_t *catalog_by_name(const char *name)
{
    for (size_t i = 0; i < s_n_catalog; i++) {
        if (strcmp(s_catalog[i].ops->name, name) == 0) {
            return &s_catalog[i];
        }
    }
    return NULL;
}

/* Prefer the full transport implementations when a provider offers both a
 * banner/legacy and a real service under the same protocol kind. */
static const char *preferred_impl(const char *kind, size_t index)
{
    if (strcmp(kind, "http") == 0) {
        static const char *const names[] = {"httpd", "http", NULL};
        return names[index];
    }
    if (strcmp(kind, "ssh") == 0) {
        static const char *const names[] = {"sshd", "ssh", NULL};
        return names[index];
    }
    if (strcmp(kind, "ftp") == 0) {
        static const char *const names[] = {"ftpd", NULL};
        return names[index];
    }
    static const char *const names[] = {"telnet", NULL};
    return names[index];
}

static const catalog_t *provider_impl(const mp_brand_t *brand,
                                      const char *kind,
                                      const char *explicit_impl)
{
    if (explicit_impl) {
        const catalog_t *cat = catalog_by_name(explicit_impl);
        const char *actual_kind = cat ? op_kind(cat->ops->name) : NULL;
        if (!cat || !actual_kind || strcmp(actual_kind, kind) != 0 ||
            !mp_brand_behavior(brand, explicit_impl)) {
            return NULL;
        }
        return cat;
    }
    for (size_t i = 0; preferred_impl(kind, i); i++) {
        const char *name = preferred_impl(kind, i);
        if (!mp_brand_behavior(brand, name)) {
            continue;
        }
        const catalog_t *cat = catalog_by_name(name);
        if (cat) {
            return cat;
        }
    }
    return NULL;
}

static const catalog_t *native_impl(const mp_persona_t *persona,
                                    const char *kind)
{
    const catalog_t *best = NULL;
    int best_score = -1;
    char ns[3];
    snprintf(ns, sizeof(ns), "%s", persona->cfg_ns ? persona->cfg_ns : "");
    for (size_t i = 0; i < s_n_catalog; i++) {
        const catalog_t *cat = &s_catalog[i];
        const char *actual_kind = op_kind(cat->ops->name);
        if (!actual_kind || strcmp(actual_kind, kind) != 0 ||
            !mp_persona_service_enabled(persona, cat->ops->name)) {
            continue;
        }
        int score = strcmp(cat->ops->name, preferred_impl(kind, 0)) == 0 ? 1 : 0;
        char key[MP_CFG_KEY_MAX + 1];
        snprintf(key, sizeof(key), "%s.on.%s", ns, cat->ops->name);
        for (size_t k = 0; k < mp_cfg_count(); k++) {
            if (strcmp(mp_cfg_at(k)->key, key) == 0 &&
                mp_cfg_is_overridden(key) && mp_cfg_bool(key, false)) {
                score += 2;
                break;
            }
        }
        if (score > best_score) {
            best = cat;
            best_score = score;
        }
    }
    return best;
}

bool mp_registry_resolve_service(const mp_persona_t *persona, const char *kind,
                                 mp_registry_binding_t *out)
{
    if (!persona || !kind || !out) {
        return false;
    }
    char spec[MP_CFG_STR_MAX + 1];
    mp_persona_service_provider(persona, kind, spec, sizeof(spec));
    const catalog_t *cat = NULL;
    const mp_brand_t *provider = NULL;

    if (spec[0]) {
        char brand_id[32];
        const char *slash = strchr(spec, '/');
        size_t n = slash ? (size_t)(slash - spec) : strlen(spec);
        if (!n || n >= sizeof(brand_id)) {
            ESP_LOGE(TAG, "persona '%s': malformed %s provider '%s'",
                     persona->id, kind, spec);
            return false;
        }
        memcpy(brand_id, spec, n);
        brand_id[n] = '\0';
        provider = mp_brand_find(brand_id);
        if (!provider) {
            ESP_LOGE(TAG, "persona '%s': unknown %s provider brand '%s'",
                     persona->id, kind, brand_id);
            return false;
        }
        cat = provider_impl(provider, kind, slash ? slash + 1 : NULL);
        if (!cat) {
            ESP_LOGE(TAG, "persona '%s': provider '%s' has no %s implementation",
                     persona->id, spec, kind);
            return false;
        }
        char port_key[24];
        snprintf(port_key, sizeof(port_key), "port.%s", kind);
        uint16_t fallback_port = (uint16_t)mp_cfg_u32(port_key, cat->port);
        *out = (mp_registry_binding_t){
            .kind = kind,
            .ops = cat->ops,
            .brand = provider,
            .port = mp_persona_kind_port(persona, kind, fallback_port),
        };
        return true;
    }

    if (persona->dynamic) {
        /* Custom profiles are assembled entirely from provider entries. An
         * empty provider intentionally means "service disabled"; inheriting
         * the base brand's whole preset would make independent composition
         * impossible. */
        return false;
    }
    cat = native_impl(persona, kind);
    if (!cat) {
        return false;
    }
    provider = mp_brand_find(persona->brand_id);
    if (!provider || !mp_brand_behavior(provider, cat->ops->name)) {
        ESP_LOGE(TAG, "persona '%s': base brand '%s' has no '%s' behaviour",
                 persona->id, persona->brand_id, cat->ops->name);
        return false;
    }
    *out = (mp_registry_binding_t){
        .kind = kind,
        .ops = cat->ops,
        .brand = provider,
        .port = mp_persona_service_port(persona, cat->ops->name, cat->port),
    };
    return true;
}

void mp_registry_set_primary_if(const char *if_name)
{
    if (if_name) {
        snprintf(s_primary_if, sizeof(s_primary_if), "%s", if_name);
    } else {
        s_primary_if[0] = '\0';
    }
}

esp_err_t mp_registry_register(const mp_service_ops_t *ops, mp_bind_t bind)
{
    if (!ops || !ops->name || !ops->start) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_n_catalog >= MP_MAX_REGISTERED) {
        return ESP_ERR_NO_MEM;
    }
    s_catalog[s_n_catalog].ops = ops;
    s_catalog[s_n_catalog].port = bind.port;
    s_n_catalog++;
    ESP_LOGI(TAG, "registered service '%s' port %u", ops->name, bind.port);
    return ESP_OK;
}

static esp_err_t brand_init_once(const mp_brand_t *brand)
{
    for (size_t i = 0; i < s_n_inited_brands; i++) {
        if (s_inited_brands[i] == brand) {
            return ESP_OK;
        }
    }
    if (brand->init) {
        esp_err_t err = brand->init(brand);
        if (err != ESP_OK) {
            return err;
        }
    }
    if (s_n_inited_brands < MP_MAX_INSTANCES) {
        s_inited_brands[s_n_inited_brands++] = brand;
    }
    return ESP_OK;
}

/* One instance: resolved service × vdev. A failure skips the instance instead
 * of aborting the boot — a broken persona must not take the others down. */
static void start_instance(const mp_vdev_t *vdev, const mp_persona_t *persona,
                           const mp_registry_binding_t *binding)
{
    if (s_n_instances >= MP_MAX_INSTANCES) {
        ESP_LOGE(TAG, "instance pool exhausted");
        return;
    }
    const mp_brand_t *brand = binding->brand;
    if (!brand) {
        ESP_LOGE(TAG, "persona '%s': no provider for %s",
                 persona->id, binding->kind);
        return;
    }
    if (brand_init_once(brand) != ESP_OK) {
        ESP_LOGE(TAG, "brand '%s' init failed", brand->meta->id);
        return;
    }

    uint16_t port = binding->port;
    for (size_t i = 0; i < s_n_instances; i++) {
        if (s_instances[i].bind.vaddr == vdev->vaddr &&
            s_instances[i].bind.port == port) {
            ESP_LOGE(TAG, "persona '%s': %s provider %s:%u conflicts with %s",
                     persona->id, binding->kind, brand->meta->id, port,
                     s_instances[i].ops->name);
            return;
        }
    }

    mp_service_t *svc = &s_instances[s_n_instances];
    memset(svc, 0, sizeof(*svc));
    svc->ops = binding->ops;
    svc->persona = persona;
    svc->brand = brand;
    svc->bind.vaddr = vdev->vaddr;
    svc->bind.port = port;
    svc->bind.if_name = vdev->vaddr == 0 && s_primary_if[0] ? s_primary_if : NULL;

    esp_err_t err = svc->ops->start(svc);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "service '%s' (%s/%s) on vdev 0x%08lx failed: %s",
                 svc->ops->name, brand->meta->id, binding->kind,
                 (unsigned long)vdev->vaddr, esp_err_to_name(err));
        return;
    }
    svc->started = true;
    s_n_instances++;
    ESP_LOGI(TAG, "service '%s' up: persona '%s' provider '%s' port %u vaddr 0x%08lx",
             svc->ops->name, persona->id, brand->meta->id, svc->bind.port,
             (unsigned long)vdev->vaddr);
}

esp_err_t mp_registry_start_all(void)
{
    for (size_t v = 0; v < mp_vdev_count(); v++) {
        const mp_vdev_t *vdev = mp_vdev_at(v);
        const mp_persona_t *persona = vdev->persona;
        if (!persona) {
            continue;
        }
        for (size_t i = 0; s_service_kinds[i]; i++) {
            mp_registry_binding_t binding;
            if (mp_registry_resolve_service(persona, s_service_kinds[i],
                                            &binding)) {
                start_instance(vdev, persona, &binding);
            }
        }
    }
    return ESP_OK;
}

void mp_registry_stop_all(void)
{
    for (size_t i = 0; i < s_n_instances; i++) {
        mp_service_t *svc = &s_instances[i];
        if (svc->started && svc->ops->stop) {
            svc->ops->stop(svc);
            svc->started = false;
        }
    }
}

const mp_xport_backend_t *mp_service_xport(const mp_service_t *svc)
{
    if (!svc || !svc->persona) {
        return NULL; /* active default backend */
    }
    char wire_buf[MP_CFG_STR_MAX + 1];
    const char *wire = mp_persona_wire(svc->persona, wire_buf, sizeof(wire_buf));
    if (!wire || !wire[0]) {
        return NULL;
    }
    const mp_wprof_t *wp = mp_wprof_find(wire);
    return wp ? wp->xport : NULL;
}

size_t mp_registry_count(void)
{
    return s_n_instances;
}

mp_service_t *mp_registry_at(size_t index)
{
    return index < s_n_instances ? &s_instances[index] : NULL;
}
