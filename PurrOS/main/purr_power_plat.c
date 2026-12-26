/* purr_power_plat.c - the device's power manager. See purr_power_plat.h and plan10.md. */
#include "purr_power_plat.h"
#include "purr_kbdlight.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "commands.h"
#include "purr_battery.h"
#include "purr_display.h"
#include "purr_fs.h"
#include "purr_kernel.h"
#include "purr_power.h"
#include "purr_settings.h"
#include "sdkconfig.h"
#if CONFIG_PURR_BOARD_COLOR_LCD
#include "purr_lvgl.h"
#include "purr_ui_service.h"
#endif
#if CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif

static const char *TAG = "power";

#define TICK_MS 250
#include "sdkconfig.h"
#if CONFIG_PURR_BOARD_STUDIO
#define DEFAULT_TIMEOUT_S 0                    /* PURR Studio's screen is a window on a computer: builds run for minutes and are watched, so it stays on */
#elif CONFIG_PURR_BOARD_COLOR_LCD
#define DEFAULT_TIMEOUT_S 60
#else
#define DEFAULT_TIMEOUT_S 0                    /* a board with a small screen and no touch or keys (the Heltec node): nothing could wake the panel again, so it stays on */
#endif

static purr_power_t s_p;
static SemaphoreHandle_t s_mu;
static int s_started;
static purr_power_wake_fn s_wake_hook;
static purr_power_notify_fn s_notify_hook;
static int s_lightsleep;                        /* power.lightsleep: the CPU may light-sleep when the policy allows it (apply_cpu) */
static volatile int s_screen_on = 1;            /* what apply_screen last did */

static uint32_t plat_now(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* The brightness the user chose lives in the display.brightness setting (the shell owns it); read it back
 * rather than keeping a second copy. Without a shell (the recovery profile) it is full. */
static int user_brightness(void)
{
    int b = purr_settings_kv_int("display.brightness", 255);
    return b < 1 ? 255 : (b > 255 ? 255 : b);
}

#if CONFIG_PURR_BOARD_COLOR_LCD
static void *input_rate_cb(void *arg)
{
    purr_lvgl_set_input_period((uint32_t)(intptr_t)arg);
    return NULL;
}
#endif

static void (*s_repaint)(void);
static void (*s_screen_hook)(int on);

void purr_power_sys_set_screen_hook(void (*hook)(int on))
{
    s_screen_hook = hook;
}

void purr_power_sys_set_repaint(void (*repaint)(void))
{
    s_repaint = repaint;
}

/* Off: the backlight goes dark first (so nothing is seen while the panel is told to stop), then the panel sleeps: it stops driving the glass, which is what
 * a long idle needs. On: the panel wakes (its driver waits the 120 ms the controller needs), the shell draws the current picture (anything drawn while the
 * panel slept was dropped), and only then the backlight comes up, so a stale frame is never shown. A display with no power control (the e-paper) only has
 * the backlight step. */
static void apply_screen(int on)
{
    const purr_display_v2_t *d = purr_kernel_display();
    int panel = d != NULL && d->set_power != NULL && (d->features & PURR_DISPLAY_F_POWER) != 0;
    if (!on && s_screen_hook != NULL) {
        s_screen_hook(0);                        /* the shell locks while the picture is still being shown, so wake finds the lock screen */
    }
    if (!on && d != NULL && d->set_brightness != NULL) {
        d->set_brightness(0);
    }
    if (panel) {
        esp_err_t e = d->set_power(on != 0);
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "panel %s failed (%d)", on ? "wake" : "sleep", (int)e);
        }
    }
    if (on) {
        if (panel && s_repaint != NULL) {
            s_repaint();
        }
        if (d != NULL && d->set_brightness != NULL) {
            d->set_brightness((uint8_t)user_brightness());
        }
    }
#if CONFIG_PURR_BOARD_COLOR_LCD
    /* Screen off: the UI loop and the input polling slow to 100 ms (the loop woke every 5 ms and the keyboard, touch and trackball were polled every 30 ms for nobody to see) */
    purr_ui_service_set_idle(!on);
    purr_ui_service_run(input_rate_cb, (void *)(intptr_t)(on ? 0 : 100), NULL);
#endif
    purr_kbdlight_screen(on);                   /* the keys follow the screen */
    s_screen_on = on != 0;
    ESP_LOGI(TAG, "screen %s%s", on ? "on" : "off", panel ? " (panel)" : "");
}

/* The power manager asks for the screen while it holds its lock, and waking it waits on the UI task (which may be blocked on that same lock in its input
 * callback). So the request is only written down here and the power task carries it out after the lock is dropped, as soon as it is nudged. */
static volatile int s_screen_want = -1;
static TaskHandle_t s_tick_task;

static void plat_screen(int on)
{
    __atomic_store_n(&s_screen_want, on ? 1 : 0, __ATOMIC_RELEASE);
    if (s_tick_task != NULL) {
        xTaskNotifyGive(s_tick_task);
    } else {
        apply_screen(on);                        /* before the task exists (early boot): nothing to deadlock with */
        __atomic_store_n(&s_screen_want, -1, __ATOMIC_RELEASE);
    }
}

static int s_cpu_ok;                            /* the last decision of the policy: nothing holds the CPU awake */
static void batlog_tick(void);                  /* the battery log, below */

/* A board that runs faster than 160 MHz drops to 80 when there is nothing to do; the peripherals' clock (APB) is 80 MHz either way, so SPI, I2C and the
 * backlight PWM run as before (plan2.md: the T-Deck draws at 240). */
#if CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ > 160
#define AWAKE_MIN_MHZ 80
#else
#define AWAKE_MIN_MHZ CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ
#endif

/* Light sleep (plan10 phase 5), behind `power.lightsleep` (off until it has been measured on a unit): when the policy says the CPU may sleep and the setting is on, the
 * CPU scales down to the crystal and sleeps between the (now 100 ms) wakes of the UI loop; otherwise it runs at full speed while there is work (see AWAKE_MIN_MHZ). Wi-Fi keeps its association (modem sleep)
 * and the radio and the keyboard are noticed at the next wake. Needs CONFIG_PM_ENABLE (sdkconfig.defaults); without it only the decision is logged. */
static void apply_cpu(void)
{
    int sleep = s_cpu_ok && s_lightsleep;
#if CONFIG_PM_ENABLE
    static int s_state = -1;
    if (s_state != sleep) {
        esp_pm_config_t cfg = {
            .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
            .min_freq_mhz = sleep ? 40 : AWAKE_MIN_MHZ,
            .light_sleep_enable = sleep != 0,
        };
        esp_err_t e = esp_pm_configure(&cfg);
        if (e == ESP_OK) {
            s_state = sleep;
        }
        ESP_LOGI(TAG, "cpu %d-%d MHz%s (%s)", cfg.min_freq_mhz, cfg.max_freq_mhz, sleep ? ", light sleep on" : "", e == ESP_OK ? "ok" : esp_err_to_name(e));
    }
#else
    ESP_LOGI(TAG, "cpu may sleep: %s%s", s_cpu_ok ? "yes" : "no", sleep ? " (this build has no power management: CONFIG_PM_ENABLE)" : (s_cpu_ok ? " (light sleep is off)" : ""));
#endif
}

static void plat_cpu(int ok)
{
    s_cpu_ok = ok != 0;
    apply_cpu();
}

/* The hooks run outside the lock: they post to an app's queue and must never be able to deadlock against a
 * call that came in from that app. So the tick collects what fired and runs it after unlocking. */
typedef struct {
    int owner, alarm;
    char why[12];
} fired_t;
static fired_t s_fired[8];
static int s_nfired;

static void plat_wake(int owner, int alarm, const char *why)
{
    ESP_LOGI(TAG, "alarm: app %d alarm %d", owner, alarm);
    if (s_nfired < (int)(sizeof(s_fired) / sizeof(s_fired[0]))) {       /* delivered after the lock is dropped */
        s_fired[s_nfired].owner = owner;
        s_fired[s_nfired].alarm = alarm;
        snprintf(s_fired[s_nfired].why, sizeof(s_fired[0].why), "%s", why);
        s_nfired++;
    }
}

static void plat_notify(int owner, const char *what)
{
    ESP_LOGW(TAG, "app %d: %s", owner, what);
    if (s_notify_hook) {
        s_notify_hook(owner, what);
    }
}

static const purr_power_plat_t s_plat = {plat_now, plat_screen, plat_cpu, plat_wake, plat_notify};

static void lock(void)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
}

static void unlock(void)
{
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

static void tick_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(TICK_MS));          /* a tick every TICK_MS, or sooner when the screen is to change */
        int want = __atomic_exchange_n(&s_screen_want, -1, __ATOMIC_ACQ_REL);
        if (want >= 0) {
            apply_screen(want);
        }
        batlog_tick();
        fired_t out[8];
        int n;
        lock();
        s_nfired = 0;
        purr_power_tick(&s_p);
        n = s_nfired;
        memcpy(out, s_fired, sizeof(out));
        unlock();
        for (int i = 0; i < n; i++) {
            if (s_wake_hook) {
                s_wake_hook(out[i].owner, out[i].alarm, out[i].why);
            }
        }
    }
}


/* ---------------------------------------------------------------------------------- the battery log
 * Light sleep has to be judged on a unit (plan3.md Release 1.2, W1) and there is no meter: the gauge over a fixed time. With `power batlog on` the device writes one line a minute
 * (seconds up, percent, millivolts, screen on or off, light sleep on or off) to /etc/batlog.csv (kept every five minutes and when it is turned off), so a run on the battery,
 * with no cable to a computer, can be read afterwards with `power batlog show`. The percent is a voltage model and coarse: only large differences count. */
#define BAT_MAX 720                              /* twelve hours */
typedef struct {
    uint32_t up_s;
    int16_t pct;
    uint16_t mv;
    uint8_t screen, ls;
} bat_row_t;
static bat_row_t *s_bat;
static int s_bat_n, s_bat_on;
static uint32_t s_bat_next_ms;
#define BAT_FILE "/etc/batlog.csv"

static void batlog_save(void)
{
    purr_fs_t *fs = purr_login_fs();
    if (fs == NULL || !purr_fs_mounted(fs) || s_bat == NULL) {
        return;
    }
    char *out = malloc((size_t)s_bat_n * 32 + 64);
    if (out == NULL) {
        return;
    }
    int n = snprintf(out, 64, "up_s,percent,mv,screen,lightsleep\n");
    for (int i = 0; i < s_bat_n; i++) {
        n += snprintf(out + n, 32, "%u,%d,%u,%u,%u\n", (unsigned)s_bat[i].up_s, s_bat[i].pct, s_bat[i].mv, s_bat[i].screen, s_bat[i].ls);
    }
    purr_fs_write(fs, BAT_FILE, out, (uint32_t)n);
    free(out);
}

static void batlog_tick(void)
{
    if (!s_bat_on) {
        return;
    }
    uint32_t now = plat_now();
    if ((int32_t)(now - s_bat_next_ms) < 0 || s_bat == NULL) {
        return;
    }
    s_bat_next_ms = now + 60000;
    int pct = -1, mv = 0;
    if (!purr_battery_get(&pct, &mv)) {
        pct = -1;
        mv = 0;
    }
    if (s_bat_n < BAT_MAX) {
        s_bat[s_bat_n++] = (bat_row_t){.up_s = now / 1000, .pct = (int16_t)pct, .mv = (uint16_t)mv, .screen = (uint8_t)s_screen_on, .ls = (uint8_t)(s_cpu_ok && s_lightsleep)};
        if (s_bat_n % 5 == 0) {
            batlog_save();
        }
    }
}

static void batlog_set(int on)
{
    if (on && !s_bat_on) {
        if (s_bat == NULL) {
            s_bat = malloc(BAT_MAX * sizeof(bat_row_t));
        }
        if (s_bat == NULL) {
            return;
        }
        s_bat_n = 0;
        s_bat_next_ms = plat_now();                  /* the first line at once */
    } else if (!on && s_bat_on) {
        batlog_save();
    }
    s_bat_on = on;
}

static void batlog_show(purr_cli_t *cli)
{
    purr_cli_printf(cli, "battery log: %s, %d line(s)\n", s_bat_on ? "on" : "off", s_bat_n);
    if (s_bat_n < 1) {
        return;
    }
    int step = s_bat_n > 20 ? s_bat_n / 20 : 1;
    for (int i = 0; i < s_bat_n; i += step) {
        purr_cli_printf(cli, "  %5u min  %3d%%  %u mV  screen %s  light sleep %s\n", (unsigned)((s_bat[i].up_s - s_bat[0].up_s) / 60), s_bat[i].pct, s_bat[i].mv,
                        s_bat[i].screen ? "on" : "off", s_bat[i].ls ? "on" : "off");
    }
    const bat_row_t *a = &s_bat[0], *z = &s_bat[s_bat_n - 1];
    uint32_t mins = (z->up_s - a->up_s) / 60;
    if (mins > 0 && a->pct >= 0 && z->pct >= 0) {
        purr_cli_printf(cli, "from %d%% to %d%% in %u min: %d.%d%% an hour (a voltage model: only big differences count)\n", a->pct, z->pct, (unsigned)mins,
                        (int)((a->pct - z->pct) * 60 / (int)mins), (int)(((a->pct - z->pct) * 600 / (int)mins) % 10));
    }
}

/* --------------------------------------------------------------------------- settings */

static int timeout_get(char *o, size_t c)
{
    lock();
    unsigned t = s_p.timeout_ms / 1000;
    unlock();
    if (t == 0) {
        snprintf(o, c, "never");
    } else {
        snprintf(o, c, "%u", t);
    }
    return 0;
}

static int timeout_set(const char *v, char *e, size_t c)
{
    int s = -1;
    if (strcmp(v, "never") == 0 || strcmp(v, "0") == 0) {
        s = 0;
    } else {
        char *end = NULL;
        long n = strtol(v, &end, 10);
        if (end != v && *end == '\0' && n >= 5 && n <= 3600) {
            s = (int)n;
        }
    }
    if (s < 0) {
        snprintf(e, c, "expected 5-3600 seconds, or never");
        return -1;
    }
    purr_power_sys_set_timeout_s(s);
    char buf[12];
    snprintf(buf, sizeof(buf), "%d", s);
    return purr_settings_kv_set("power.screen_timeout", buf) == 0 ? 0 : (snprintf(e, c, "could not save"), -1);
}

static int light_get(char *o, size_t c) { snprintf(o, c, "%s", s_lightsleep ? "on" : "off"); return 0; }

static int light_set(const char *v, char *e, size_t c)
{
    int on;
    if (purr_settings_parse_bool(v, &on) != 0) {
        snprintf(e, c, "expected on|off");
        return -1;
    }
    s_lightsleep = on;
    apply_cpu();
    return purr_settings_kv_set("power.lightsleep", on ? "1" : "0") == 0 ? 0 : (snprintf(e, c, "could not save"), -1);
}

static const purr_setting_t s_keys[] = {
    {"power.screen_timeout", "seconds of no input before the screen turns off", "5-3600|never", 0, timeout_get,
     timeout_set},
    {"power.lightsleep", "let the CPU light-sleep while the screen is off (needs real hardware)", "on|off", 1,
     light_get, light_set},
};

/* --------------------------------------------------------------------------- the API */

void purr_power_sys_start(void)
{
    if (s_started) {
        return;
    }
    s_mu = xSemaphoreCreateRecursiveMutex();
    s_p.plat = NULL;
    purr_power_init(&s_p, &s_plat);
    int t = purr_settings_kv_int("power.screen_timeout", DEFAULT_TIMEOUT_S);
    purr_power_set_timeout(&s_p, t <= 0 ? 0 : (uint32_t)t * 1000u);
    s_lightsleep = purr_settings_kv_int("power.lightsleep", 0);
    for (size_t i = 0; i < sizeof(s_keys) / sizeof(s_keys[0]); i++) {
        purr_settings_register(&s_keys[i]);
    }
    s_started = 1;
    xTaskCreate(tick_task, "power", 4096, NULL, 4, &s_tick_task);
    ESP_LOGI(TAG, "up: screen timeout %s s, light sleep %s", t <= 0 ? "never" : "set", s_lightsleep ? "on" : "off");
}

void purr_power_sys_set_hooks(purr_power_wake_fn wake, purr_power_notify_fn notify)
{
    s_wake_hook = wake;
    s_notify_hook = notify;
}

int purr_power_sys_activity(void)
{
    if (!s_started) {
        return 0;
    }
    lock();
    int woke = purr_power_activity(&s_p);
    unlock();
    return woke;
}

void purr_power_sys_screen(int on)
{
    lock();
    purr_power_screen_request(&s_p, on);
    unlock();
}

int purr_power_sys_screen_is_on(void)
{
    lock();
    int on = purr_power_screen_is_on(&s_p);
    unlock();
    return on;
}

void purr_power_sys_set_timeout_s(int seconds)
{
    lock();
    purr_power_set_timeout(&s_p, seconds <= 0 ? 0 : (uint32_t)seconds * 1000u);
    unlock();
}

#define LOCKED(expr)          \
    do {                      \
        lock();               \
        r = (expr);           \
        unlock();             \
    } while (0)

int purr_power_sys_hold(int owner, int kind, uint32_t lease_ms)
{
    int r;
    LOCKED(purr_power_hold(&s_p, owner, kind, lease_ms));
    return r;
}

int purr_power_sys_renew(int owner, int kind, uint32_t lease_ms)
{
    int r;
    LOCKED(purr_power_renew(&s_p, owner, kind, lease_ms));
    return r;
}

void purr_power_sys_release(int owner, int kind)
{
    lock();
    purr_power_release(&s_p, owner, kind);
    unlock();
}

int purr_power_sys_alarm_set(int owner, int idx, uint32_t interval_ms, uint32_t window_ms, int flags)
{
    int r;
    LOCKED(purr_power_alarm_set(&s_p, owner, idx, interval_ms, window_ms, flags));
    return r;
}

void purr_power_sys_alarm_cancel(int owner, int idx)
{
    lock();
    purr_power_alarm_cancel(&s_p, owner, idx);
    unlock();
}

void purr_power_sys_done(int owner)
{
    lock();
    purr_power_done(&s_p, owner);
    unlock();
}

void purr_power_sys_release_owner(int owner)
{
    lock();
    purr_power_release_owner(&s_p, owner);
    unlock();
}

int purr_power_sys_status(char *out, size_t cap)
{
    int r;
    LOCKED(purr_power_status(&s_p, out, cap));
    return r;
}

int purr_power_sys_holders(purr_power_holder_t *out, int max)
{
    int r;
    LOCKED(purr_power_holders(&s_p, out, max));
    return r;
}

uint32_t purr_power_sys_next_alarm_in(void)
{
    lock();
    uint32_t r = purr_power_next_alarm_in(&s_p);
    unlock();
    return r;
}

/* --------------------------------------------------------------------------- the command */

int purr_power_cmd(purr_cli_t *cli, int argc, char **argv)
{
    char buf[512];
    if (argc >= 2 && strcmp(argv[1], "screen") == 0) {
        int on;
        if (argc < 3 || purr_settings_parse_bool(argv[2], &on) != 0) {
            purr_cli_printf(cli, "usage: power screen on|off\n");
            return 1;
        }
        purr_power_sys_screen(on);
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "timeout") == 0) {
        char err[48] = "";
        if (argc < 3 || timeout_set(argv[2], err, sizeof(err)) != 0) {
            purr_cli_printf(cli, "%s\n", err[0] ? err : "usage: power timeout <seconds|never>");
            return 1;
        }
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "batlog") == 0) {
        if (argc >= 3 && strcmp(argv[2], "show") != 0) {
            int on;
            if (strcmp(argv[2], "clear") == 0) {
                s_bat_n = 0;
            } else if (purr_settings_parse_bool(argv[2], &on) == 0) {
                batlog_set(on);
            } else {
                purr_cli_printf(cli, "usage: power batlog [on|off|show|clear]\n");
                return 1;
            }
        }
        batlog_show(cli);
        return 0;
    }
    if (argc >= 2) {
        purr_cli_printf(cli, "usage: power [screen on|off | timeout <seconds|never> | batlog on|off|show|clear]\n");
        return 1;
    }
    purr_power_sys_status(buf, sizeof(buf));
    purr_cli_printf(cli, "%s", buf);
    return 0;
}
