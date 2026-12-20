/* purr_mem_plat: see purr_mem_plat.h. */
#include "purr_mem_plat.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define FAST_FLOOR 16384u         /* the loader's INTERNAL_RESERVE: never give away the last of the fast RAM */
#define NOBULK_MAX 4096u          /* tier B: a bulk request up to this size is served from fast RAM, a bigger one is refused so the caller streams */

static const char *TAG = "mem";
static purr_mem_t s_mem;
static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;
static int s_up;

static void *raw_alloc(purr_mem_class_t c, size_t n)
{
    switch (c) {
    case PURR_MEM_BULK:
        return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    case PURR_MEM_DMA:
        return heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    default:
        return heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
}

static void raw_free(void *p)
{
    heap_caps_free(p);
}

static size_t raw_avail(purr_mem_class_t c)
{
    return heap_caps_get_free_size(c == PURR_MEM_BULK ? (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

/* Runs before the scheduler starts (a static mutex needs no running kernel), so no caller can meet it half made. */
__attribute__((constructor)) static void mem_ctor(void)
{
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
}

static void ensure(void)
{
    if (s_up) {
        return;
    }
    purr_mem_ops_t ops = {raw_alloc, raw_free, raw_avail, heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0};
    purr_mem_policy_t pol = {FAST_FLOOR, NOBULK_MAX};
    purr_mem_init(&s_mem, &ops, &pol);
    s_up = 1;
}

void *purr_mem_sys_alloc(purr_mem_class_t cls, size_t n, const char *tag)
{
    int err = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ensure();
    void *p = purr_mem_alloc(&s_mem, cls, n, purr_mem_tag(&s_mem, tag), &err);
    xSemaphoreGive(s_lock);
    if (!p) {
        ESP_LOGD(TAG, "%s: %u bytes of class %d refused: %s", tag ? tag : "?", (unsigned)n, (int)cls, purr_mem_err_str(err));
    }
    return p;
}

void purr_mem_sys_free(void *p)
{
    if (!p) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ensure();
    purr_mem_free(&s_mem, p);
    xSemaphoreGive(s_lock);
}

void purr_mem_sys_limit(const char *tag, size_t limit)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ensure();
    purr_mem_set_limit(&s_mem, purr_mem_tag(&s_mem, tag), limit);
    xSemaphoreGive(s_lock);
}

size_t purr_mem_sys_report(char *buf, size_t cap)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ensure();
    size_t n = purr_mem_report(&s_mem, buf, cap);
    xSemaphoreGive(s_lock);
    return n;
}

size_t purr_mem_sys_window(size_t want, size_t min)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ensure();
    size_t w = purr_mem_window(&s_mem, want, min);
    xSemaphoreGive(s_lock);
    return w;
}
