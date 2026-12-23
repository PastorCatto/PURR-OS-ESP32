/*
 * purr_catrt_location.c - the "location" catcall for apps (purr_cc_location_t): where the device is, from its GPS receiver (the GNSS driver class), only with
 * the "location" permission. Nothing is kept or sent by the system; an app that is not allowed learns nothing, not even whether there is a fix.
 */
#include "purr_catrt_location.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_catrt_power.h"
#include "purr_driver.h"
#include "purr_driver_class.h"
#include "purr_perm.h"

static SemaphoreHandle_t s_mu;                  /* the driver reads a serial line: one caller at a time */

static int cc_get(purr_cc_fix_t *out)
{
    if (out == NULL || !purr_catrt_ptr_ok(out, sizeof(*out), 1)) {
        return PURR_LOC_BAD;
    }
    int g = purr_catrt_perm_gate(PURR_PERM_LOCATION);
    if (g != 0) {
        return g;                               /* PURR_LOC_ASK or PURR_LOC_DENIED: the same numbers */
    }
    void *h = NULL;
    const purr_gnss_ops_t *ops = purr_class_ops(PURR_DRV_CLASS_GNSS, &h);
    if (ops == NULL || ops->get_fix == NULL) {
        return PURR_LOC_NO_RECEIVER;
    }
    purr_gnss_fix_t f;
    memset(&f, 0, sizeof(f));
    xSemaphoreTake(s_mu, portMAX_DELAY);
    int r = ops->get_fix(h, &f);
    xSemaphoreGive(s_mu);
    if (r <= 0) {
        return r == 0 ? PURR_LOC_NO_FIX : PURR_LOC_NO_RECEIVER;
    }
    purr_cc_fix_t fix = {f.lat_e7, f.lon_e7, f.alt_mm / 1000, f.speed_mmps, f.course_cdeg, f.hdop_x10, f.age_ms};
    *out = fix;
    return PURR_LOC_FIX;
}

static const purr_cc_location_t s_cc_location = {.version = 1, .get = cc_get};

void purr_catrt_location_init(void)
{
    s_mu = xSemaphoreCreateMutex();
    if (s_mu != NULL) {
        purr_catrt_set_location(&s_cc_location);
    }
}
