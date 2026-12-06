#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/gpio.h"
#include "esp_err.h"
#include "ws154_pins.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Drives the battery latch high before making it an output and releasing a retained sleep hold. */
esp_err_t ws154_power_latch_on(gpio_num_t latch);

/* Deep-sleep (ext0) wake while pin is low, with its RTC pull-up on. */
esp_err_t ws154_power_wake_on_low(gpio_num_t pin);
/* Holds every pin, then enables the deep-sleep hold; on error releases them all and returns it. */
esp_err_t ws154_power_hold_for_deep_sleep(const gpio_num_t *pins, size_t count);
/* An ext0 wake pin still low at sleep entry would wake the chip at once. Polls every 20 ms. */
void ws154_power_wait_released(gpio_num_t pin);

/* Battery latch; panel supply, RST, DC, CS, SCK, MOSI; codec rail; amplifier enable. With
 * CONFIG_PM_SLP_DISABLE_GPIO light sleep would float them: power loss or a reset panel. */
#define WS154_POWER_LIGHT_SLEEP_HOLDS                                                                       \
    {(gpio_num_t)WS154_BATTERY_LATCH, (gpio_num_t)WS154_EPD_PWR, (gpio_num_t)WS154_EPD_RST,                 \
     (gpio_num_t)WS154_EPD_DC, (gpio_num_t)WS154_EPD_CS, (gpio_num_t)WS154_EPD_CLK,                         \
     (gpio_num_t)WS154_EPD_MOSI, (gpio_num_t)WS154_CODEC_RAIL, (gpio_num_t)WS154_AMP_ENABLE}

typedef struct {
    const gpio_num_t *held; /* held in order through the sleep, released in reverse */
    size_t held_count;
    int latch; /* a held pin driven high again before its hold is released; -1 if none */
    int64_t backstop_us; /* longest single wait while asleep, in case a GPIO wake is missed */
    void *user;
    bool (*can_sleep)(void *user);
    /* on: after the holds. off: on every exit, also when on failed or never ran. */
    esp_err_t (*arm)(bool on, void *user);
    bool (*idle)(void *user); /* nothing waiting to be handled */
    bool (*woken)(void *user); /* a wake other than the deadline */
    void (*wait)(int64_t until, void *user);
    bool (*poll)(void *user); /* after each wait while idle: true ends the sleep */
    void (*asleep)(void *user); /* optional: light sleep was just enabled */
    void (*waking)(void *user); /* optional: before the saved PM configuration is restored */
} ws154_idle_config_t;

typedef struct {
    bool tried; /* can_sleep held and light sleep was off; the fields below are valid */
    bool slept, polled;
    esp_err_t error; /* from a hold, arm(true) or enabling light sleep */
    esp_err_t restored; /* restoring the PM configuration */
    int64_t began_us;
} ws154_idle_result_t;

/* Waits in automatic light sleep until the deadline, woken, poll or !idle. Light sleep is only
 * enabled while still idle and not woken after arming, so a wake during arming is not slept on. */
ws154_idle_result_t ws154_idle_wait(const ws154_idle_config_t *config, int64_t deadline);
/* The deadline, or the backstop from now if that is sooner. */
int64_t ws154_idle_next_check(const ws154_idle_config_t *config, int64_t deadline);

#ifdef __cplusplus
}
#endif
