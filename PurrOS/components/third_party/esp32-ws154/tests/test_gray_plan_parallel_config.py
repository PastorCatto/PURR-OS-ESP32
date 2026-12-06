#!/usr/bin/env python3
"""Check that the parallel planner's worker stack, priorities and cores come from its configuration."""
from host_build import run

CODE = r'''
#define ESP_PLATFORM 1
#include <assert.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host_fakes.h"

typedef struct { char name[16]; uint32_t stack; unsigned priority; int core; } created_task_t;
static created_task_t tasks[8];
static unsigned task_count;

static BaseType_t record_task(TaskFunction_t function, const char *name, uint32_t stack, void *argument,
                              UBaseType_t priority, TaskHandle_t *handle, int core)
{
    (void)function; (void)argument;
    created_task_t *task=&tasks[task_count++];
    *task=(created_task_t){.stack=stack,.priority=priority,.core=core};
    strcpy(task->name,name);
    *handle=(TaskHandle_t)task;
    return pdPASS;
}
static void forget_task(TaskHandle_t task) { (void)task; }
#define xTaskCreatePinnedToCore record_task
#define vTaskDelete forget_task
#include "gray_plan_parallel.c"

static const created_task_t *task_named(const char *name)
{
    for(unsigned k=task_count;k--;) if(!strcmp(tasks[k].name,name)) return &tasks[k];
    assert(!"task not created");
    return NULL;
}

static void expect(const char *name, uint32_t stack, unsigned priority, int core)
{
    const created_task_t *task=task_named(name);
    assert(task->stack==stack && task->priority==priority && task->core==core);
}

static gray_plan_t plan;
static uint8_t masks[4][GRAY_PIXELS/8];

static bool completion_starts_at(unsigned caller_priority)
{
    host_task_priority=caller_priority;
    bool started=gray_plan_parallel_complete_begin(&plan,masks[0],masks[1],masks[2],masks[3]);
    gray_plan_parallel_complete_join();
    return started;
}

int main(void)
{
    assert(gray_plan_parallel_init());
    expect("gray_parallel",4096,5,1);
    expect("gray_complete",4096,19,0);
    assert(!completion_starts_at(19) && completion_starts_at(20));
    gray_plan_parallel_deinit();

    gray_plan_parallel_config_t config={.stack_bytes=6144,.split_priority=7,.split_core=0,
                                        .complete_priority=12,.complete_core=1};
    assert(gray_plan_parallel_configure(&config));
    assert(gray_plan_parallel_init());
    expect("gray_parallel",6144,7,0);
    expect("gray_complete",6144,12,1);
    assert(!completion_starts_at(12) && completion_starts_at(13));
    assert(!gray_plan_parallel_configure(NULL));
    gray_plan_parallel_deinit();

    assert(gray_plan_parallel_configure(NULL));
    assert(gray_plan_parallel_init());
    expect("gray_parallel",4096,5,1);
    expect("gray_complete",4096,19,0);
    gray_plan_parallel_deinit();
    return 0;
}
'''

run(CODE, modules=('gray_plan.c', 'game_view.c'))
print('gray_plan_parallel config test passed')
