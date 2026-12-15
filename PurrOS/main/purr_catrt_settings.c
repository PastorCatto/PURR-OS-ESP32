/* purr_catrt_settings.c - see purr_catrt_settings.h. The call comes from the app's task; LVGL belongs to the UI task, so the page is opened there. Only the app in front may ask. */
#include "purr_catrt_settings.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_ui_service.h"
#include "purr_w10m_priv.h"

static void *open_cb(void *arg)
{
    return (void *)(intptr_t)w10m_settings_open_page((const char *)arg);
}

static int cc_open(const char *page)
{
    char app[32];
    purr_catrt_slot_info_t si;
    int slot = purr_catrt_caller(app, sizeof(app));
    if (slot < 0 || purr_catrt_slot_info(slot, &si) != 0) {
        return PURR_SETTINGS_BAD;
    }
    if (!si.foreground) {
        return PURR_SETTINGS_BACKGROUND;
    }
    if (page == NULL || !purr_catrt_str_ok(page, 57) || strlen(page) > 56) {
        return PURR_SETTINGS_BAD;
    }
    char copy[60];
    snprintf(copy, sizeof(copy), "%s", page);
    void *r = NULL;
    if (purr_ui_service_run(open_cb, copy, &r) != 0) {
        return PURR_SETTINGS_BAD;
    }
    return (int)(intptr_t)r == 0 ? PURR_SETTINGS_OK : PURR_SETTINGS_BAD;
}

static const purr_cc_settings_t s_cc = {.version = 1, .open = cc_open};

void purr_catrt_settings_init(void)
{
    purr_catrt_set_settings(&s_cc);
}
