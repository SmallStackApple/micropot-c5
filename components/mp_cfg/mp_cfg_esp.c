/*
 * NVS storage backend for mp_cfg (namespace "mpc") + component init.
 *
 * The audit hook is installed by mp_log (it owns the event pipeline);
 * keeping it out of here avoids a circular component dependency.
 *
 * Flash reads/writes may disable the cache while the SPI flash bus is in
 * use. On ESP32-C5 that is incompatible with tasks whose stack lives in
 * PSRAM, which includes every stack419 service connection. Route all NVS
 * access through one internal-RAM worker task so callers never touch flash
 * (and may keep using PSRAM stacks) while the worker serialises requests.
 */
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"

#include "mp_cfg.h"

static const char *TAG = "mp_cfg";

#define CFG_NVS_TASK_STACK 4096
#define CFG_NVS_TASK_PRIO  5
#define CFG_NVS_QUEUE_LEN  8

typedef enum {
    CFG_NVS_OP_LOAD = 1,
    CFG_NVS_OP_SAVE,
    CFG_NVS_OP_ERASE,
    CFG_NVS_OP_ERASE_ALL,
} cfg_nvs_op_t;

typedef struct {
    cfg_nvs_op_t     op;
    char             key[MP_CFG_KEY_MAX + 1];
    mp_cfg_type_t    type;
    mp_cfg_value_t   value;
    int              result;
    SemaphoreHandle_t done;
} cfg_nvs_req_t;

static nvs_handle_t s_nvs;
static QueueHandle_t s_nvs_queue;
static bool s_nvs_worker;

static int nvs_load_direct(const char *key, mp_cfg_type_t type,
                           mp_cfg_value_t *out)
{
    esp_err_t err;
    switch (type) {
    case MP_CFG_T_STR:
    case MP_CFG_T_IP: {
        size_t len = sizeof(out->u.str);
        err = nvs_get_str(s_nvs, key, out->u.str, &len);
        break;
    }
    case MP_CFG_T_U32:
        err = nvs_get_u32(s_nvs, key, &out->u.u32);
        break;
    case MP_CFG_T_BOOL: {
        uint8_t b = 0;
        err = nvs_get_u8(s_nvs, key, &b);
        out->u.b = b != 0;
        break;
    }
    default:
        return -1;
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return 0;
    }
    return err == ESP_OK ? 1 : -1;
}

static int nvs_save_direct(const char *key, mp_cfg_type_t type,
                           const mp_cfg_value_t *v)
{
    esp_err_t err;
    switch (type) {
    case MP_CFG_T_STR:
    case MP_CFG_T_IP:
        err = nvs_set_str(s_nvs, key, v->u.str);
        break;
    case MP_CFG_T_U32:
        err = nvs_set_u32(s_nvs, key, v->u.u32);
        break;
    case MP_CFG_T_BOOL:
        err = nvs_set_u8(s_nvs, key, v->u.b ? 1 : 0);
        break;
    default:
        return -1;
    }
    if (err != ESP_OK) {
        return -1;
    }
    return nvs_commit(s_nvs) == ESP_OK ? 0 : -1;
}

static int nvs_erase_one_direct(const char *key)
{
    esp_err_t err = nvs_erase_key(s_nvs, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return 0;
    }
    if (err != ESP_OK) {
        return -1;
    }
    return nvs_commit(s_nvs) == ESP_OK ? 0 : -1;
}

static int nvs_erase_all_direct(void)
{
    if (nvs_erase_all(s_nvs) != ESP_OK) {
        return -1;
    }
    return nvs_commit(s_nvs) == ESP_OK ? 0 : -1;
}

static int nvs_exec(cfg_nvs_req_t *req)
{
    switch (req->op) {
    case CFG_NVS_OP_LOAD:
        return nvs_load_direct(req->key, req->type, &req->value);
    case CFG_NVS_OP_SAVE:
        return nvs_save_direct(req->key, req->type, &req->value);
    case CFG_NVS_OP_ERASE:
        return nvs_erase_one_direct(req->key);
    case CFG_NVS_OP_ERASE_ALL:
        return nvs_erase_all_direct();
    default:
        return -1;
    }
}

static void nvs_worker_task(void *arg)
{
    (void)arg;
    cfg_nvs_req_t *req;
    for (;;) {
        if (xQueueReceive(s_nvs_queue, &req, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        req->result = nvs_exec(req);
        xSemaphoreGive(req->done);
    }
}

/* Runs the request on the internal-RAM worker, or directly before the
 * worker exists (or if allocating its queue/task failed). The completion
 * semaphore is static on the caller's stack because the caller blocks until
 * the worker has copied the result back. */
static int nvs_call(cfg_nvs_req_t *req)
{
    if (!s_nvs_worker) {
        return nvs_exec(req);
    }
    StaticSemaphore_t done_buf;
    req->done = xSemaphoreCreateBinaryStatic(&done_buf);
    req->result = -1;
    if (xQueueSend(s_nvs_queue, &req, portMAX_DELAY) != pdTRUE) {
        return -1;
    }
    xSemaphoreTake(req->done, portMAX_DELAY);
    return req->result;
}

static void fill_req(cfg_nvs_req_t *req, cfg_nvs_op_t op, const char *key,
                     mp_cfg_type_t type)
{
    memset(req, 0, sizeof(*req));
    req->op = op;
    req->type = type;
    if (key) {
        snprintf(req->key, sizeof(req->key), "%s", key);
    }
}

static int nvs_load(const char *key, mp_cfg_type_t type, mp_cfg_value_t *out)
{
    cfg_nvs_req_t req;
    fill_req(&req, CFG_NVS_OP_LOAD, key, type);
    int r = nvs_call(&req);
    if (r == 1) {
        *out = req.value;
    }
    return r;
}

static int nvs_save(const char *key, mp_cfg_type_t type,
                    const mp_cfg_value_t *v)
{
    cfg_nvs_req_t req;
    fill_req(&req, CFG_NVS_OP_SAVE, key, type);
    req.value = *v;
    return nvs_call(&req);
}

static int nvs_erase_one(const char *key)
{
    cfg_nvs_req_t req;
    fill_req(&req, CFG_NVS_OP_ERASE, key, MP_CFG_T_STR);
    return nvs_call(&req);
}

static int nvs_erase_all_keys(void)
{
    cfg_nvs_req_t req;
    fill_req(&req, CFG_NVS_OP_ERASE_ALL, NULL, MP_CFG_T_STR);
    return nvs_call(&req);
}

static const mp_cfg_storage_t s_nvs_store = {
    .load = nvs_load,
    .save = nvs_save,
    .erase = nvs_erase_one,
    .erase_all = nvs_erase_all_keys,
};

static void *cfg_slot_alloc(size_t bytes)
{
    /* The 512-slot table is large but cold. Keep it out of internal SRAM so
     * WiFi/listener heaps retain headroom; fall back if PSRAM is absent. */
    void *p = heap_caps_calloc(1, bytes,
                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) {
        ESP_LOGW(TAG, "config table PSRAM allocation failed; using internal RAM");
        p = heap_caps_calloc(1, bytes,
                             MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    return p;
}

esp_err_t mp_cfg_init(void)
{
    mp_cfg_set_allocator(cfg_slot_alloc);
    esp_err_t err = nvs_open("mpc", NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return err;
    }
    s_nvs_queue = xQueueCreate(CFG_NVS_QUEUE_LEN, sizeof(cfg_nvs_req_t *));
    if (s_nvs_queue &&
        xTaskCreate(nvs_worker_task, "mp_cfg", CFG_NVS_TASK_STACK, NULL,
                    CFG_NVS_TASK_PRIO, NULL) == pdPASS) {
        s_nvs_worker = true;
    } else {
        if (s_nvs_queue) {
            vQueueDelete(s_nvs_queue);
            s_nvs_queue = NULL;
        }
        ESP_LOGW(TAG, "NVS worker unavailable; using direct storage calls");
    }
    mp_cfg_use_storage(&s_nvs_store);
    return ESP_OK;
}
