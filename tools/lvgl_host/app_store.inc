/* The real Store app (Apps/store/store.c) drawn by the real app painter (purr_catrt_ui.c) and theme. The `store` table answers with a few made-up items, but the details text
 * is written by the real purr_repo_details_text() from a real details file parsed by purr_repo_about_parse(). Included by host_render.c, after app_devices.inc's pattern.
 *   HOST_DEFS="-DCONFIG_PURR_SHELL_HOLO=1 -DHOST_APP_STORE" HOST_SHEET=app-store.png python3 tools/lvgl_host/render.py */
#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_catrt_files.h"
#include "purr_catrt_ui.h"
#include "purr_perm.h"
#include "purr_repo.h"
#include "purr_runtime.h"
#include "purr_shell.h"

extern const purr_app_table_t *store_entry(void);

static const purr_cc_ui_t *s_ui_tab;
static purr_catrt_ui_lifecycle_fn s_ui_life;
static const purr_app_table2_t *s_app_tab;
static int s_ev_h, s_job_done;
static char s_ev_what[8];

void purr_catrt_set_ui(const void *table, purr_catrt_ui_lifecycle_fn lifecycle) { s_ui_tab = table; s_ui_life = lifecycle; }
int purr_catrt_caller(char *name, size_t cap) { if (name != NULL && cap > 0) snprintf(name, cap, "store"); return 0; }
int purr_catrt_post_ui(int slot, int handle, const char *what) { (void)slot; s_ev_h = handle; snprintf(s_ev_what, sizeof(s_ev_what), "%s", what); return 0; }
void purr_catrt_close_slot(int slot) { (void)slot; }
int purr_catrt_ptr_ok(const void *p, size_t len, int write) { (void)len; (void)write; return p != NULL; }
int purr_catrt_str_ok(const char *s, size_t max) { (void)max; return s != NULL; }
int purr_catrt_files_load(const char *path, uint8_t **out, size_t *len, size_t max) { (void)path; (void)out; (void)len; (void)max; return -1; }
struct _lv_indev_t *purr_lvgl_keypad(void) { return NULL; }
int purr_shell_is_android(void) { return 1; }
const lv_image_dsc_t *purr_ui_app_icon(const char *app_id) { (void)app_id; return NULL; }
int w10m_disp_w(void) { return W; }
int w10m_disp_h(void) { return H; }
void w10m_banner_post(const char *msg, int bad) { (void)msg; (void)bad; }
void w10m_place_sheet(lv_obj_t *sheet) { lv_obj_move_foreground(sheet); }

static const purr_store_item_t k_items[] = {
    {"clock", "Clock", "1.2.0", "1.1.0", "Alarms, a timer and a stopwatch", "PURR Apps", "r1", "official", "wake-alarm,keep-awake", "tools", 14200, 0, 0, 0, PURR_STORE_UPDATE},
    {"notes", "Notes", "1.0.3", "1.0.3", "Write and keep notes", "PURR Apps", "r1", "official", "shared-storage", "tools", 9800, 0, 0, 0, PURR_STORE_INSTALLED},
    {"snake", "Snake", "0.4.0", "", "The old favourite", "PURR Apps", "r1", "official", "", "games", 6100, 0, 0, 0, PURR_STORE_NOT_INSTALLED},
    {"beacon", "Beacon", "1.0.0", "1.0.0", "Your 1.0.0 was withdrawn by this repository. Remove it.", "PURR Apps", "r1", "official", "", "samples", 3000, 0, 0, 0, PURR_STORE_WITHDRAWN},
};
#define N_ITEMS ((int)(sizeof(k_items) / sizeof(k_items[0])))

static const char k_about[] =
    "{\"name\":\"clock\",\"version\":\"1.2.0\",\"author\":\"PastorCatto\",\"licence\":\"GPL-3.0\",\"licence_url\":\"https://www.gnu.org/licenses/gpl-3.0.html\","
    "\"summary\":\"A clock with alarms that ring while the screen is off, a countdown timer and a stopwatch. Alarms are kept in your home folder.\","
    "\"source\":\"https://github.com/PastorCatto/PURR-OS-ESP32\",\"commit\":\"1f0c9a3\",\"changelog\":\"1.2.0: a timer that beeps.\\n1.1.0: the stopwatch.\","
    "\"perms\":{\"wake-alarm\":\"so an alarm rings while the device sleeps\",\"keep-awake\":\"while the timer counts down\"}}";
static purr_repo_about_t s_about;
static int s_fetched;

static const char *words(const char *perm)
{
    int p = purr_perm_by_name(perm);
    return p >= 0 ? purr_perm_describe(p) : NULL;
}

static int fk_admin(void) { return 1; }
static int fk_start(const char *what, const char *a, const char *b)
{
    (void)b;
    if (!strcmp(what, "about")) {
        if (!strcmp(a, "clock")) {
            s_fetched = purr_repo_about_parse(k_about, strlen(k_about), "clock", "1.2.0", &s_about) == 0;
        }
        s_job_done = 1;
    }
    return PURR_STORE_OK;
}
static int fk_result(char *out, size_t cap) { if (cap) out[0] = '\0'; return 0; }
static int fk_pending(char *out, size_t cap) { if (cap) out[0] = '\0'; return 0; }
static int fk_repo(int i, char *name, size_t ncap, char *info, size_t icap, char *id, size_t idcap)
{
    if (i != 0) return 0;
    snprintf(name, ncap, "PURR Apps");
    snprintf(info, icap, "official  9f3a 61c2 d0b8 4e17");
    snprintf(id, idcap, "r1");
    return 1;
}
static int fk_count(void) { return N_ITEMS; }
static int fk_item(int i, purr_store_item_t *out)
{
    if (i < 0 || i >= N_ITEMS) return PURR_STORE_BAD;
    *out = k_items[i];
    return 0;
}
static int fk_updates(void) { return 1; }
static int fk_sd(void) { return 0; }
static int fk_setting(const char *key, int fallback) { (void)key; return fallback; }
static int fk_details(const char *name, const char *repo_id, char *out, size_t cap)
{
    (void)repo_id;
    int i = 0;
    while (i < N_ITEMS && strcmp(k_items[i].name, name) != 0) i++;
    if (i == N_ITEMS) return PURR_STORE_BAD;
    int fetched = s_fetched && !strcmp(name, "clock");
    purr_repo_details_text(k_items[i].perms, 0, fetched ? &s_about : NULL, words, out, cap);
    return !strcmp(name, "clock") && !s_fetched;
}
static const purr_cc_store_t fk_st = {.version = 2, .is_admin = fk_admin, .start = fk_start, .result = fk_result, .pending = fk_pending, .repo = fk_repo,
    .item_count = fk_count, .item = fk_item, .updates = fk_updates, .sd_present = fk_sd, .setting = fk_setting, .details = fk_details};
static void fk_close(void) {}
static const purr_cc_app_t fk_app = {.close_self = fk_close};

static const void *fk_get(const char *name, uint32_t min_version)
{
    (void)min_version;
    if (!strcmp(name, "ui")) return s_ui_tab;
    if (!strcmp(name, "store")) return &fk_st;
    if (!strcmp(name, "app")) return &fk_app;
    return NULL;
}

/* The device queues a click to the app's task; do the same, so a page is not deleted while LVGL is still delivering the click. */
static void app_event(const char *name, int arg)
{
    purr_app_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = PURR_APPEV_UI;
    ev.arg = arg;
    ev.name = name;
    s_app_tab->on_event(&ev);
    run(300);
}

static void app_tap(const char *label)
{
    press(label);
    if (s_ev_what[0] != '\0') {
        char what[8];
        snprintf(what, sizeof(what), "%s", s_ev_what);
        s_ev_what[0] = '\0';
        app_event(what, s_ev_h);
    }
}

/* A picture of the page, then of it scrolled down (twice). */
static void shot_scroll(const char *name)
{
    char file[48];
    snprintf(file, sizeof(file), "app-%s", name);
    snap(file);
    for (int i = 0; i < 2; i++) {
        purr_catrt_ui_scroll(190);
        run(200);
        snprintf(file, sizeof(file), "app-%s-%c", name, 'b' + i);
        snap(file);
    }
}

static void app_store_frames(void)
{
    fresh();
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);      /* where the shell's status and key strips go */
    lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_COVER, 0);
    purr_catrt_ui_init();
    s_app_tab = (const purr_app_table2_t *)store_entry();
    purr_app_env_t env;
    memset(&env, 0, sizeof(env));
    env.env_version = 1;
    env.catcall_get = fk_get;
    s_ui_life(0, "store", PURR_RT_EV_RESUME);
    s_app_tab->base.on_create(&env, NULL, 0);
    run(600);
    snap("app-home");
    app_tap("Updates");
    snap("app-updates");
    app_event("back", 0);
    app_tap("Apps");
    snap("app-list");
    app_tap("Clock");
    if (s_job_done) {                       /* the details file arrived */
        s_job_done = 0;
        app_event("job", 0);
    }
    shot_scroll("detail");
    app_event("back", 0);
    app_tap("Beacon");
    snap("app-withdrawn");
    app_event("back", 0);
}
