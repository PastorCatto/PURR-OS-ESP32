/* purr_rdview_host.c - serves the views of the apps running here to a paired, signed-in client (a Mini, a T-Deck's Server Tools): the table purr_rdview.h wants, backed by the
 * app runtime (purr_catrt). Only apps that are running and serve views are offered; an app that is not running has to be opened on this device first (starting one for a
 * client is a later step). The permissions are this device's: an action runs as the app, which asks its own OS. */
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "commands.h"
#include "purr_appmgr.h"
#include "purr_catrt.h"
#include "purr_rdview.h"
#include "purr_rdview_host.h"

#define RT_SLOTS 16

/* The apps of this device a client may try: the ones running that serve views, by name; then the installed ones that are not running, marked "?name" (the client asks the host to start them,
 * and finds out whether they serve views). */
static int h_apps(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; i < RT_SLOTS; i++) {
        purr_catrt_slot_info_t si;
        if (purr_catrt_slot_info(i, &si) != 0 || !purr_catrt_serves_views(si.name)) {
            continue;
        }
        size_t l = strlen(si.name);
        if (n + l + 2 > cap) {
            break;
        }
        if (n > 0) {
            out[n++] = '\n';
        }
        memcpy(out + n, si.name, l + 1);
        n += l;
    }
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;
    memset(&reg, 0, sizeof(reg));
    purr_apps_scan_current_user(&reg);
    for (int i = 0; i < reg.count; i++) {
        const char *nm = reg.apps[i].name;
        if (purr_catrt_slot_of(nm) >= 0) {
            continue;                                    /* running: listed above if it serves views, and not offered if it does not */
        }
        size_t l = strlen(nm) + 1;
        if (n + l + 2 > cap) {
            break;
        }
        if (n > 0) {
            out[n++] = '\n';
        }
        out[n++] = '?';
        memcpy(out + n, nm, l);
        n += l - 1;
    }
    return (int)n;
}

static const uint8_t *h_desc(void *ctx, const char *app, const char *profile, uint32_t *len)
{
    (void)ctx;
    return purr_catrt_ui_desc(app, profile, len);
}

static int h_count(void *ctx, const char *app, const char *view, const char *args)
{
    (void)ctx;
    return purr_catrt_view_count(app, view, args);
}

static int h_row(void *ctx, const char *app, const char *view, const char *args, int index, char *out, size_t cap)
{
    (void)ctx;
    return purr_catrt_view_row(app, view, args, index, out, cap);
}

static int h_action(void *ctx, const char *app, const char *action, const char *args, char *out, size_t cap)
{
    (void)ctx;
    return purr_catrt_view_action(app, action, args, out, cap);
}

/* Starts an app for a client. A v3 app is a daemon (it draws nothing), so starting it is invisible; an app that draws its own screen would show itself on this device, so it is closed again at once
 * and the client is told it does not serve views (-3). The user's apps are the ones of the account that is signed in here. */
static int h_open(void *ctx, const char *app)
{
    (void)ctx;
    char out[96] = "", line[48];
    if (!purr_catrt_serves_views(app)) {
        snprintf(line, sizeof(line), "%s %s", purr_catrt_slot_of(app) >= 0 ? "focus" : "open", app);
        if (purr_catrt_dispatch(line, out, sizeof(out)) < 0) {
            return -2;
        }
        for (int i = 0; i < 20 && !purr_catrt_serves_views(app); i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        if (!purr_catrt_serves_views(app)) {
            snprintf(line, sizeof(line), "close %s", app);
            purr_catrt_dispatch(line, out, sizeof(out));
            return -3;
        }
    }
    return 0;
}

static int h_gen(void *ctx, const char *app)
{
    (void)ctx;
    return purr_catrt_serves_views(app) ? (int)(purr_catrt_view_gen(app) & 0x7fff) : -1;
}

static int h_image(void *ctx, const char *app, const char *id, uint16_t *px, uint32_t cap_px, int *w, int *h)
{
    (void)ctx;
    return purr_catrt_view_image(app, id, px, cap_px, w, h);
}

static const purr_rdv_host_t HOST = {h_apps, h_desc, h_count, h_row, h_action, h_open, h_gen, h_image};

int purr_rdview_host_handle(const uint8_t *frame, int n, int (*send)(void *sctx, const uint8_t *frame, int n), void *sctx)
{
    return purr_rdv_serve(&HOST, NULL, frame, n, send, sctx);
}
