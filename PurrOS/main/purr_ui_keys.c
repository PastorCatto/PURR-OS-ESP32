#include "purr_ui_keys.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "login.h"
#include "purr_net.h"
#include "purr_settings.h"

#define WIFI_OFF_KEY "net.wifi_off"

static purr_keys_t *s_keys;
static int s_booted;

static int get_wifi(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    snprintf(out, cap, "%d", purr_net_enabled() ? 1 : 0);
    return 0;
}

static int set_wifi(void *ctx, const char *v)
{
    (void)ctx;
    int on = strcmp(v, "1") == 0;
    purr_net_set_enabled(on);
    purr_settings_kv_set(WIFI_OFF_KEY, on ? "0" : "1");
    return 0;
}

static int get_status(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    purr_net_status_t st;
    purr_net_status(&st);
    if (!purr_net_enabled()) {
        snprintf(out, cap, "Off");
    } else if (st.connected) {
        snprintf(out, cap, "%.24s", st.ssid[0] != '\0' ? st.ssid : "Connected");
    } else if (purr_net_wired() && strcmp(st.ip, "0.0.0.0") != 0) {
        snprintf(out, cap, "Wired");
    } else {
        snprintf(out, cap, "Not connected");
    }
    return 0;
}

purr_keys_t *purr_ui_keys(void)
{
    if (s_keys == NULL) {
        purr_keys_t *k = heap_caps_calloc(1, sizeof(*k), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);     /* about 11 KB: not from internal RAM */
        if (k == NULL) {
            return NULL;
        }
        purr_keys_init(k);
        purr_key_def_t wifi = {.name = "sys.net.wifi.enabled", .type = PURR_KT_BOOL, .perm = -1, .get = get_wifi, .set = set_wifi};
        purr_key_def_t status = {.name = "sys.net.status", .type = PURR_KT_TEXT, .flags = PURR_KF_READONLY, .perm = -1, .get = get_status};
        purr_keys_register(k, &wifi, NULL);
        purr_keys_register(k, &status, NULL);
        s_keys = k;
    }
    return s_keys;
}

const purr_key_caller_t *purr_ui_keys_system(void)
{
    static purr_key_caller_t who = {.is_system = 1};
    who.is_admin = purr_login_is_root() || purr_login_current()->role == PURR_ROLE_USER_ADMIN;
    return &who;
}

void purr_ui_keys_boot(void)
{
    if (s_booted) {
        return;
    }
    s_booted = 1;
    if (purr_settings_kv_int(WIFI_OFF_KEY, 0) == 1) {
        purr_net_set_enabled(0);
    }
}
