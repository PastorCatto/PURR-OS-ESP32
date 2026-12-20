/* purr_systasks.c - see purr_systasks.h. */
#include "purr_systasks.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_private/freertos_debug.h"
#include "purr_mem_plat.h"                 /* TaskSnapshot_t, uxTaskGetSnapshotAll */

/* A task's stack size. The first version asked the heap (heap_caps_get_allocated_size) about each stack's base address; the heap asserts, and the device aborts, when that block is
 * free, and a one-shot task (about twenty of them come and go) can end and have its stack freed between the task list being read and the question being asked. The size now comes
 * from the scheduler's own snapshot (the same call the core dump uses): it reads the task's control block and never touches the heap, so a task that ends in between gives a
 * wrong number for one refresh and nothing worse. */
static uint32_t snap_stack(const TaskSnapshot_t *snap, UBaseType_t nsnap, TaskHandle_t h, const void *base)
{
    for (UBaseType_t i = 0; i < nsnap; i++) {
        if ((TaskHandle_t)snap[i].pxTCB == h) {
            uintptr_t end = (uintptr_t)snap[i].pxEndOfStack, lo = (uintptr_t)base;
            if (end > lo && end - lo < (1u << 20)) {
                return (uint32_t)(end - lo + 1u);
            }
            return 0;
        }
    }
    return 0;
}

int purr_systasks(purr_systask_t *out, int max)
{
    UBaseType_t cap = uxTaskGetNumberOfTasks() + 4;
    TaskStatus_t *st = purr_mem_sys_alloc(PURR_MEM_BULK, cap * sizeof(*st), "systasks");
    if (st == NULL) {
        return 0;
    }
    TaskSnapshot_t *snap = purr_mem_sys_alloc(PURR_MEM_BULK, cap * sizeof(*snap), "systasks");
    UBaseType_t n = uxTaskGetSystemState(st, cap, NULL), tcb_size = 0;
    UBaseType_t nsnap = snap != NULL ? uxTaskGetSnapshotAll(snap, cap, &tcb_size) : 0;
    int k = 0;
    for (UBaseType_t i = 0; i < n; i++) {
        purr_systask_t t;
        memset(&t, 0, sizeof(t));
        strncpy(t.name, st[i].pcTaskName, sizeof(t.name) - 1);
        t.stack = snap_stack(snap, nsnap, st[i].xHandle, st[i].pxStackBase);
        t.spare = (uint32_t)st[i].usStackHighWaterMark * sizeof(StackType_t);
        t.blocked = st[i].eCurrentState == eBlocked || st[i].eCurrentState == eSuspended;
        t.internal = esp_ptr_internal(st[i].pxStackBase) ? 1 : 0;
        int at = k < max ? k : max;                     /* insertion sort, the biggest stack first, and the list is capped */
        while (at > 0 && (out[at - 1].stack < t.stack || (out[at - 1].stack == t.stack && strcmp(out[at - 1].name, t.name) > 0))) {
            if (at < max) {
                out[at] = out[at - 1];
            }
            at--;
        }
        if (at < max) {
            out[at] = t;
            if (k < max) {
                k++;
            }
        }
    }
    purr_mem_sys_free(snap);
    purr_mem_sys_free(st);
    return k;
}

void purr_systasks_totals(uint32_t *stacks, uint32_t *spare, uint32_t *heap_total)
{
    *stacks = *spare = 0;
    *heap_total = (uint32_t)heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    UBaseType_t cap = uxTaskGetNumberOfTasks() + 4;
    TaskStatus_t *st = purr_mem_sys_alloc(PURR_MEM_BULK, cap * sizeof(*st), "systasks");
    if (st == NULL) {
        return;
    }
    TaskSnapshot_t *snap = purr_mem_sys_alloc(PURR_MEM_BULK, cap * sizeof(*snap), "systasks");
    UBaseType_t n = uxTaskGetSystemState(st, cap, NULL), tcb_size = 0;
    UBaseType_t nsnap = snap != NULL ? uxTaskGetSnapshotAll(snap, cap, &tcb_size) : 0;
    for (UBaseType_t i = 0; i < n; i++) {
        if (esp_ptr_internal(st[i].pxStackBase)) {
            *stacks += snap_stack(snap, nsnap, st[i].xHandle, st[i].pxStackBase);
            *spare += (uint32_t)st[i].usStackHighWaterMark * sizeof(StackType_t);
        }
    }
    purr_mem_sys_free(snap);
    purr_mem_sys_free(st);
}

void purr_systasks_fast_ram(uint32_t *free_now, uint32_t *largest, uint32_t *lowest)
{
    *free_now = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    *largest = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    *lowest = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
