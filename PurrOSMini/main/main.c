/*
 * PURR OS Mini - the small kernel of a remote display client (RemoteDisplay/SPEC.md, plan1.md). It boots under the same PURR bootloader as every other board (so the image is checked the same way),
 * has no recovery loader and no file system, and boots into the iPod UI. At power-up it quietly reconnects to the host it knows; the iPod home appears only when none answers (or on a first start).
 * Virtual display looks for a host, Wi-Fi chooses a network, Touch calibration maps the panel; Mini PDA (a basic desktop for a board with no host in reach) is not built yet.
 */
#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "mini_health.h"
#include "mini_lcd.h"
#include "mini_link.h"
#include "mini_px.h"
#include "mini_setup.h"
#include "mini_touch.h"
#include "mini_ui.h"
#include "nvs.h"
#include "mini_term.h"
#include "mini_wm.h"
#include "mini_srv.h"
#include "mini_wifi.h"

static const char *TAG = "purr-mini";

/* The saved network, quietly. true once the Wi-Fi is up. */
static bool join_saved(void)
{
    char ssid[33], pass[65];
    if (!mini_wifi_saved(ssid, sizeof(ssid), pass, sizeof(pass))) {
        return false;
    }
    mini_ui_status("Wi-Fi", "Joining the network", ssid);
    return mini_wifi_connect(ssid, pass, 15000);
}

/* Asks for a network and joins it. false if the user backed out or it did not join. */
static bool choose_network(void)
{
    mini_ap_t ap;
    if (!mini_ui_pick_network(&ap)) {
        return false;
    }
    char typed[65] = "";
    if (ap.secure && !mini_ui_password(ap.ssid, typed, sizeof(typed))) {
        return false;
    }
    mini_ui_status("Wi-Fi", "Joining the network", ap.ssid);
    if (mini_wifi_connect(ap.ssid, typed, 20000)) {
        mini_wifi_save(ap.ssid, typed);
        return true;
    }
    mini_ui_status("Wi-Fi", "Could not join", ap.ssid);
    vTaskDelay(pdMS_TO_TICKS(1800));
    return false;
}

static void say_and_wait(const char *title, const char *l1, const char *l2)
{
    mini_ui_status(title, l1, l2);
    int x, y;
    mini_ui_tap(&x, &y, 4000);
}

/* The desktop is a start of its own: MiniWin is started once per power-up (opening it a second time in the same run crashed). The iPod home sets this flag and restarts; the desktop's
 * "Back to home screen" restarts again, with the flag already cleared, so a crash in the desktop lands on the home screen, never in a loop. */
static void set_desktop_flag(void)
{
    nvs_handle_t h;
    if (nvs_open("mini", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "desktop", 1);
        nvs_commit(h);
        nvs_close(h);
    }
}

static bool take_desktop_flag(void)
{
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open("mini", NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_u8(h, "desktop", &v);
        if (v != 0) {
            nvs_set_u8(h, "desktop", 0);
            nvs_commit(h);
        }
        nvs_close(h);
    }
    return v != 0;
}

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    if (mini_lcd_init() != ESP_OK) {
        ESP_LOGE(TAG, "the panel did not start");
        return;
    }
    mini_lcd_backlight(1);
    if (mini_touch_init() != ESP_OK) {
        ESP_LOGW(TAG, "the touch panel did not start");
    }
    mini_ui_boot(0, "hold BOOT now to set up the touch panel again");
    gpio_config_t boot = {.pin_bit_mask = 1ULL << 0, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&boot);
    bool redo = false;
    for (int i = 0; i < 20 && !redo; i++) {                      /* two seconds to hold the BOOT button */
        redo = gpio_get_level(0) == 0;
        mini_ui_boot(5 + i * 2, NULL);                           /* the bar moves while the two seconds run */
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (redo) {
        mini_touch_cal_clear();
    }
    if (!mini_touch_cal_load()) {
        mini_ui_calibrate();                                     /* the first start, or a request: the panel's grid is mapped by four taps */
    }
    mini_ui_boot(50, NULL);
    if (mini_wifi_init() != ESP_OK) {
        mini_ui_status("PURR OS Mini", "Wi-Fi did not start", "restart the board");
        return;
    }
    mini_px_start();
    mini_ui_set_interrupt(mini_link_pair_interrupt);
    if (!mini_px_have_paired()) {
        mini_px_open_window(300);                                    /* nothing paired yet: a device may ask to pair for the first five minutes */
    }                                             /* the link: hosts in range, pairing, the sealed display stream */
    if (take_desktop_flag()) {                                   /* started for the desktop: straight into MiniWin, and back to the home screen by a restart */
        mini_mark_healthy();
        join_saved();
        mini_wm_run();
        esp_restart();
    }
    mini_ui_boot(100, NULL);
    vTaskDelay(pdMS_TO_TICKS(500));
    mini_mark_healthy();                                         /* the panel and Wi-Fi are up: this boot is a good one */

    /* power-up: quietly back to the host it knows; the menu either way (with one quiet line when none was found) */
    const char *strip = NULL;
    if (mini_link_have_last() && join_saved()) {
        int r = mini_link_reconnect(10000);
        for (int again = 0; r == MINI_LINK_LOST && again < 3; again++) {      /* it was there and went away: a few quiet tries before giving up */
            r = mini_link_reconnect(8000);
        }
        if (r == MINI_LINK_NOHOST || r == MINI_LINK_LOST) {
            strip = "Couldn't find your host. Pick Virtual display to look again.";
        }
    }

    for (;;) {
        char host[24] = "", ssid[33] = "", pass[65];
        purr_link_peer_t online;
        mini_home_t info = {.strip = strip};
        if (mini_px_paired_name(host, sizeof(host))) {
            info.host = host;
            info.host_online = mini_px_paired_host(&online);
        }
        if (mini_wifi_up() && mini_wifi_saved(ssid, sizeof(ssid), pass, sizeof(pass))) {
            info.wifi = ssid;
        }
        strip = NULL;
        switch (mini_ui_home(&info)) {
        case MINI_HOME_VGPU: {
            int mode = mini_ui_vgpu(info.host);
            if (mode == MINI_GPU_EXTEND) {
                say_and_wait("Extend", "Coming soon", "a second display of the host");
                break;
            }
            if (mode == MINI_GPU_GPU) {
                say_and_wait("Secondary GPU", "Coming soon", "this Mini draws, the host computes");
                break;
            }
            if (mode != MINI_GPU_MIRROR) {
                break;
            }
            if (!mini_wifi_up() && !join_saved() && !choose_network()) {
                strip = "Choose a Wi-Fi network first.";
                break;
            }
            int r = mini_link_search();                              /* the host's screen, here (Mirror: the host's own screen) */
            if (r == MINI_LINK_LOST) {
                strip = "The host went away.";
            }
            break;
        }
        case MINI_HOME_SERVER:
            mini_srv_run();
            break;
        case MINI_HOME_PHOTOS:
            say_and_wait("Photos", "Coming soon", "pictures from the SD card");
            break;
        case MINI_HOME_MUSIC:
            say_and_wait("Music", "Coming soon", "a placeholder for now");
            break;
        case MINI_HOME_VIDEO:
            say_and_wait("Video", "Coming soon", "a placeholder for now");
            break;
        case MINI_HOME_DESKTOP:
            mini_ui_status("Desktop", "Restarting into the desktop", "Start > Back to home screen returns");
            vTaskDelay(pdMS_TO_TICKS(900));
            set_desktop_flag();                                      /* the desktop is a start of its own: the window manager is not started twice in one run */
            esp_restart();
            break;
        case MINI_HOME_SETTINGS:
            switch (mini_ui_settings(mini_px_have_paired())) {
            case MINI_SET_WIFI:
                mini_wifi_disconnect();
                choose_network();
                break;
            case MINI_SET_FORGET:
                mini_px_forget_all();
                strip = "Paired devices forgotten.";
                break;
            case MINI_SET_CAL:
                mini_ui_calibrate();
                break;
            case MINI_SET_TOUCHTEST:
                mini_ui_touch_test();
                break;
            case MINI_SET_ABOUT: {
                char mem[40];
                snprintf(mem, sizeof(mem), "%u KB of internal memory free", (unsigned)(esp_get_free_internal_heap_size() / 1024));
                say_and_wait("About", "PURR OS Mini 1.2.0", mem);
                break;
            }
            default:
                break;
            }
            break;
        default:
            break;
        }
    }
}
