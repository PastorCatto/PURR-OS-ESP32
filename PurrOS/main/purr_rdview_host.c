/* purr_rdview_host.c - serves the views of the apps running here to a paired, signed-in client (a Mini, a T-Deck's Server Tools): the table purr_rdview.h wants, backed by the
 * app runtime (purr_catrt). Only apps that are running and serve views are offered; an app that is not running has to be opened on this device first (starting one for a
 * client is a later step). The permissions are this device's: an action runs as the app, which asks its own OS. */
#include <string.h>

#include "purr_catrt.h"
#include "purr_rdview.h"
#include "purr_rdview_host.h"

#define RT_SLOTS 16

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

static const purr_rdv_host_t HOST = {h_apps, h_desc, h_count, h_row, h_action};

int purr_rdview_host_handle(const uint8_t *frame, int n, int (*send)(void *sctx, const uint8_t *frame, int n), void *sctx)
{
    return purr_rdv_serve(&HOST, NULL, frame, n, send, sctx);
}
