#!/usr/bin/env python3
"""ws154_idle_wait sequence over the GPIO/PM fakes: holds in order and released in reverse with the
latch driven high first, wake arming, light sleep on and restored, and cleanup on every exit path."""
from host_build import run

CODE = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "host_fakes.h"
#include "ws154_power.h"

static const gpio_num_t held[] = {17, 6, 42};
static bool can, idle = true, woken, poll_hit, fail_restore;
static esp_err_t arm_error;
static unsigned waits, wake_after = 1, asleeps, wakings;
static int64_t last_until;

static bool can_sleep(void *u) { assert(u == &waits); return can; }
static esp_err_t arm(bool on, void *u) { (void)u; host_trace("arm(%d)", on); return on ? arm_error : ESP_OK; }
static bool is_idle(void *u) { (void)u; return idle; }
static bool is_woken(void *u) { (void)u; return woken; }
static void wait(int64_t until, void *u)
{
    (void)u;
    assert(host_pm_config.light_sleep_enable);
    host_trace("wait");
    last_until = until;
    host_clock_us = until;
    if (++waits >= wake_after) woken = true;
}
static bool poll(void *u) { (void)u; return poll_hit; }
static void asleep(void *u)
{
    (void)u;
    ++asleeps;
    host_trace("asleep");
    if (fail_restore) host_pm_configure_error = ESP_FAIL;
}
static void waking(void *u) { (void)u; ++wakings; host_trace("waking"); }

static ws154_idle_config_t config = {.held = held, .held_count = 3, .latch = 17, .backstop_us = 1000000,
    .user = &waits, .can_sleep = can_sleep, .arm = arm, .idle = is_idle, .woken = is_woken, .wait = wait, .poll = poll,
    .asleep = asleep, .waking = waking};

static void start(void)
{
    host_fakes_reset();
    host_pm_config = (esp_pm_config_t){.max_freq_mhz = 160, .min_freq_mhz = 40};
    can = idle = true; woken = poll_hit = fail_restore = false; arm_error = ESP_OK;
    waits = asleeps = wakings = 0; wake_after = 1;
    host_clock_us = 1000;
}

static void expect(const char *trace)
{
    if (strcmp(host_trace_text(), trace)) { fprintf(stderr, "got  %s\nwant %s\n", host_trace_text(), trace); assert(0); }
}

static const char *const SLEEP_AND_RESTORE =
    "gpio_hold_en(17);gpio_hold_en(6);gpio_hold_en(42);arm(1);esp_pm_configure(160,40,ls=1);asleep;wait;"
    "waking;esp_pm_configure(160,40,ls=0);arm(0);gpio_hold_dis(42);gpio_hold_dis(6);gpio_set_level(17,1);gpio_hold_dis(17);";

static void sleeps(void)
{
    start();
    ws154_idle_result_t r = ws154_idle_wait(&config, INT64_MAX);
    assert(r.tried && r.slept && !r.polled && r.error == ESP_OK && r.restored == ESP_OK && r.began_us == 1000);
    expect(SLEEP_AND_RESTORE);
    assert(!host_pm_config.light_sleep_enable && host_gpio_level[17] == 1 && asleeps == 1 && wakings == 1);
    assert(last_until == 1000 + 1000000); /* The backstop bounds each wait. */

    start(); wake_after = 3;
    r = ws154_idle_wait(&config, 2500000);
    assert(r.slept && waits == 3 && last_until == 2500000);
    assert(ws154_idle_next_check(&config, 5000) == 5000 && ws154_idle_next_check(&config, INT64_MAX) == host_clock_us + 1000000);

    start(); poll_hit = true; wake_after = 99;
    r = ws154_idle_wait(&config, INT64_MAX);
    assert(r.slept && r.polled && waits == 1);
    expect(SLEEP_AND_RESTORE);
}

static void not_tried(void)
{
    start(); can = false;
    ws154_idle_result_t r = ws154_idle_wait(&config, INT64_MAX);
    assert(!r.tried && !r.slept && !wakings);
    expect("");
    start(); host_pm_config.light_sleep_enable = true;
    r = ws154_idle_wait(&config, INT64_MAX);
    assert(!r.tried && !r.slept);
    expect("");
}

static void errors(void)
{
    /* A failed hold releases only the holds taken, and arm(false) still runs. */
    start(); host_gpio_hold_fails[42] = true;
    ws154_idle_result_t r = ws154_idle_wait(&config, INT64_MAX);
    assert(r.tried && !r.slept && r.error == ESP_FAIL && r.restored == ESP_OK && wakings == 1);
    expect("gpio_hold_en(17);gpio_hold_en(6);gpio_hold_en(42);waking;arm(0);gpio_hold_dis(6);gpio_set_level(17,1);gpio_hold_dis(17);");

    start(); arm_error = ESP_ERR_INVALID_STATE;
    r = ws154_idle_wait(&config, INT64_MAX);
    assert(!r.slept && r.error == ESP_ERR_INVALID_STATE && !asleeps);
    expect("gpio_hold_en(17);gpio_hold_en(6);gpio_hold_en(42);arm(1);waking;arm(0);"
           "gpio_hold_dis(42);gpio_hold_dis(6);gpio_set_level(17,1);gpio_hold_dis(17);");

    start(); host_pm_configure_error = ESP_ERR_NOT_SUPPORTED;
    r = ws154_idle_wait(&config, INT64_MAX);
    assert(!r.slept && r.error == ESP_ERR_NOT_SUPPORTED && r.restored == ESP_OK && !waits);
    expect("gpio_hold_en(17);gpio_hold_en(6);gpio_hold_en(42);arm(1);esp_pm_configure(160,40,ls=1);waking;arm(0);"
           "gpio_hold_dis(42);gpio_hold_dis(6);gpio_set_level(17,1);gpio_hold_dis(17);");
}

static void restore_fails(void)
{
    start(); fail_restore = true;
    ws154_idle_result_t r = ws154_idle_wait(&config, INT64_MAX);
    assert(r.slept && r.error == ESP_OK && r.restored == ESP_FAIL);
    expect(SLEEP_AND_RESTORE);
}

static void woken_while_arming(void)
{
    start(); woken = true;
    ws154_idle_result_t r = ws154_idle_wait(&config, INT64_MAX);
    assert(r.tried && !r.slept && r.error == ESP_OK);
    expect("gpio_hold_en(17);gpio_hold_en(6);gpio_hold_en(42);arm(1);waking;arm(0);"
           "gpio_hold_dis(42);gpio_hold_dis(6);gpio_set_level(17,1);gpio_hold_dis(17);");
    start(); idle = false;
    assert(!ws154_idle_wait(&config, INT64_MAX).slept && !host_trace_has("esp_pm_configure"));
    start();
    assert(!ws154_idle_wait(&config, host_clock_us).slept && !host_trace_has("esp_pm_configure")); /* Deadline passed. */
    start(); config.latch = -1;
    assert(ws154_idle_wait(&config, INT64_MAX).slept && !host_trace_has("gpio_set_level"));
    config.latch = 17;
}

int main(int argc, char **argv)
{
    (void)argc;
    static const struct { const char *name; void (*run)(void); } cases[] = {
        {"sleeps", sleeps}, {"not_tried", not_tried}, {"errors", errors}, {"restore_fails", restore_fails},
        {"woken_while_arming", woken_while_arming}};
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i)
        if (!strcmp(argv[1], cases[i].name)) { cases[i].run(); return 0; }
    return 1;
}
'''

run(CODE, modules=['ws154_power.c'],
    scenarios=[[x] for x in ['sleeps', 'not_tried', 'errors', 'restore_fails', 'woken_while_arming']])
