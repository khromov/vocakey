#pragma once
/* A task whose stack lives in PSRAM, so that internal RAM, the pool this board
 * runs short of first, keeps it. ESP-IDF's xTaskCreatePinnedToCoreWithCaps()
 * puts the stack where it is told and the task's control block in internal RAM
 * (pvPortMalloc), where the scheduler and the interrupt handlers that notify the
 * task need it.
 *
 * Only for a task that NEVER starts a flash operation, itself or through what
 * it calls: no NVS (reads included), esp_partition, spi_flash / esp_flash, OTA.
 * Those turn the flash cache off, and PSRAM is reached through that cache:
 * spi_flash asserts esp_task_stack_is_sane_cache_disabled() and the board
 * resets. A flash operation on another task is fine: both cores' schedulers are
 * held while it runs (the other core waits in its IPC task, whose stack is
 * internal), so a task like this one never runs with the cache off. ESP-IDF also
 * refuses light and deep sleep from such a stack (ESP_ERR_NOT_ALLOWED).
 *
 * If PSRAM is short, the stack is internal after all, as xTaskCreatePinnedToCore()
 * would make it: a start never fails for this. For tasks that run for good: one
 * made here must never be deleted with vTaskDelete().
 *
 * Unlike xTaskCreatePinnedToCore(), *out is written only once the task exists,
 * so the task may already have run by then: a task whose handle others wake it
 * by takes its own handle first thing (orient.c). */
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static inline BaseType_t task_create_psram_stack(TaskFunction_t fn, const char *name, uint32_t stack_bytes,
                                                 void *arg, UBaseType_t prio, TaskHandle_t *out,
                                                 BaseType_t core)
{
    if (xTaskCreatePinnedToCoreWithCaps(fn, name, stack_bytes, arg, prio, out, core,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
        return pdPASS;
    }
    ESP_LOGW("psram_task", "%s: no PSRAM for its stack; internal RAM instead", name);
    return xTaskCreatePinnedToCore(fn, name, stack_bytes, arg, prio, out, core);
}
