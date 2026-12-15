/* The form model (purr_form.c) over the version 2 description of uidesc_form and the key registry: the rows a shell paints, and what input on them does. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_form.h"
#include "uidesc_fixture.h"

typedef struct { char v[PURR_KEY_VALUE_MAX]; int sets; } cell_t;
static int cell_get(void *ctx, char *out, size_t cap) { snprintf(out, cap, "%s", ((cell_t *)ctx)->v); return 0; }
static int cell_set(void *ctx, const char *v) { cell_t *c = ctx; snprintf(c->v, sizeof(c->v), "%s", v); c->sets++; return 0; }

int main(void)
{
    purr_uid_t d;
    CHECK_EQ(purr_uid_open(&d, uid_form_fixture, sizeof(uid_form_fixture)), PURR_UID_OK);
    purr_keys_t keys;
    purr_keys_init(&keys);
    cell_t wifi = {.v = "1"}, band = {.v = "1"}, status = {.v = "Connected to Home"}, vol = {.v = "40"}, pass = {.v = ""};
    purr_key_def_t k_wifi = {.name = "sys.net.wifi.enabled", .type = PURR_KT_BOOL, .perm = -1, .get = cell_get, .set = cell_set, .ctx = &wifi};
    purr_key_def_t k_band = {.name = "sys.net.band", .type = PURR_KT_CHOICE, .perm = -1, .nchoices = 3, .get = cell_get, .set = cell_set, .ctx = &band};
    purr_key_def_t k_status = {.name = "app.netdemo.status", .type = PURR_KT_TEXT, .flags = PURR_KF_READONLY, .perm = -1, .get = cell_get, .ctx = &status};
    purr_key_def_t k_vol = {.name = "app.netdemo.volume", .type = PURR_KT_INT, .perm = -1, .min = 0, .max = 100, .step = 5, .get = cell_get, .set = cell_set, .ctx = &vol};
    purr_key_def_t k_pass = {.name = "app.netdemo.password", .type = PURR_KT_TEXT, .flags = PURR_KF_SECRET, .perm = -1, .maxlen = 63, .get = cell_get, .set = cell_set, .ctx = &pass};
    CHECK_EQ(purr_keys_register(&keys, &k_wifi, NULL), 0);
    CHECK_EQ(purr_keys_register(&keys, &k_band, NULL), 0);
    CHECK_EQ(purr_keys_register(&keys, &k_status, "netdemo"), 0);
    CHECK_EQ(purr_keys_register(&keys, &k_vol, "netdemo"), 0);
    CHECK_EQ(purr_keys_register(&keys, &k_pass, "netdemo"), 0);

    purr_key_caller_t sys = {.is_system = 1};
    purr_form_t f;
    CHECK_EQ(purr_form_open(&f, &d, "nowhere", &keys, &sys, "netdemo"), -1);
    CHECK_EQ(purr_form_open(&f, &d, "home", &keys, &sys, "netdemo"), 0);

    purr_form_row_t rows[PURR_FORM_MAX_ROWS];
    int n = purr_form_rows(&f, rows, PURR_FORM_MAX_ROWS);
    CHECK_EQ(n, 7);
    CHECK(rows[0].kind == PURR_UID_EL_SECTION && !rows[0].focusable && strcmp(rows[0].label, "Wi-Fi") == 0);
    CHECK(rows[1].kind == PURR_UID_EL_TOGGLE && rows[1].focusable && rows[1].on && rows[1].enabled);
    CHECK(rows[2].kind == PURR_UID_EL_INFO && !rows[2].focusable && strcmp(rows[2].value, "Connected to Home") == 0);       /* an app key, "status" -> app.netdemo.status */
    CHECK(rows[3].kind == PURR_UID_EL_SLIDER && rows[3].pos == 40 && rows[3].min == 0 && rows[3].max == 100 && strcmp(rows[3].value, "40") == 0);
    CHECK(rows[4].kind == PURR_UID_EL_CHOICE && rows[4].chevron && strcmp(rows[4].value, "2.4 GHz") == 0);
    CHECK(rows[5].kind == PURR_UID_EL_LIST && !rows[5].focusable && strcmp(rows[5].value, "networks") == 0);
    CHECK(rows[6].kind == PURR_UID_EL_BUTTON && rows[6].style == 1 && rows[6].focusable);

    purr_form_act_t a;
    /* a toggle flips on activate, and the key follows */
    CHECK_EQ(purr_form_activate(&f, rows[1].element, &a), PURR_FORM_CHANGED);
    CHECK(strcmp(wifi.v, "0") == 0);
    purr_form_rows(&f, rows, PURR_FORM_MAX_ROWS);
    CHECK(!rows[1].on);
    CHECK_EQ(purr_form_adjust(&f, rows[1].element, 1), PURR_FORM_CHANGED);                    /* right sets it on */
    CHECK(strcmp(wifi.v, "1") == 0);
    /* a slider moves one step, and stops at its ends */
    CHECK_EQ(purr_form_adjust(&f, rows[3].element, 1), PURR_FORM_CHANGED);
    CHECK(strcmp(vol.v, "45") == 0);
    for (int i = 0; i < 20; i++) {
        purr_form_adjust(&f, rows[3].element, 1);
    }
    CHECK(strcmp(vol.v, "100") == 0);
    for (int i = 0; i < 30; i++) {
        purr_form_adjust(&f, rows[3].element, -1);
    }
    CHECK(strcmp(vol.v, "0") == 0);
    CHECK_EQ(purr_form_adjust(&f, rows[4].element, 1), PURR_FORM_NONE);                       /* a choice does not slide */
    CHECK_EQ(purr_form_adjust(&f, rows[3].element, 2), PURR_FORM_NONE);                       /* only -1 and +1 */
    /* a choice opens a pick page, the pick sets the key */
    CHECK_EQ(purr_form_activate(&f, rows[4].element, &a), PURR_FORM_PICK);
    CHECK(a.nchoices == 3 && a.current == 1 && strcmp(a.key, "sys.net.band") == 0);
    char opt[24];
    CHECK_EQ((int)purr_form_option(&f, rows[4].element, 2, opt, sizeof(opt)), 5);
    CHECK(strcmp(opt, "5 GHz") == 0);
    CHECK_EQ(purr_form_pick(&f, rows[4].element, 2), PURR_FORM_CHANGED);
    CHECK(strcmp(band.v, "2") == 0);
    CHECK_EQ(purr_form_pick(&f, rows[4].element, 7), PURR_FORM_DENIED);                       /* an index the key refuses */
    /* a button runs an action, nothing else happens */
    CHECK_EQ(purr_form_activate(&f, rows[6].element, &a), PURR_FORM_ACTION);
    CHECK(strcmp(a.target, "scan") == 0);
    CHECK_EQ(purr_form_activate(&f, rows[2].element, &a), PURR_FORM_NONE);                    /* an info line does nothing */

    /* the second screen: a secret field and a danger button */
    CHECK_EQ(purr_form_open(&f, &d, "join", &keys, &sys, "netdemo"), 0);
    n = purr_form_rows(&f, rows, PURR_FORM_MAX_ROWS);
    CHECK_EQ(n, 2);
    CHECK(rows[0].kind == PURR_UID_EL_FIELD && rows[0].empty && rows[0].secret && strcmp(rows[0].value, "Typed on the keyboard") == 0);   /* the hint */
    CHECK(rows[1].style == 2);
    CHECK_EQ(purr_form_activate(&f, rows[0].element, &a), PURR_FORM_EDIT);
    CHECK(strcmp(a.key, "app.netdemo.password") == 0);
    CHECK_EQ(purr_form_commit(&f, rows[0].element, "hunter22"), PURR_FORM_CHANGED);
    purr_form_rows(&f, rows, PURR_FORM_MAX_ROWS);
    CHECK(!rows[0].empty && strcmp(rows[0].value, "********") == 0);                           /* never the text */
    CHECK_EQ(purr_form_commit(&f, rows[0].element, "bad\tvalue"), PURR_FORM_DENIED);

    /* an app that holds no permission sees and changes nothing it should not */
    purr_key_caller_t stranger = {.app_id = "other"};
    CHECK_EQ(purr_form_open(&f, &d, "home", &keys, &stranger, "netdemo"), 0);
    purr_form_rows(&f, rows, PURR_FORM_MAX_ROWS);
    CHECK(!rows[1].enabled);                                                                   /* the system's switch: not its to change */
    CHECK_EQ(purr_form_activate(&f, rows[1].element, &a), PURR_FORM_DENIED);
    CHECK(strcmp(wifi.v, "1") == 0);
    CHECK_EQ(purr_form_adjust(&f, rows[1].element, -1), PURR_FORM_DENIED);
    TK_DONE("form");
}
