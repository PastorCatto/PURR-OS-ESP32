/* The key registry (purr_keys.c): names and namespaces, types and their limits, who may read and change what, observers, and an app's keys going away with it. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_keys.h"

typedef struct { char v[PURR_KEY_VALUE_MAX]; int sets; int fail; } cell_t;

static int cell_get(void *ctx, char *out, size_t cap) { snprintf(out, cap, "%s", ((cell_t *)ctx)->v); return 0; }
static int cell_set(void *ctx, const char *v)
{
    cell_t *c = ctx;
    if (c->fail) {
        return -1;
    }
    snprintf(c->v, sizeof(c->v), "%s", v);
    c->sets++;
    return 0;
}

static char s_seen_name[PURR_KEY_NAME_MAX], s_seen_value[PURR_KEY_VALUE_MAX];
static int s_seen;
static void on_change(void *ctx, const char *name, const char *value)
{
    (void)ctx;
    snprintf(s_seen_name, sizeof(s_seen_name), "%s", name);
    snprintf(s_seen_value, sizeof(s_seen_value), "%s", value);
    s_seen++;
}

static int perm_yes(void *ctx, int perm) { (void)ctx; return perm == 3; }          /* the app holds permission 3 only */

int main(void)
{
    purr_keys_t r;
    purr_keys_init(&r);
    cell_t wifi = {.v = "1"}, bright = {.v = "50"}, pass = {.v = "hunter2"}, band = {.v = "0"}, status = {.v = "Connected"}, mine = {.v = "hello"}, other = {.v = "x"};
    purr_key_def_t d_wifi = {.name = "sys.net.wifi.enabled", .type = PURR_KT_BOOL, .perm = -1, .get = cell_get, .set = cell_set, .ctx = &wifi};
    purr_key_def_t d_bright = {.name = "sys.display.brightness", .type = PURR_KT_INT, .perm = 3, .min = 10, .max = 100, .step = 5, .get = cell_get, .set = cell_set, .ctx = &bright};
    purr_key_def_t d_pass = {.name = "sys.net.password", .type = PURR_KT_TEXT, .flags = PURR_KF_SECRET | PURR_KF_ADMIN, .perm = -1, .maxlen = 63, .get = cell_get, .set = cell_set, .ctx = &pass};
    purr_key_def_t d_band = {.name = "sys.net.band", .type = PURR_KT_CHOICE, .perm = 3, .nchoices = 3, .get = cell_get, .set = cell_set, .ctx = &band};
    purr_key_def_t d_status = {.name = "sys.net.status", .type = PURR_KT_TEXT, .flags = PURR_KF_READONLY, .perm = 3, .get = cell_get, .ctx = &status};
    CHECK_EQ(purr_keys_register(&r, &d_wifi, NULL), PURR_KEY_OK);
    CHECK_EQ(purr_keys_register(&r, &d_bright, NULL), PURR_KEY_OK);
    CHECK_EQ(purr_keys_register(&r, &d_pass, NULL), PURR_KEY_OK);
    CHECK_EQ(purr_keys_register(&r, &d_band, NULL), PURR_KEY_OK);
    CHECK_EQ(purr_keys_register(&r, &d_status, NULL), PURR_KEY_OK);
    CHECK_EQ(purr_keys_register(&r, &d_wifi, NULL), PURR_KEY_E_DUP);

    /* namespaces: the system owns sys., an app owns app.<id>. and nothing else */
    purr_key_def_t d_mine = {.name = "app.notes.title", .type = PURR_KT_TEXT, .perm = -1, .get = cell_get, .set = cell_set, .ctx = &mine};
    purr_key_def_t d_other = {.name = "app.other.title", .type = PURR_KT_TEXT, .perm = -1, .get = cell_get, .set = cell_set, .ctx = &other};
    purr_key_def_t d_sys_by_app = {.name = "sys.hijack", .type = PURR_KT_BOOL, .perm = -1, .get = cell_get, .set = cell_set, .ctx = &other};
    CHECK_EQ(purr_keys_register(&r, &d_mine, "notes"), PURR_KEY_OK);
    CHECK_EQ(purr_keys_register(&r, &d_other, "other"), PURR_KEY_OK);
    CHECK_EQ(purr_keys_register(&r, &d_sys_by_app, "notes"), PURR_KEY_E_BADNAME);              /* an app cannot take a system name */
    CHECK_EQ(purr_keys_register(&r, &d_mine, NULL), PURR_KEY_E_BADNAME);                        /* nor the system an app's */
    purr_key_def_t d_cross = {.name = "app.other.x", .type = PURR_KT_BOOL, .perm = -1, .get = cell_get, .set = cell_set, .ctx = &other};
    CHECK_EQ(purr_keys_register(&r, &d_cross, "notes"), PURR_KEY_E_BADNAME);                    /* nor one app another's */
    purr_key_def_t d_bad = {.name = "Sys.Upper", .type = PURR_KT_BOOL, .get = cell_get, .set = cell_set};
    CHECK_EQ(purr_keys_register(&r, &d_bad, NULL), PURR_KEY_E_BADNAME);
    purr_key_def_t d_dots = {.name = "sys..x", .type = PURR_KT_BOOL, .get = cell_get, .set = cell_set};
    CHECK_EQ(purr_keys_register(&r, &d_dots, NULL), PURR_KEY_E_BADNAME);
    purr_key_def_t d_range = {.name = "sys.r", .type = PURR_KT_INT, .min = 5, .max = 5, .get = cell_get, .set = cell_set};
    CHECK_EQ(purr_keys_register(&r, &d_range, NULL), PURR_KEY_E_BADVAL);
    purr_key_def_t d_noset = {.name = "sys.noset", .type = PURR_KT_BOOL, .get = cell_get};
    CHECK_EQ(purr_keys_register(&r, &d_noset, NULL), PURR_KEY_E_BADVAL);                        /* settable, but nothing to set it with */

    purr_key_caller_t sys = {.is_system = 1};
    purr_key_caller_t admin = {.is_admin = 1, .app_id = "settings", .perm_ok = perm_yes};
    purr_key_caller_t user = {.app_id = "settings", .perm_ok = perm_yes};
    purr_key_caller_t notes = {.app_id = "notes", .perm_ok = perm_yes};
    purr_key_caller_t noperm = {.app_id = "notes"};
    char out[PURR_KEY_VALUE_MAX];

    /* reading */
    CHECK_EQ(purr_keys_get(&r, &sys, "sys.net.wifi.enabled", out, sizeof(out)), PURR_KEY_OK);
    CHECK(strcmp(out, "1") == 0);
    CHECK_EQ(purr_keys_get(&r, &sys, "sys.nope", out, sizeof(out)), PURR_KEY_E_NOKEY);
    CHECK_EQ(purr_keys_get(&r, &notes, "sys.net.wifi.enabled", out, sizeof(out)), PURR_KEY_E_DENIED);   /* a system key no permission opens is the system's alone */
    CHECK_EQ(purr_keys_get(&r, &notes, "sys.display.brightness", out, sizeof(out)), PURR_KEY_OK);       /* permission 3 opens it */
    CHECK_EQ(purr_keys_get(&r, &noperm, "sys.display.brightness", out, sizeof(out)), PURR_KEY_E_DENIED);
    CHECK_EQ(purr_keys_get(&r, &notes, "app.notes.title", out, sizeof(out)), PURR_KEY_OK);
    CHECK_EQ(purr_keys_get(&r, &notes, "app.other.title", out, sizeof(out)), PURR_KEY_E_DENIED);        /* another app's key */
    CHECK_EQ(purr_keys_get(&r, &sys, "app.other.title", out, sizeof(out)), PURR_KEY_OK);                /* the system may read them */
    CHECK_EQ(purr_keys_get(&r, &admin, "sys.net.password", out, sizeof(out)), PURR_KEY_E_DENIED);       /* a secret is read by the system only, even by an administrator */
    CHECK_EQ(purr_keys_get(&r, &sys, "sys.net.password", out, sizeof(out)), PURR_KEY_OK);
    CHECK_EQ(purr_keys_get(&r, NULL, "sys.net.wifi.enabled", out, sizeof(out)), PURR_KEY_E_DENIED);

    /* writing: types and their limits */
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.wifi.enabled", "0"), PURR_KEY_OK);
    CHECK(strcmp(wifi.v, "0") == 0);
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.wifi.enabled", "true"), PURR_KEY_OK);
    CHECK(strcmp(wifi.v, "1") == 0);                                                                    /* written in the normal form */
    int before = wifi.sets;
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.wifi.enabled", "maybe"), PURR_KEY_E_BADVAL);
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.wifi.enabled", ""), PURR_KEY_E_BADVAL);
    CHECK_EQ(wifi.sets, before);                                                                        /* a bad value never reaches the provider */
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.display.brightness", "75"), PURR_KEY_OK);
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.display.brightness", "77"), PURR_KEY_E_BADVAL);               /* not on the step */
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.display.brightness", "5"), PURR_KEY_E_BADVAL);                /* below min */
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.display.brightness", "105"), PURR_KEY_E_BADVAL);              /* above max */
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.display.brightness", "7x"), PURR_KEY_E_BADVAL);
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.band", "2"), PURR_KEY_OK);
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.band", "3"), PURR_KEY_E_BADVAL);                          /* only 0 to 2 */
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.band", "-1"), PURR_KEY_E_BADVAL);
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.status", "x"), PURR_KEY_E_READONLY);
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.password", "a\\tb"), PURR_KEY_OK);                        /* a backslash and a letter are text */
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.password", "tab\there"), PURR_KEY_E_BADVAL);              /* a control character is not */
    char longv[80];
    memset(longv, 'a', 70);
    longv[70] = '\0';
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.password", longv), PURR_KEY_E_BADVAL);                    /* over maxlen */

    /* writing: who */
    CHECK_EQ(purr_keys_set(&r, &user, "sys.display.brightness", "60"), PURR_KEY_OK);
    CHECK_EQ(purr_keys_set(&r, &noperm, "sys.display.brightness", "60"), PURR_KEY_E_DENIED);
    CHECK_EQ(purr_keys_set(&r, &user, "sys.net.password", "pw"), PURR_KEY_E_DENIED);                    /* no permission opens it: system only */
    CHECK_EQ(purr_keys_set(&r, &notes, "app.notes.title", "new"), PURR_KEY_OK);
    CHECK_EQ(purr_keys_set(&r, &notes, "app.other.title", "new"), PURR_KEY_E_DENIED);
    wifi.fail = 1;
    CHECK_EQ(purr_keys_set(&r, &sys, "sys.net.wifi.enabled", "0"), PURR_KEY_E_IO);                      /* the provider could not */
    wifi.fail = 0;

    CHECK_EQ(purr_keys_can_set(&r, &sys, "sys.net.wifi.enabled"), 1);
    CHECK_EQ(purr_keys_can_set(&r, &notes, "sys.net.wifi.enabled"), 0);       /* a system key no permission opens */
    CHECK_EQ(purr_keys_can_set(&r, &sys, "sys.net.status"), 0);               /* read-only */
    CHECK_EQ(purr_keys_can_set(&r, &user, "sys.net.password"), 0);
    CHECK_EQ(purr_keys_can_set(&r, &sys, "sys.nope"), 0);

    /* an admin-only key: an app with a permission is not enough */
    purr_key_def_t d_adm = {.name = "sys.security.mode", .type = PURR_KT_CHOICE, .flags = PURR_KF_ADMIN, .perm = 3, .nchoices = 3, .get = cell_get, .set = cell_set, .ctx = &band};
    CHECK_EQ(purr_keys_register(&r, &d_adm, NULL), PURR_KEY_OK);
    CHECK_EQ(purr_keys_set(&r, &user, "sys.security.mode", "1"), PURR_KEY_E_DENIED);
    CHECK_EQ(purr_keys_set(&r, &admin, "sys.security.mode", "1"), PURR_KEY_OK);

    /* observers */
    s_seen = 0;
    CHECK_EQ(purr_keys_subscribe(&r, "sys.net.", on_change, NULL), PURR_KEY_OK);
    purr_keys_set(&r, &sys, "sys.display.brightness", "80");
    CHECK_EQ(s_seen, 0);                                                                                /* outside the prefix */
    purr_keys_set(&r, &sys, "sys.net.band", "1");
    CHECK(s_seen == 1 && strcmp(s_seen_name, "sys.net.band") == 0 && strcmp(s_seen_value, "1") == 0);
    snprintf(status.v, sizeof(status.v), "Scanning");
    purr_keys_changed(&r, "sys.net.status");                                                            /* a provider's own change */
    CHECK(s_seen == 2 && strcmp(s_seen_value, "Scanning") == 0);
    purr_keys_set(&r, &sys, "sys.net.password", "secret!");
    CHECK(s_seen == 3 && strcmp(s_seen_name, "sys.net.password") == 0 && s_seen_value[0] == '\0');      /* a secret's value is never given to an observer */
    purr_keys_set(&r, &sys, "sys.net.wifi.enabled", "bogus");
    CHECK_EQ(s_seen, 3);                                                                                /* a refused value tells nobody */
    purr_keys_unsubscribe(&r, on_change, NULL);
    purr_keys_set(&r, &sys, "sys.net.band", "2");
    CHECK_EQ(s_seen, 3);
    for (int i = 0; i < PURR_KEYS_SUBS; i++) {
        CHECK_EQ(purr_keys_subscribe(&r, "", on_change, NULL), PURR_KEY_OK);
    }
    CHECK_EQ(purr_keys_subscribe(&r, "", on_change, NULL), PURR_KEY_E_FULL);

    /* the definition a shell paints from */
    const purr_key_def_t *f = purr_keys_find(&r, "sys.display.brightness");
    CHECK(f != NULL && f->type == PURR_KT_INT && f->min == 10 && f->max == 100 && f->step == 5);
    CHECK(purr_keys_find(&r, "sys.nope") == NULL);

    /* an app's keys go when it does; the others stay */
    int n = r.count;
    purr_keys_unregister_app(&r, "notes");
    CHECK_EQ(r.count, n - 1);
    CHECK_EQ(purr_keys_get(&r, &sys, "app.notes.title", out, sizeof(out)), PURR_KEY_E_NOKEY);
    CHECK_EQ(purr_keys_get(&r, &sys, "app.other.title", out, sizeof(out)), PURR_KEY_OK);
    CHECK_EQ(purr_keys_get(&r, &sys, "sys.net.band", out, sizeof(out)), PURR_KEY_OK);

    /* the table has a limit */
    purr_keys_t full;
    purr_keys_init(&full);
    for (int i = 0; i < PURR_KEYS_MAX; i++) {
        char nm[32];
        snprintf(nm, sizeof(nm), "sys.k%d", i);
        purr_key_def_t d = {.name = nm, .type = PURR_KT_BOOL, .perm = -1, .get = cell_get, .set = cell_set, .ctx = &other};
        CHECK_EQ(purr_keys_register(&full, &d, NULL), PURR_KEY_OK);
    }
    purr_key_def_t dx = {.name = "sys.one.more", .type = PURR_KT_BOOL, .perm = -1, .get = cell_get, .set = cell_set, .ctx = &other};
    CHECK_EQ(purr_keys_register(&full, &dx, NULL), PURR_KEY_E_FULL);
    TK_DONE("keys");
}
