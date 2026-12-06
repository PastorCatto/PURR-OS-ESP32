#include "ws154_power.h"
#include "driver/rtc_io.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

esp_err_t ws154_power_latch_on(gpio_num_t latch)
{
    esp_err_t error = gpio_set_level(latch, 1);
    const gpio_config_t battery = {.pin_bit_mask = 1ULL << latch, .mode = GPIO_MODE_OUTPUT,
                                   .pull_up_en = GPIO_PULLUP_ENABLE};
    if (!error) error = gpio_config(&battery);
    if (!error) error = gpio_hold_dis(latch);
    return error;
}

esp_err_t ws154_power_wake_on_low(gpio_num_t pin)
{
    esp_err_t error = esp_sleep_enable_ext0_wakeup(pin, 0);
    if (!error) error = rtc_gpio_pullup_en(pin);
    if (!error) error = rtc_gpio_pulldown_dis(pin);
    return error;
}

esp_err_t ws154_power_hold_for_deep_sleep(const gpio_num_t *pins, size_t count)
{
    esp_err_t error = ESP_OK;
    for (size_t i = 0; i < count && !error; ++i) error = gpio_hold_en(pins[i]);
    if (error) {
        for (size_t i = 0; i < count; ++i) gpio_hold_dis(pins[i]);
        return error;
    }
    gpio_deep_sleep_hold_en();
    return ESP_OK;
}

void ws154_power_wait_released(gpio_num_t pin)
{
    while (gpio_get_level(pin) == 0) vTaskDelay(pdMS_TO_TICKS(20));
}

static void release(const ws154_idle_config_t *c, size_t count)
{
    while (count--) {
        if (c->held[count] == c->latch) (void)gpio_set_level(c->held[count], 1);
        (void)gpio_hold_dis(c->held[count]);
    }
}

static bool woken(const ws154_idle_config_t *c, int64_t deadline)
{
    return esp_timer_get_time() >= deadline || c->woken(c->user);
}

int64_t ws154_idle_next_check(const ws154_idle_config_t *c, int64_t deadline)
{
    const int64_t next = esp_timer_get_time() + c->backstop_us;
    return deadline < next ? deadline : next;
}

ws154_idle_result_t ws154_idle_wait(const ws154_idle_config_t *c, int64_t deadline)
{
    ws154_idle_result_t result = {.error = ESP_OK, .restored = ESP_OK};
    esp_pm_config_t saved;
    if (!c->can_sleep(c->user) || esp_pm_get_configuration(&saved) != ESP_OK || saved.light_sleep_enable) return result;
    result.tried = true;

    esp_err_t error = ESP_OK;
    size_t holds = 0;
    while (!error && holds < c->held_count && !(error = gpio_hold_en(c->held[holds]))) ++holds;
    if (!error) error = c->arm(true, c->user);
    const bool idle = !error && c->idle(c->user) && !woken(c, deadline);
    esp_pm_config_t light = saved;
    light.light_sleep_enable = true;
    if (idle) error = esp_pm_configure(&light);
    result.slept = idle && !error;
    result.began_us = esp_timer_get_time();
    if (result.slept) {
        if (c->asleep) c->asleep(c->user);
        while (c->idle(c->user) && !woken(c, deadline)) {
            c->wait(ws154_idle_next_check(c, deadline), c->user);
            if (c->idle(c->user) && c->poll(c->user)) { result.polled = true; break; }
        }
    }
    if (c->waking) c->waking(c->user);
    result.restored = result.slept ? esp_pm_configure(&saved) : ESP_OK;
    (void)c->arm(false, c->user);
    release(c, holds);
    result.error = error;
    return result;
}
