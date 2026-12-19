/*
 * Transport core: active backend pointer plus the global session budget
 * shared by every backend.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_err.h"
#include "mp_xport.h"

#include "sdkconfig.h"

static const mp_xport_backend_t *s_backend = &mp_xport_lwip;

static portMUX_TYPE       s_budget_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t           s_active;
static uint32_t           s_accepted;
static uint32_t           s_overloads;
static mp_overload_hook_t s_overload_hook;

void mp_xport_use(const mp_xport_backend_t *backend)
{
    if (backend) {
        s_backend = backend;
    }
}

const char *mp_xport_backend_name(void)
{
    return s_backend->name;
}

esp_err_t mp_xport_listen(const mp_listener_cfg_t *cfg)
{
    if (!cfg || !cfg->handler) {
        return ESP_ERR_INVALID_ARG;
    }
    const mp_xport_backend_t *b = cfg->xport ? cfg->xport : s_backend;
    return b->listen(cfg);
}

bool mp_xport_budget_take(void)
{
    bool ok;
    portENTER_CRITICAL(&s_budget_lock);
    ok = s_active < CONFIG_MICROPOT_MAX_SESSIONS;
    if (ok) {
        s_active++;
        s_accepted++;
    }
    portEXIT_CRITICAL(&s_budget_lock);
    return ok;
}

void mp_xport_budget_give(void)
{
    portENTER_CRITICAL(&s_budget_lock);
    if (s_active) {
        s_active--;
    }
    portEXIT_CRITICAL(&s_budget_lock);
}

uint32_t mp_xport_active(void)
{
    return s_active;
}

void mp_xport_stats(uint32_t *active, uint32_t *accepted,
                    uint32_t *overloads)
{
    portENTER_CRITICAL(&s_budget_lock);
    if (active) {
        *active = s_active;
    }
    if (accepted) {
        *accepted = s_accepted;
    }
    if (overloads) {
        *overloads = s_overloads;
    }
    portEXIT_CRITICAL(&s_budget_lock);
}

void mp_xport_set_overload_hook(mp_overload_hook_t hook)
{
    s_overload_hook = hook;
}

void mp_xport_report_overload(const char *service, uint16_t port)
{
    portENTER_CRITICAL(&s_budget_lock);
    s_overloads++;
    portEXIT_CRITICAL(&s_budget_lock);
    if (s_overload_hook) {
        s_overload_hook(service, port);
    }
}

/* ------------------------------------------------ PSRAM-stack task reaper */

#define MP_REAPER_TASK_STACK 3072
#define MP_REAPER_TASK_PRIO  6
#define MP_REAPER_QUEUE_LEN  16

static QueueHandle_t s_reap_queue;

static void task_reaper(void *arg)
{
    (void)arg;
    TaskHandle_t dead;
    for (;;) {
        if (xQueueReceive(s_reap_queue, &dead, portMAX_DELAY) != pdTRUE ||
            dead == NULL) {
            continue;
        }
        /* Non-self deletion frees the static stack + TCB synchronously
         * without creating a temporary cleanup task or relying on IDLE. */
        vTaskDeleteWithCaps(dead);
    }
}

esp_err_t mp_xport_init(void)
{
    if (s_reap_queue) {
        return ESP_OK;
    }
    QueueHandle_t q = xQueueCreate(MP_REAPER_QUEUE_LEN, sizeof(TaskHandle_t));
    if (!q) {
        return ESP_ERR_NO_MEM;
    }
    /* Publish before spawning: the higher-priority reaper may run as soon as
     * xTaskCreate returns (or even before it returns) and reads this global. */
    s_reap_queue = q;
    if (xTaskCreate(task_reaper, "mp_reap", MP_REAPER_TASK_STACK, NULL,
                    MP_REAPER_TASK_PRIO, NULL) != pdPASS) {
        s_reap_queue = NULL;
        vQueueDelete(q);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void mp_xport_task_exit(void)
{
    if (!s_reap_queue && mp_xport_init() != ESP_OK) {
        /* No reaper: fall back to the kernel helper. */
        vTaskDeleteWithCaps(NULL);
    }
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    while (xQueueSend(s_reap_queue, &self, portMAX_DELAY) != pdTRUE) {
    }
    /* The reaper runs above connection-task priority and deletes us. */
    for (;;) {
        vTaskSuspend(NULL);
    }
}
