/* Host tests for persona overlays, presets and legacy fallback precedence. */
#include <stdio.h>
#include <string.h>

#include "mp_cfg.h"
#include "mp_core.h"
#include "mp_stack419.h"
#include "test_util.h"

#define RAM_MAX 256
static struct {
    char key[MP_CFG_KEY_MAX + 1];
    mp_cfg_type_t type;
    mp_cfg_value_t value;
    bool used;
} s_ram[RAM_MAX];

static int ram_find(const char* key)
{
    for (int i = 0; i < RAM_MAX; i++) {
        if (s_ram[i].used && strcmp(s_ram[i].key, key) == 0)
            return i;
    }
    return -1;
}

static int ram_load(const char* key, mp_cfg_type_t type, mp_cfg_value_t* out)
{
    int i = ram_find(key);
    if (i < 0)
        return 0;
    if (s_ram[i].type != type)
        return -1;
    *out = s_ram[i].value;
    return 1;
}

static int ram_save(const char* key, mp_cfg_type_t type,
                    const mp_cfg_value_t* v)
{
    int i = ram_find(key);
    if (i < 0) {
        for (i = 0; i < RAM_MAX && s_ram[i].used; i++) {
        }
        if (i == RAM_MAX)
            return -1;
        snprintf(s_ram[i].key, sizeof(s_ram[i].key), "%s", key);
        s_ram[i].used = true;
    }
    s_ram[i].type = type;
    s_ram[i].value = *v;
    return 0;
}

static int ram_erase(const char* key)
{
    int i = ram_find(key);
    if (i >= 0)
        s_ram[i].used = false;
    return 0;
}

static int ram_erase_all(void)
{
    memset(s_ram, 0, sizeof(s_ram));
    return 0;
}

static const mp_cfg_storage_t s_store = {
    .load = ram_load,
    .save = ram_save,
    .erase = ram_erase,
    .erase_all = ram_erase_all,
};

static int set_text(const char* key, const char* text)
{
    for (size_t i = 0; i < mp_cfg_count(); i++) {
        const mp_cfg_key_t* def = mp_cfg_at(i);
        if (strcmp(def->key, key) == 0) {
            mp_cfg_value_t value;
            if (mp_cfg_parse(def, text, &value) != 0)
                return -2;
            return mp_cfg_set(key, &value, "test");
        }
    }
    return -1;
}

static void seed_text(const char* key, const char* text)
{
    mp_cfg_value_t value = {0};
    snprintf(value.u.str, sizeof(value.u.str), "%s", text);
    CHECK(ram_save(key, MP_CFG_T_STR, &value) == 0);
}

static void seed_bool(const char* key, bool enabled)
{
    mp_cfg_value_t value = {.u.b = enabled};
    CHECK(ram_save(key, MP_CFG_T_BOOL, &value) == 0);
}

const mp_xport_backend_t mp_xport_s419 = {.name = "s419-test"};
const mp_s419_params_t mp_s419_params_linux419 = {
    .ttl = 64,
    .tcp_df = true,
    .tcp_ipid_zero = true,
    .icmp_df = false,
    .mss = 1460,
    .rcv_wnd = 64240,
    .wscale = 6,
    .sack_perm = true,
    .timestamps = false,
    .ecn_mode = 2,
    .tx_cwnd_segs = 8,
    .rto_initial_ms = 1000,
    .rto_min_ms = 200,
    .rto_max_ms = 120000,
    .synack_retries = 5,
    .data_retries = 8,
    .delack_ms = 40,
    .timewait_ms = 60000,
    .finwait2_ms = 60000,
};
static esp_err_t test_wire_init(const void* params)
{
    (void)params;
    return 0;
}
static const mp_wprof_t s_wire = {
    .id = "linux419",
    .init = test_wire_init,
    .params = &mp_s419_params_linux419,
    .xport = &mp_xport_s419,
};

static int behavior_blob;
#define BEHAVIOR(proto) {proto, &behavior_blob}
static const mp_brand_behavior_entry_t s_embedded_behaviors[] = {
    BEHAVIOR("telnet"), BEHAVIOR("http"), BEHAVIOR("ssh"), {NULL, NULL}};
static const mp_brand_behavior_entry_t s_linux_behaviors[] = {
    BEHAVIOR("telnet"), BEHAVIOR("http"), BEHAVIOR("httpd"), BEHAVIOR("ssh"),
    BEHAVIOR("sshd"),   BEHAVIOR("ftpd"), {NULL, NULL}};
static const mp_brand_meta_t s_meta[] = {
    {.id = "hikvision_ipcam"},
    {.id = "tplink_router"},
    {.id = "hp_printer"},
    {.id = "linux_419"},
};
static const mp_brand_t s_brands[] = {
    {.meta = &s_meta[0], .behaviors = s_embedded_behaviors},
    {.meta = &s_meta[1], .behaviors = s_embedded_behaviors},
    {.meta = &s_meta[2], .behaviors = s_embedded_behaviors},
    {.meta = &s_meta[3], .behaviors = s_linux_behaviors},
};

static void test_recommended_defaults(void)
{
    const mp_persona_t* cam = mp_persona_find("ipcam-01");
    const mp_persona_t* lnx = mp_persona_find("linux-419");
    char buf[MP_CFG_STR_MAX + 1], preset[16];
    CHECK(cam && lnx);
    CHECK_STR(mp_persona_preset(cam, preset, sizeof(preset)), "recommended");
    CHECK_STR(mp_persona_hostname(cam, buf, sizeof(buf)), "IPCAM-01");
    CHECK(mp_persona_service_enabled(cam, "http"));
    CHECK(mp_persona_service_enabled(cam, "telnet"));
    CHECK(!mp_persona_service_enabled(cam, "ftpd"));
    CHECK(mp_persona_service_port(cam, "http", 80) == 80);
    CHECK(mp_persona_service_enabled(lnx, "httpd"));
    CHECK(!mp_persona_service_enabled(lnx, "http"));
    CHECK(!mp_persona_service_enabled(lnx, "ssh"));
}

static void test_presets(void)
{
    const mp_persona_t* cam = mp_persona_find("ipcam-01");
    const mp_persona_t* lnx = mp_persona_find("linux-419");
    CHECK(mp_persona_apply_preset(cam, "minimal", "test") == 0);
    CHECK(mp_persona_service_enabled(cam, "http"));
    CHECK(!mp_persona_service_enabled(cam, "telnet"));
    CHECK(!mp_persona_service_enabled(cam, "ssh"));
    CHECK(cam->n_services == 3); /* static recommended table untouched */

    CHECK(mp_persona_apply_preset(lnx, "full", "test") == 0);
    CHECK(mp_persona_service_enabled(lnx, "telnet"));
    CHECK(mp_persona_service_enabled(lnx, "httpd"));
    CHECK(mp_persona_service_enabled(lnx, "sshd"));
    CHECK(mp_persona_service_enabled(lnx, "ftpd"));
    CHECK(!mp_persona_service_enabled(lnx, "http"));
    CHECK(!mp_persona_service_enabled(lnx, "ssh"));
    CHECK(mp_persona_apply_preset(cam, "unknown", "test") != 0);
}

static void test_scoped_precedence_and_identity(void)
{
    const mp_persona_t* cam = mp_persona_find("ipcam-01");
    const mp_persona_t* rtr = mp_persona_find("router-01");
    char buf[MP_CFG_STR_MAX + 1];
    CHECK(set_text("port.http", "8080") == 0);
    CHECK(mp_persona_service_port(cam, "http", 80) == 8080);
    CHECK(mp_persona_service_port(rtr, "http", 80) == 8080);
    CHECK(set_text("cam.port.http", "80") == 0);
    CHECK(mp_persona_service_port(cam, "http", 80) == 80);
    CHECK(mp_persona_service_port(rtr, "http", 80) == 8080);

    CHECK(set_text("cam.host", "CAM-LAB") == 0);
    CHECK_STR(mp_persona_hostname(cam, buf, sizeof(buf)), "CAM-LAB");
    CHECK_STR(mp_persona_hostname(rtr, buf, sizeof(buf)), "TP-LINK_WR841N");
    CHECK(set_text("cam.host", "bad host") == -2);
    CHECK(set_text("cam.on.telnet", "false") == 0);
    CHECK(!mp_persona_service_enabled(cam, "telnet"));
}

static void test_scoped_credentials(void)
{
    const mp_persona_t* cam = mp_persona_find("ipcam-01");
    const mp_persona_t* lnx = mp_persona_find("linux-419");
    static const mp_cred_t creds[] = {
        {.user = "root", .pass = "toor"},
        {.user = "admin", .pass = "admin"},
    };
    CHECK(mp_persona_creds_match(lnx, creds, 2, "root", "toor"));
    CHECK(set_text("lnx.cred.root", "linux-secret") == 0);
    CHECK(mp_persona_creds_match(lnx, creds, 2, "root", "linux-secret"));
    CHECK(!mp_persona_creds_match(lnx, creds, 2, "root", "toor"));
    CHECK(set_text("cam.cred.root", "camera-secret") == 0);
    CHECK(mp_persona_creds_match(cam, creds, 2, "root", "camera-secret"));
    CHECK(mp_persona_creds_match(lnx, creds, 2, "root", "linux-secret"));
}

static void test_fingerprint_profiles(void)
{
    const mp_persona_t* cam = mp_persona_find("ipcam-01");
    const mp_persona_t* lnx = mp_persona_find("linux-419");
    const mp_s419_params_t* cam_par = mp_s419_params_for_persona(cam);
    const mp_s419_params_t* lnx_par = mp_s419_params_for_persona(lnx);
    CHECK(cam_par->ttl == 64 && cam_par->tcp_df);
    CHECK(lnx_par->ttl == 64 && lnx_par->rcv_wnd == 64240);
    CHECK(set_text("cam.fp.ttl", "32") == 0);
    CHECK(set_text("cam.fp.df", "false") == 0);
    CHECK(set_text("cam.fp.wnd", "17520") == 0);
    cam_par = mp_s419_params_for_persona(cam);
    lnx_par = mp_s419_params_for_persona(lnx);
    CHECK(cam_par->ttl == 32 && !cam_par->tcp_df && cam_par->rcv_wnd == 17520);
    CHECK(lnx_par->ttl == 64 && lnx_par->tcp_df && lnx_par->rcv_wnd == 64240);
    CHECK(set_text("cam.fp.ttl", "0") == -2);
    CHECK(set_text("cam.fp.ts", "true") ==
          -1); /* not implemented: not registered */

    /* Cross-field rejection falls back to the complete base profile rather
     * than leaving a partially inconsistent set of timers on the wire. */
    CHECK(set_text("cam.fp.rtomin", "2000") == 0);
    cam_par = mp_s419_params_for_persona(cam);
    CHECK(cam_par->ttl == 64 && cam_par->rto_min_ms == 200);
    CHECK(mp_cfg_unset("cam.fp.rtomin", "test") == 0);
    cam_par = mp_s419_params_for_persona(cam);
    CHECK(cam_par->ttl == 32 && cam_par->rto_min_ms == 200);
}

static esp_err_t fake_start(mp_service_t* svc) { (void)svc; return ESP_OK; }
static const mp_service_ops_t s_fake_ops[] = {
    {.name = "telnet", .default_port = 23, .start = fake_start},
    {.name = "http", .default_port = 80, .start = fake_start},
    {.name = "httpd", .default_port = 80, .start = fake_start},
    {.name = "ssh", .default_port = 22, .start = fake_start},
    {.name = "sshd", .default_port = 22, .start = fake_start},
    {.name = "ftpd", .default_port = 21, .start = fake_start},
};

/* Registry links these; resolution does not need a vdev table. */
size_t mp_vdev_count(void) { return 0; }
const mp_vdev_t* mp_vdev_at(size_t index) { (void)index; return NULL; }

static void test_registry_resolution(void)
{
    const mp_persona_t* cam = mp_persona_find("ipcam-01");
    const mp_persona_t* lnx = mp_persona_find("linux-419");
    const mp_persona_t* lab = mp_persona_find("lab-01");
    mp_registry_binding_t b;

    CHECK(mp_registry_resolve_service(cam, "http", &b));
    CHECK_STR(b.ops->name, "http");
    CHECK_STR(b.brand->meta->id, "hikvision_ipcam");
    CHECK(!mp_registry_resolve_service(cam, "ftp", &b));

    CHECK(mp_registry_resolve_service(lnx, "http", &b));
    CHECK_STR(b.ops->name, "httpd");
    CHECK(mp_registry_resolve_service(lnx, "ssh", &b));
    CHECK_STR(b.ops->name, "sshd");

    CHECK(mp_registry_resolve_service(lab, "http", &b));
    CHECK_STR(b.ops->name, "http");
    CHECK_STR(b.brand->meta->id, "hikvision_ipcam");
    CHECK(b.port == 8081);
    CHECK(mp_registry_resolve_service(lab, "ssh", &b));
    CHECK_STR(b.ops->name, "sshd");
    CHECK_STR(b.brand->meta->id, "linux_419");
    CHECK(!mp_registry_resolve_service(lab, "ftp", &b));

    CHECK(set_text("u1.ftp", "linux_419") == 0);
    CHECK(mp_registry_resolve_service(lab, "ftp", &b));
    CHECK_STR(b.ops->name, "ftpd");
    CHECK(b.port == 21);
}

static void test_service_instances_and_versions(void)
{
    const mp_persona_t* lab = mp_persona_find("lab-01");
    mp_registry_binding_t b;
    CHECK(!mp_registry_resolve_service_at(lab, 4, &b));
    CHECK(set_text("u1.s1", "apache@2.4.49") == 0);
    CHECK(set_text("u1.s1.port", "8082") == 0);
    CHECK(mp_registry_resolve_service_at(lab, 4, &b));
    CHECK_STR(b.kind, "http");
    CHECK_STR(b.release->id, "apache");
    CHECK_STR(b.release->version, "2.4.49");
    CHECK(b.port == 8082 && b.instance == 4);

    /* A second instance of the same protocol kind is independent. */
    CHECK(set_text("u1.s2", "apache@2.4.38") == 0);
    CHECK(set_text("u1.s2.port", "8083") == 0);
    CHECK(mp_registry_resolve_service_at(lab, 5, &b));
    CHECK_STR(b.kind, "http");
    CHECK_STR(b.release->version, "2.4.38");
    CHECK(b.port == 8083 && b.instance == 5);
    CHECK(!mp_registry_resolve_service_at(lab, 8, &b));
    CHECK(set_text("u1.s3", "apache@9.99") == -2);
    CHECK(set_text("u1.ssh", "apache@2.4.38") == -2);
    CHECK(set_text("u1.s3", "openssh") == 0);
    CHECK(mp_registry_resolve_service_at(lab, 6, &b));
    CHECK_STR(b.release->version, "7.9p1"); /* reference version */
    CHECK(b.port == 22);                   /* global/release fallback */
}

static void test_custom_profile_and_providers(void)
{
    const mp_persona_t* lab = mp_persona_find("lab-01");
    CHECK(lab != NULL);
    CHECK(lab && lab->dynamic);
    CHECK(mp_persona_count() == 8);
    CHECK(!mp_persona_find("custom-2")->enabled);
    CHECK(mp_persona_find_enabled("lab-01") == lab);
    CHECK(mp_persona_find_enabled("custom-2") == NULL);
    CHECK(set_text("u1.enable", "true") == 0);
    CHECK(set_text("u1.id", "lab-01") == 0);
    CHECK(mp_persona_staged_enabled("lab-01"));
    CHECK(!mp_persona_staged_enabled("custom-2"));

    char buf[MP_CFG_STR_MAX + 1];
    CHECK_STR(mp_persona_service_provider(lab, "http", buf, sizeof(buf)), "");
    CHECK(set_text("u1.http", "hikvision_ipcam") == 0);
    CHECK_STR(mp_persona_service_provider(lab, "http", buf, sizeof(buf)),
              "hikvision_ipcam");
    CHECK(set_text("u1.http.port", "8081") == 0);
    CHECK(mp_persona_kind_port(lab, "http", 80) == 8081);
    CHECK(set_text("u1.ssh", "linux_419/sshd") == 0);
    CHECK_STR(mp_persona_service_provider(lab, "ssh", buf, sizeof(buf)),
              "linux_419/sshd");
    CHECK(set_text("u1.ssh", "linux_419/httpd") == -2);
    CHECK(set_text("u1.ssh", "missing_brand") == -2);

    CHECK(set_text("u1.net", "eth") == 0);
    CHECK_STR(mp_persona_net_scope(lab, buf, sizeof(buf)), "eth");
    CHECK(set_text("u1.net", "wifi+eth") == -2);
    CHECK(set_text("u1.wmac", "02:11:22:33:44:55") == 0);
    CHECK_STR(mp_persona_net_mac(lab, true, buf, sizeof(buf)),
              "02:11:22:33:44:55");
    CHECK(set_text("u1.wmac", "00:00:00:00:00:00") == -2);
    CHECK(set_text("u1.wmac", "01:11:22:33:44:55") == -2);
    CHECK(set_text("u1.emac", "02:aa:bb:cc:dd:ee") == 0);
    CHECK_STR(mp_persona_net_mac(lab, false, buf, sizeof(buf)),
              "02:aa:bb:cc:dd:ee");
}

int main(void)
{
    mp_cfg_use_storage(&s_store);
    CHECK(mp_wprof_register(&s_wire) == 0);
    for (size_t i = 0; i < sizeof(s_brands) / sizeof(s_brands[0]); i++) {
        CHECK(mp_brand_register(&s_brands[i]) == 0);
    }
    seed_bool("u1.enable", true);
    seed_text("u1.id", "lab-01");
    seed_text("u1.brand", "linux_419");
    CHECK(mp_persona_profiles_init() == 0);
    int persona_init_rc = mp_persona_cfg_init();
    if (persona_init_rc != 0 && mp_cfg_count()) {
        printf("last cfg key: %s\n", mp_cfg_at(mp_cfg_count() - 1)->key);
    }
    CHECK(persona_init_rc == 0);
    printf("persona cfg keys: %u\n", (unsigned)mp_cfg_count());
    CHECK(mp_s419_profiles_init() == 0);
    printf("with fingerprint keys: %u\n", (unsigned)mp_cfg_count());
    static const mp_cfg_key_t global_port = {
        .key = "port.http",
        .type = MP_CFG_T_U32,
        .dflt = {.u.u32 = 80},
        .u32_min = 1,
        .u32_max = 65535,
    };
    CHECK(mp_cfg_register(&global_port, 1) == 0);
    for (size_t i = 0; i < sizeof(s_fake_ops) / sizeof(s_fake_ops[0]); i++) {
        CHECK(mp_registry_register(&s_fake_ops[i],
                                   mp_bind_any(s_fake_ops[i].default_port)) == 0);
    }
    const mp_service_release_t releases[] = {
        {.id = "apache", .kind = "http", .version = "2.4.38",
         .ops = &s_fake_ops[2], .brand = &s_brands[3], .default_port = 80,
         .multi_instance = true},
        {.id = "apache", .kind = "http", .version = "2.4.49",
         .ops = &s_fake_ops[2], .brand = &s_brands[3],
         .behavior = &behavior_blob, .default_port = 80,
         .multi_instance = true},
        {.id = "openssh", .kind = "ssh", .version = "7.9p1",
         .ops = &s_fake_ops[4], .brand = &s_brands[3], .default_port = 22,
         .multi_instance = true},
    };
    for (size_t i = 0; i < sizeof(releases) / sizeof(releases[0]); i++) {
        CHECK(mp_registry_register_release(&releases[i]) == 0);
    }
    CHECK(!mp_registry_release_exists("apache@9.99", "http"));
    CHECK(mp_registry_release_exists("apache", "http"));
    CHECK(!mp_registry_release_exists("apache", "ssh"));

    ram_erase_all();
    mp_cfg_unset_all("test");
    test_recommended_defaults();
    test_presets();
    test_scoped_precedence_and_identity();
    test_scoped_credentials();
    test_fingerprint_profiles();
    test_custom_profile_and_providers();
    test_registry_resolution();
    test_service_instances_and_versions();
    TEST_SUMMARY("test_persona_cfg");
}
