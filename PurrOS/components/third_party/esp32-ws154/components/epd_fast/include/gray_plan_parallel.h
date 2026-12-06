#pragma once

#include <stddef.h>
#include "gray_plan.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t stack_bytes; /* each of the two workers */
    unsigned split_priority; /* "gray_parallel": rows 100-199 of every planner call */
    int split_core;
    unsigned complete_priority; /* "gray_complete": rows 0-99 of an async completion */
    int complete_core;
} gray_plan_parallel_config_t;
/* complete_priority 19 sits just below InkBoy's gameplay display task (20): that task preempts the
 * worker the moment SPI/BUSY completes, while the worker still outranks background tasks. */
#define GRAY_PLAN_PARALLEL_CONFIG_DEFAULT \
    {.stack_bytes=4096, .split_priority=5, .split_core=1, .complete_priority=19, .complete_core=0}
/* Applies to the next init. NULL restores the default. False, and nothing changes, while active. */
bool gray_plan_parallel_configure(const gray_plan_parallel_config_t *config);

/* Optional parallel worker. Init may fail when internal RAM is tight, and every planner call then
 * uses the serial path. Call init/deinit on the display task when entering/leaving grayscale. */
bool gray_plan_parallel_init(void);
#ifndef ESP_PLATFORM
/* Lets host tests exercise the serial fallback by making init fail. */
extern bool gray_plan_parallel_host_init_fails;
#endif
void gray_plan_parallel_deinit(void);
/* Zero when inactive; otherwise the context size (worker stack is separate). */
size_t gray_plan_parallel_acceleration_bytes(void);
bool gray_plan_parallel_active(void);

void gray_plan_parallel_seed(gray_plan_t *p, const uint8_t *binary);
void gray_plan_parallel_target(gray_plan_t *p, const uint8_t *binary, const uint8_t *game);
unsigned gray_plan_parallel_masks(const gray_plan_t *p, uint8_t *black, uint8_t *white);
unsigned gray_plan_parallel_prepare(gray_plan_t *p, const uint8_t *binary, const uint8_t *game,
                             uint8_t *black, uint8_t *white);
unsigned gray_plan_parallel_prepare_pair(gray_plan_t *p, const uint8_t *binary, const uint8_t *game,
                                  uint8_t *black, uint8_t *white, uint8_t *follow_black,
                                  uint8_t *follow_white, unsigned hold_mask);
void gray_plan_parallel_complete(gray_plan_t *p, const uint8_t *black, const uint8_t *white);
void gray_plan_parallel_complete_pair(gray_plan_t *p, const uint8_t *black, const uint8_t *white,
                               const uint8_t *follow_black, const uint8_t *follow_white);
/* False (nothing started) when the completion worker is missing or cannot be preempted by the
 * caller (caller priority not above complete_priority).
 * Until join, keep the masks unchanged and do not read plan pixel/active/history/pending. */
bool gray_plan_parallel_complete_begin(gray_plan_t *p, const uint8_t *black, const uint8_t *white,
                                       const uint8_t *follow_black, const uint8_t *follow_white);
void gray_plan_parallel_complete_join(void);

#ifdef __cplusplus
}
#endif
