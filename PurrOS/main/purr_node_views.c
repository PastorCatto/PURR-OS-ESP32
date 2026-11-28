/* purr_node_views.c - what a node (or any full-profile device) says about itself as views, for the clients that paint descriptions (Server Tools on a T-Deck, the Mini): one app, "node",
 * with the pages Status, Services, Logs, Accounts and Updates. The data is the device's own (the same sources as the `node` command and Settings); the pages are described in
 * nodeview/ui and compiled into purr_node_views_ui.c (tools/release/gen_node_views_ui.py). It is served over the signed-in session like any app (purr_rdview.h): only an administrator
 * may sign in to a node, and a page that changes something (a service switch) is an action the description declares. */
#include "sdkconfig.h"

#if CONFIG_PURR_PROFILE_FULL

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "commands.h"
#include "login.h"
#include "purr_net.h"
#include "purr_node_views.h"
#include "purr_rdview.h"
#include "purr_settings.h"
#include "purr_sysupdate.h"
#include "purr_users.h"

extern const uint8_t purr_node_views_ui[];
extern const uint32_t purr_node_views_ui_len;

/* ---------------------------------------------------------------- a short memory of the log: the last lines, newest first when asked */

#define LOG_LINES 24
#define LOG_W 84
static char s_log[LOG_LINES][LOG_W];
static volatile uint32_t s_log_n;                       /* lines ever written: also the change counter */
static vprintf_like_t s_prev_vprintf;
static portMUX_TYPE s_log_mux = portMUX_INITIALIZER_UNLOCKED;

static int log_hook(const char *fmt, va_list ap)
{
    char b[LOG_W + 40];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(b, sizeof(b), fmt, copy);
    va_end(copy);
    if (n > 0) {
        char clean[LOG_W];
        int k = 0;
        for (int i = 0; i < n && i < (int)sizeof(b) - 1 && k < LOG_W - 1; i++) {
            if (b[i] == 0x1b) {                           /* the colour codes of the console: "ESC [ 0;32 m" */
                while (i < n && b[i] != 'm') {
                    i++;
                }
                continue;
            }
            if (b[i] >= 0x20 && b[i] < 0x7f) {
                clean[k++] = b[i];
            }
        }
        clean[k] = '\0';
        if (k > 0) {
            portENTER_CRITICAL(&s_log_mux);
            memcpy(s_log[s_log_n % LOG_LINES], clean, (size_t)k + 1);
            s_log_n++;
            portEXIT_CRITICAL(&s_log_mux);
        }
    }
    return s_prev_vprintf != NULL ? s_prev_vprintf(fmt, ap) : vprintf(fmt, ap);
}

__attribute__((constructor)) static void log_capture_start(void)
{
    s_prev_vprintf = esp_log_set_vprintf(log_hook);
}

/* ---------------------------------------------------------------- the host table */

static int v_apps(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    snprintf(out, cap, "node");
    return 4;
}

static const uint8_t *v_desc(void *ctx, const char *app, const char *profile, uint32_t *len)
{
    (void)ctx;
    (void)profile;                                       /* one description for every client */
    if (strcmp(app, "node") != 0) {
        return NULL;
    }
    *len = purr_node_views_ui_len;
    return purr_node_views_ui;
}

static int meshtastic_on(void)
{
    char v[16] = "";
    purr_settings_kv_get("node.meshtastic", v, sizeof(v));
    return v[0] == '1';
}

static int node_set_up(void)
{
#if CONFIG_PURR_BOARD_COLOR_LCD
    return 1;                                            /* a device with a screen has its accounts from the first-run wizard */
#else
    return purr_login_node_is_set_up();
#endif
}

#define SERVICES 3

static int v_count(void *ctx, const char *app, const char *view, const char *args)
{
    (void)ctx;
    (void)args;
    if (strcmp(app, "node") != 0) {
        return -1;
    }
    if (strcmp(view, "status") == 0 || strcmp(view, "updates") == 0) {
        return 1;
    }
    if (strcmp(view, "services") == 0) {
        return SERVICES;
    }
    if (strcmp(view, "logs") == 0) {
        return (int)(s_log_n < LOG_LINES ? s_log_n : LOG_LINES);
    }
    if (strcmp(view, "accounts") == 0) {
        return purr_login_users()->count;
    }
    return -1;
}

static int v_row(void *ctx, const char *app, const char *view, const char *args, int index, char *out, size_t cap)
{
    (void)ctx;
    (void)args;
    if (strcmp(app, "node") != 0 || index < 0) {
        return -1;
    }
    out[0] = '\0';
    if (strcmp(view, "status") == 0) {
        char nm[32] = "";
        purr_settings_kv_get("device.name", nm, sizeof(nm));
        long up = (long)(esp_timer_get_time() / 1000000);
        purr_net_status_t st;
        purr_net_status(&st);
        return snprintf(out, cap, "name=%s\nup=%ld:%02ld:%02ld\nmemory=%u KB free\nsetup=%s\nmeshtastic=%s\nwifi=%s\n", nm[0] ? nm : "(no name yet)", up / 3600, (up / 60) % 60, up % 60,
                        (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), node_set_up() ? "yes" : "no (setup mode)", meshtastic_on() ? "on" : "off",
                        st.connected ? st.ssid : "not connected");
    }
    if (strcmp(view, "services") == 0 && index < SERVICES) {
        purr_net_status_t st;
        purr_net_status(&st);
        const char *name[SERVICES] = {"Meshtastic", "Remote shell", "Wi-Fi"};
        const char *state[SERVICES] = {meshtastic_on() ? "on" : "off", "on", st.connected ? "connected" : "off"};
        return snprintf(out, cap, "name=%s\nstate=%s\n", name[index], state[index]);
    }
    if (strcmp(view, "logs") == 0) {
        uint32_t total = s_log_n < LOG_LINES ? s_log_n : LOG_LINES;
        if ((uint32_t)index >= total) {
            return -1;
        }
        char line[LOG_W];
        portENTER_CRITICAL(&s_log_mux);
        memcpy(line, s_log[(s_log_n - 1 - (uint32_t)index) % LOG_LINES], sizeof(line));        /* newest first */
        portEXIT_CRITICAL(&s_log_mux);
        return snprintf(out, cap, "line=%s\n", line);
    }
    if (strcmp(view, "accounts") == 0) {
        const purr_user_list_t *l = purr_login_users();
        if (index >= l->count) {
            return -1;
        }
        return snprintf(out, cap, "name=%s\nrole=%s\n", l->users[index].name, l->users[index].role == PURR_ROLE_USER_ADMIN ? "admin" : "user");
    }
    if (strcmp(view, "updates") == 0) {
        char k[16], t[16];
        purr_sysupdate_versions(k, t);
        return snprintf(out, cap, "kernel=%s\nkitten=%s\nnote=Tap Check for updates to ask the server\n", k, t);
    }
    return -1;
}

static int v_action(void *ctx, const char *app, const char *action, const char *args, char *out, size_t cap)
{
    (void)ctx;
    if (strcmp(app, "node") != 0) {
        return -1;
    }
    if (strcmp(action, "toggle") == 0) {
        if (strstr(args, "name=Meshtastic") == NULL) {
            snprintf(out, cap, "that one is not switchable here");
            return -1;
        }
        int on = !meshtastic_on();
        if (purr_settings_kv_set("node.meshtastic", on ? "1" : "0") != 0) {
            snprintf(out, cap, "could not save the setting");
            return -1;
        }
        snprintf(out, cap, "Meshtastic %s", on ? "on" : "off");
        return 0;
    }
    if (strcmp(action, "check") == 0) {
        char msg[96] = "";
        int rc = purr_sysupdate_check(0, msg, sizeof(msg));
        snprintf(out, cap, "%s", msg[0] ? msg : rc == 1 ? "something is newer" : rc == 0 ? "up to date" : "the server could not be read");
        return rc < 0 ? -1 : 0;
    }
    snprintf(out, cap, "unknown action");
    return -1;
}

static int v_gen(void *ctx, const char *app)
{
    (void)ctx;
    return strcmp(app, "node") == 0 ? (int)(s_log_n & 0x7fff) : -1;       /* a new log line moves it: the pages refresh while things happen */
}

static const purr_rdv_host_t k_host = {v_apps, v_desc, v_count, v_row, v_action, NULL, v_gen, NULL};

const purr_rdv_host_t *purr_node_views_host(void) { return &k_host; }

int purr_node_views_serve(const uint8_t *frame, int n, int (*send)(void *sctx, const uint8_t *f, int len), void *sctx)
{
    return purr_rdv_serve(&k_host, NULL, frame, n, send, sctx);
}

#endif
