/* The real Device Manager (Apps/devices/devices.c) drawn by the real app painter (purr_catrt_ui.c) and theme. The runtime hooks the painter needs are faked here, and the
 * `devices` table answers as a T-Deck Plus would (the wording follows purr_catrt_devices.c). Included by host_render.c.
 *   HOST_DEFS="-DCONFIG_PURR_SHELL_HOLO=1 -DHOST_APP_DEVICES" python3 tools/lvgl_host/render.py */
#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_catrt_files.h"
#include "purr_catrt_ui.h"
#include "purr_runtime.h"
#include "purr_shell.h"

extern const purr_app_table_t *devices_entry(void);

static const purr_cc_ui_t *s_ui_tab;
static purr_catrt_ui_lifecycle_fn s_ui_life;
static const purr_app_table2_t *s_app_tab;
static int s_ev_h;
static char s_ev_what[8];

void purr_catrt_set_ui(const void *table, purr_catrt_ui_lifecycle_fn lifecycle) { s_ui_tab = table; s_ui_life = lifecycle; }
int purr_catrt_caller(char *name, size_t cap) { if (name != NULL && cap > 0) snprintf(name, cap, "devices"); return 0; }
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

static int fk_info(const char *what, char *out, size_t cap)
{
    const char *v = !strcmp(what, "versions") ? "PURR OS 1.3.0, KittenOS 1.3.0"
                  : !strcmp(what, "dev-mode") ? "1"
                  : !strcmp(what, "devserver") ? "CattoPC  http://192.168.1.20:47801"
                  : !strcmp(what, "missing") ? "4" : "0";
    return snprintf(out, cap, "%s", v);
}

static int fk_list(const char *what, int i, char *a, size_t ac, char *b, size_t bc)
{
    static const char *const board[][2] = {
        {"display", "driver \"st7789\""}, {"keyboard", "driver \"kbd-i2c\""}, {"touch", "driver \"gt911\""}, {"battery", "driver \"battery-adc\""},
        {"kbd-backlight", "driver \"kbd-backlight\""}, {"kbdraw", "driver \"kbd-raw\" (no driver loaded)"}, {"gps0", "driver \"gnss-nmea\" (no driver loaded)"},
        {"sd0", "driver \"sd-spi\" (no driver loaded)"}, {"lora0", "driver \"lora-sx126x\" (no driver loaded)"}, {"trackball", "driver \"trackball-gpio\""}};
    static const char *const missing[][2] = {{"kbdraw", "needs the \"kbd-raw\" driver"}, {"gps0", "needs the \"gnss-nmea\" driver"},
                                             {"sd0", "needs the \"sd-spi\" driver"}, {"lora0", "needs the \"lora-sx126x\" driver"}};
    static const char *const found[][2] = {{"T-Deck keyboard", "I2C 0x55, pins 18 / 8, driver \"kbd-i2c\"  - set up"},
                                           {"GT911 touch", "I2C 0x5D, pins 18 / 8, driver \"gt911\"  - set up"}};
    const char *const(*t)[2] = NULL;
    int n = 0;
    if (!strcmp(what, "board")) { t = board; n = 10; }
    else if (!strcmp(what, "missing")) { t = missing; n = 4; }
    else if (!strcmp(what, "found")) { t = found; n = 2; }
    if (i >= n) {
        return 0;
    }
    snprintf(a, ac, "%s", t[i][0]);
    snprintf(b, bc, "%s", t[i][1]);
    return 1;
}

static int fk_admin(void) { return 1; }
static int fk_start(const char *what, const char *a, const char *b) { (void)what; (void)a; (void)b; return 0; }
static int fk_result(char *out, size_t cap) { if (cap) out[0] = '\0'; return 0; }
static void fk_restart(void) {}
static const purr_cc_devices_t fk_dv = {.version = 1, .is_admin = fk_admin, .start = fk_start, .result = fk_result, .list = fk_list, .info = fk_info, .restart = fk_restart};
static void fk_close(void) {}
static const purr_cc_app_t fk_app = {.close_self = fk_close};

static const void *fk_get(const char *name, uint32_t min_version)
{
    (void)min_version;
    if (!strcmp(name, "ui")) return s_ui_tab;
    if (!strcmp(name, "devices")) return &fk_dv;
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

static void app_page(const char *row, const char *name, int scroll)
{
    char file[48];
    app_tap(row);
    snprintf(file, sizeof(file), "app-%s", name);
    snap(file);
    if (scroll) {
        purr_catrt_ui_scroll(scroll);
        run(200);
        snprintf(file, sizeof(file), "app-%s-b", name);
        snap(file);
    }
    app_event("back", 0);
}

static void app_devices_frames(void)
{
    fresh();
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);      /* where the shell's status and key strips go */
    lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_COVER, 0);
    purr_catrt_ui_init();
    s_app_tab = (const purr_app_table2_t *)devices_entry();
    purr_app_env_t env;
    memset(&env, 0, sizeof(env));
    env.env_version = 1;
    env.catcall_get = fk_get;
    s_ui_life(0, "devices", PURR_RT_EV_RESUME);
    s_app_tab->base.on_create(&env, NULL, 0);
    run(600);
    snap("app-home");
    app_page("My devices", "mine", 0);
    app_page("Drivers", "drivers", 170);
    app_page("Find hardware", "find", 0);
    app_page("System update", "update", 0);
    app_page("Developer server", "server", 0);
}
