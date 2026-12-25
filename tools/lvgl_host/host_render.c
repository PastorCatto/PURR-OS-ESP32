/* Renders the real OOBE pages (purr_oobe.c) with the real theme (purr_ui_theme.c) and widgets (purr_ui_widgets.c) on the
 * real LVGL, into PPM files. Fake platform operations stand in for Wi-Fi, the filesystem and the installer.
 *     host_render <out-prefix>      writes <prefix>NAME.ppm for every page */
#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include <stdlib.h>
#include "purr_abi.h"
#include "purr_oobe.h"
#include "purr_ui_widgets.h"
#include "purr_ui_theme.h"
#include "purr_ui_theme.h"

#define W 320
#define H 240

static uint16_t fb[H][W];
static uint8_t buf[W * H * 2];
static const char *g_prefix = "";

void host_register_settings(void);

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    uint16_t *p = (uint16_t *)px;
    int w = a->x2 - a->x1 + 1;
    for (int y = a->y1; y <= a->y2; y++)
        for (int x = a->x1; x <= a->x2; x++)
            fb[y][x] = p[(y - a->y1) * w + (x - a->x1)];
    lv_display_flush_ready(d);
}

static void snap(const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s%s.ppm", g_prefix, name);
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint16_t v = fb[y][x];
            unsigned char px[3] = {(unsigned char)((v >> 11) * 255 / 31), (unsigned char)(((v >> 5) & 63) * 255 / 63),
                                   (unsigned char)((v & 31) * 255 / 31)};
            fwrite(px, 1, 3, f);
        }
    fclose(f);
}

static void run(int ms)
{
    for (int t = 0; t < ms; t += 20) {
        lv_tick_inc(20);
        lv_timer_handler();
    }
}

/* ---- fake platform */
static int g_polls, g_bg = -1;
static uint16_t g_reasons = PURR_RR_ALTERED | PURR_RR_REPEATED;
static uint16_t fake_reasons(void) { return g_reasons; }
static char *g_legal;
static const char *fake_legal(void)
{
    if (!g_legal) {
        FILE *f = fopen(LEGAL_PATH, "rb");
        if (f) { g_legal = calloc(1, 8192); fread(g_legal, 1, 8191, f); fclose(f); }
    }
    return g_legal;
}
static int g_devrec;
static int g_legal_fail;
static int fake_devrec(void) { return g_devrec; }
static int fake_servers(purr_oobe_server_t *out, int max)
{
    (void)max;
    snprintf(out[0].base, sizeof(out[0].base), "http://192.168.1.20:47801");
    snprintf(out[0].name, sizeof(out[0].name), "Claudes_Mac");
    snprintf(out[0].id, sizeof(out[0].id), "a1b2c3d4e5f6");
    return 1;
}
static void fake_use_server(const purr_oobe_server_t *s) { (void)s; }
static int fake_wired(void) { return 0; }
static const char *fake_remembered(void) { return "HomeWifi"; }
static int fake_job_start(purr_oobe_job_t k, const char *a, const char *b) { (void)k; (void)a; (void)b; g_polls = 0; return 0; }
static int fake_job_poll(purr_oobe_job_t k, char *msg, size_t cap, int *per)
{
    g_polls++;
    if (k == PURR_OOBE_JOB_DEVVERIFY) { if (g_polls > 3) snprintf(msg, cap, "Verified. It has PURR OS 1.0.0 for this device."); return g_polls > 3 ? 0 : -1; }
    if (k == PURR_OOBE_JOB_LEGAL && g_legal_fail) { if (g_polls > 3) { snprintf(msg, cap, "The server did not answer (legal.txt: ESP_ERR_HTTP_CONNECT)."); return 1; } return -1; }
    if (k == PURR_OOBE_JOB_RESTORE) { snprintf(msg, cap, "Downloading PURR OS"); *per = 620; return -1; }
    return g_polls > 3 ? 0 : -1;
}
static int fake_scan(purr_oobe_ap_t *out, int max)
{
    static const struct { const char *n; int r, s; } ap[] = {{"HomeWifi", -48, 1}, {"Workshop", -66, 1}, {"Guest", -79, 0}};
    int n = 0;
    for (; n < 3 && n < max; n++) { snprintf(out[n].ssid, sizeof(out[n].ssid), "%s", ap[n].n); out[n].rssi = ap[n].r; out[n].secure = ap[n].s; }
    return n;
}
static int fake_bg(char *msg, size_t cap) { if (g_bg >= 1000) snprintf(msg, cap, "System installed"); else if (g_bg >= 0) snprintf(msg, cap, "Installing the system..."); return g_bg; }
static void fake_finish(void) {}
static int fake_need(void) { return 1; }
static const purr_oobe_ops_t k_ops = {fake_reasons, fake_legal, fake_devrec, fake_servers, fake_use_server, fake_wired, fake_remembered, fake_job_start, fake_job_poll, fake_scan, fake_bg, fake_finish, NULL};

static lv_obj_t *find_ta(lv_obj_t *o, int *nth)
{
    if (lv_obj_check_type(o, &lv_textarea_class) && (*nth)-- == 0) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = find_ta(lv_obj_get_child(o, i), nth);
        if (r) return r;
    }
    return NULL;
}

static void settext(int nth, const char *t)
{
    int n = nth;
    lv_obj_t *ta = find_ta(lv_screen_active(), &n);
    if (ta) lv_textarea_set_text(ta, t);
}

/* Click the visible button whose label reads `text`, as a finger would. */
static lv_obj_t *find_button(lv_obj_t *o, const char *text)
{
    if (lv_obj_check_type(o, &lv_button_class) && !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) && lv_obj_get_child_count(o) > 0) {
        lv_obj_t *l = lv_obj_get_child(o, 0);
        if (lv_obj_check_type(l, &lv_label_class) && !strcmp(lv_label_get_text(l), text)) return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = find_button(lv_obj_get_child(o, i), text);
        if (r) return r;
    }
    return NULL;
}

/* A tappable row (not a button): an object that is clickable and has a label child reading `text`. */
static lv_obj_t *find_row(lv_obj_t *o, const char *text)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) && !lv_obj_check_type(o, &lv_button_class) && lv_obj_get_child_count(o) > 0) {
        lv_obj_t *l = lv_obj_get_child(o, 0);
        if (lv_obj_check_type(l, &lv_label_class) && !strcmp(lv_label_get_text(l), text)) return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = find_row(lv_obj_get_child(o, i), text);
        if (r) return r;
    }
    return NULL;
}

static void press(const char *text)
{
    lv_obj_t *b = find_button(lv_screen_active(), text);
    if (!b) b = find_row(lv_screen_active(), text);
    if (b) lv_obj_send_event(b, LV_EVENT_CLICKED, NULL);
}

static void fresh(void)
{
    lv_obj_clean(lv_screen_active());
}

#ifdef HOST_APP_DEVICES
#include "app_devices.inc"
#endif
#ifdef HOST_APP_STORE
#include "app_store.inc"
#endif

#ifdef CONFIG_PURR_SHELL_HOLO
/* ---- proposal mock-ups (Settings and Messages in the Holo look): the real theme and the real purr_ui_* widgets, with the proposed content ---- */
static lv_obj_t *mock_screen(const char *title, const char *right)
{
    fresh();
    lv_obj_t *sheet = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(sheet);
    purr_theme_apply(sheet, PURR_TH_SHEET);
    lv_obj_set_size(sheet, W, H);
    lv_obj_clear_flag(sheet, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *t = lv_label_create(sheet);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(t, lv_color_white(), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 10, 8);
    if (right) {
        lv_obj_t *r = lv_label_create(sheet);
        lv_label_set_text(r, right);
        lv_obj_set_style_text_font(r, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(r, lv_color_white(), 0);
        lv_obj_align(r, LV_ALIGN_TOP_RIGHT, -10, 8);
    }
    lv_obj_t *line = lv_obj_create(sheet);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, W, 2);
    lv_obj_set_pos(line, 0, 32);
    lv_obj_set_style_bg_color(line, purr_theme_accent_color(), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_t *body = lv_obj_create(sheet);
    lv_obj_remove_style_all(body);
    lv_obj_set_size(body, W, H - 34);
    lv_obj_set_pos(body, 0, 34);
    lv_obj_set_style_pad_hor(body, 8, 0);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    return body;
}

static void mock_hdr(lv_obj_t *body, const char *text)
{
    lv_obj_t *h = lv_obj_create(body);
    lv_obj_remove_style_all(h);
    lv_obj_set_size(h, LV_PCT(100), 24);
    lv_obj_clear_flag(h, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *l = lv_label_create(h);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(l, purr_theme_accent_color(), 0);
    lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 2, -3);
    lv_obj_t *u = lv_obj_create(h);
    lv_obj_remove_style_all(u);
    lv_obj_set_size(u, LV_PCT(100), 1);
    lv_obj_align(u, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(u, purr_theme_accent_color(), 0);
    lv_obj_set_style_bg_opa(u, LV_OPA_COVER, 0);
}

static void mock_check(lv_obj_t *row)
{
    lv_obj_t *c = lv_label_create(row);
    lv_label_set_text(c, LV_SYMBOL_OK);
    lv_obj_set_style_text_color(c, purr_theme_accent_color(), 0);
    lv_obj_align(c, LV_ALIGN_RIGHT_MID, -4, 0);
}

static lv_obj_t *mock_row(lv_obj_t *body, const char *t, const char *sub, int check)
{
    lv_obj_t *r = purr_ui_row(body, t, sub, 1, NULL, NULL);
    if (check) mock_check(r);
    return r;
}

static void mock_switch_row(lv_obj_t *body, const char *t, const char *sub, int on)
{
    lv_obj_t *r = purr_ui_row(body, t, sub, 1, NULL, NULL);
    lv_obj_t *sw = lv_switch_create(r);
    lv_obj_set_size(sw, 44, 22);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -2, 0);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
}

static void mock_swatches(lv_obj_t *body)
{
    static const uint32_t c[9] = {0xA6C800, 0x66A818, 0x00B800, 0x00AAAA, 0x1BA1E2, 0x0050EF, 0x6A00FF, 0xAA00FF, 0xF472D0};
    lv_obj_t *r = lv_obj_create(body);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), 34);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(r, 4, 0);
    for (int i = 0; i < 9; i++) {
        lv_obj_t *s = lv_obj_create(r);
        lv_obj_remove_style_all(s);
        lv_obj_set_size(s, 30, 28);
        lv_obj_set_style_bg_color(s, lv_color_hex(c[i]), 0);
        lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
        if (i == 4) { lv_obj_set_style_border_width(s, 2, 0); lv_obj_set_style_border_color(s, lv_color_white(), 0); }
    }
}

static void mock_thread_row(lv_obj_t *body, const char *name, const char *snip, const char *when, uint32_t tag, int unread)
{
    lv_obj_t *r = lv_obj_create(body);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), 46);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *av = lv_obj_create(r);
    lv_obj_remove_style_all(av);
    lv_obj_set_size(av, 34, 34);
    lv_obj_set_style_radius(av, 17, 0);
    lv_obj_set_style_bg_color(av, lv_color_hex(tag), 0);
    lv_obj_set_style_bg_opa(av, LV_OPA_COVER, 0);
    lv_obj_align(av, LV_ALIGN_LEFT_MID, 2, -1);
    lv_obj_t *avl = lv_label_create(av);
    char ini[2] = {name[0], 0};
    lv_label_set_text(avl, ini);
    lv_obj_set_style_text_color(avl, lv_color_white(), 0);
    lv_obj_center(avl);
    lv_obj_t *n = lv_label_create(r);
    lv_label_set_text(n, name);
    lv_obj_set_style_text_font(n, unread ? &lv_font_montserrat_16 : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(n, lv_color_white(), 0);
    lv_obj_align(n, LV_ALIGN_TOP_LEFT, 44, 4);
    lv_obj_t *sn = lv_label_create(r);
    lv_obj_set_width(sn, 200);
    lv_label_set_long_mode(sn, LV_LABEL_LONG_CLIP);
    lv_label_set_text(sn, snip);
    lv_obj_set_style_text_font(sn, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(sn, lv_color_hex(unread ? 0xDDDDDD : 0x888888), 0);
    lv_obj_align(sn, LV_ALIGN_BOTTOM_LEFT, 44, -6);
    lv_obj_t *w = lv_label_create(r);
    lv_label_set_text(w, when);
    lv_obj_set_style_text_font(w, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(w, unread ? purr_theme_accent_color() : lv_color_hex(0x888888), 0);
    lv_obj_align(w, LV_ALIGN_BOTTOM_RIGHT, -4, -6);
    lv_obj_t *ln = lv_obj_create(r);
    lv_obj_remove_style_all(ln);
    lv_obj_set_size(ln, LV_PCT(100), 1);
    lv_obj_align(ln, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(ln, lv_color_hex(0x2A2A2A), 0);
    lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
}

/* The real bubble painter (purr_theme_bubble_at), laid out the way paint_chat does it. */
static void mock_bubble(lv_obj_t *body, const char *text, int mine, const char *when)
{
    lv_obj_t *wrap = lv_obj_create(body);
    lv_obj_remove_style_all(wrap);
    lv_obj_set_size(wrap, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(wrap, mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    purr_theme_bubble_at(wrap, text, when, mine, 0x0099CC, (W - 20) * 76 / 100);
}

/* The real compose bar from purr_ui_appscreen.c (Holo branch), copied line for line. */
static void mock_compose(lv_obj_t *s_body)
{
    lv_obj_t *div = lv_obj_create(s_body);
    lv_obj_remove_style_all(div);
    lv_obj_set_size(div, LV_PCT(100), 2);
    lv_obj_set_style_bg_color(div, purr_theme_accent_color(), 0);
    lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);
    lv_obj_t *bar = lv_obj_create(s_body);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 6, 0);
    lv_obj_set_style_pad_top(bar, 6, 0);
    lv_obj_t *ta = purr_ui_input(bar, NULL, "Message", 0);
    lv_obj_set_width(ta, 0);
    lv_obj_set_flex_grow(ta, 1);
    purr_ui_button(bar, "Send", NULL, NULL);
}

/* ---- proposals: the remote administrator (plan9.md) and the second screen (RemoteDisplay/SPEC.md). Pictures only, nothing behind them yet. ---- */
static lv_obj_t *mock_note(lv_obj_t *body, const char *text)
{
    lv_obj_t *l = purr_ui_dim(body, text);
    lv_obj_set_width(l, W - 24);
    return l;
}

static void mock_gap_button(lv_obj_t *body, const char *text)
{
    purr_ui_space(body, 8);
    purr_ui_button(body, text, NULL, NULL);
}

static void mock_remote(void)
{
    lv_obj_t *b;
    b = mock_screen("Remote administrator", NULL);
    purr_ui_title(b, "Signing you out in 0:24");
    purr_ui_space(b, 6);
    lv_obj_t *t = purr_ui_text(b, "An administrator is signing in over Wi-Fi.\nSave your work.");
    lv_obj_set_width(t, W - 24);
    lv_obj_t *bar = lv_bar_create(b);
    lv_obj_set_size(bar, W - 24, 6);
    lv_bar_set_value(bar, 80, LV_ANIM_OFF);
    purr_ui_space(b, 8);
    mock_note(b, "Only an administrator of this device can cancel.");
    mock_gap_button(b, "Cancel (administrator)");
    run(400);
    snap("mock-admin-1-warning");

    b = mock_screen("Cancel the sign-in", "0:19");
    mock_row(b, "Administrator", "alex", 0);
    purr_ui_space(b, 6);
    purr_ui_input(b, NULL, "Password", 1);
    mock_gap_button(b, "Cancel the sign-in");
    mock_gap_button(b, "Back");
    run(400);
    snap("mock-admin-2-cancel");

    b = mock_screen("Remote administrator", "Wi-Fi");
    purr_ui_title(b, "In use from elsewhere");
    purr_ui_space(b, 6);
    t = purr_ui_text(b, "You were signed out. The sign-in screen comes back when the administrator is done.");
    lv_obj_set_width(t, W - 24);
    purr_ui_space(b, 8);
    mock_note(b, "Since 10:42. Nothing of the session shows on this screen.");
    mock_gap_button(b, "End it (administrator)");
    run(400);
    snap("mock-admin-3-device");

    b = mock_screen("Administrator", "Wi-Fi");
    mock_row(b, "Terminal", "This device's command line", 0);
    mock_row(b, "Files", "Storage and the SD card", 0);
    mock_row(b, "Meshtastic admin", "Nodes you manage", 0);
    mock_gap_button(b, "End session");
    run(400);
    snap("mock-admin-4-desktop");

    b = mock_screen("Security", NULL);
    mock_hdr(b, "REMOTE ADMINISTRATOR");
    mock_switch_row(b, "Allow remote sign-in", "Chosen at setup: on", 1);
    mock_note(b, "A paired administrator can sign you out after a 30 second warning and use this device from elsewhere. "
                 "You can turn this off here. Turning it on again takes setup.");
    run(400);
    snap("mock-admin-5-setting");

    b = mock_screen("Second screens", NULL);
    mock_row(b, "Study PC", "480 x 320, connected", 0);
    mock_hdr(b, "SHOWS");
    mock_row(b, "Companion", "Clock and notifications", 1);
    mock_row(b, "An app", "Move one there from Recents", 0);
    mock_hdr(b, "SITS");
    purr_ui_dropdown(b, "Right of this screen\nLeft of this screen\nAbove this screen\nBelow this screen", 0, W - 24, NULL);
    run(400);
    snap("mock-second-1-settings");

    b = mock_screen("Maps", NULL);
    mock_row(b, "Show on Study PC", "It stays open there; this screen goes home", 0);
    mock_row(b, "App info", "Permissions and storage", 0);
    mock_row(b, "Close", "", 0);
    purr_ui_space(b, 8);
    mock_note(b, "Opens from a long press on the app in Recents. The same menu on the second screen says Bring back.");
    run(400);
    snap("mock-second-2-move");
}

static void mock_apps(void)
{
    lv_obj_t *b;
    b = mock_screen("Settings", NULL);
    mock_hdr(b, "WIRELESS & NETWORKS");
    mock_switch_row(b, "Wi-Fi", "Connected to HomeWifi", 1);
    mock_row(b, "Ethernet", "Not connected", 0);
    mock_row(b, "Radios", "LoRa and Meshtastic", 0);
    mock_hdr(b, "DEVICE");
    mock_row(b, "Personalization", "Appearance, layout, shells and themes", 0);
    mock_row(b, "Storage", "1.2 GB free", 0);
    mock_row(b, "Battery", "82%, discharging", 0);
    mock_row(b, "Apps", "7 installed", 0);
    mock_hdr(b, "PERSONAL");
    mock_row(b, "Security", "Enforcing, signatures checked", 0);
    mock_row(b, "Language and input", "English, T-Deck keyboard", 0);
    mock_row(b, "Privacy", "App permissions", 0);
    mock_hdr(b, "ACCOUNTS");
    mock_row(b, "catto", "Signed in on this device", 0);
    mock_row(b, "Add account", NULL, 0);
    mock_hdr(b, "SYSTEM");
    mock_row(b, "Date and time", "UTC, 24-hour clock", 0);
    mock_row(b, "Updates", "PURR OS 1.3.0, Stable, up to date", 0);
    mock_row(b, "Developer options", "Shown while developer mode is on", 0);
    mock_row(b, "About", "T-Deck Plus, 1.3.0", 0);
    run(300); snap("mock-settings-a");
    lv_obj_scroll_to_y(b, 230, LV_ANIM_OFF);
    run(300); snap("mock-settings-b");
    lv_obj_scroll_to_y(b, 460, LV_ANIM_OFF);
    run(300); snap("mock-settings-c");
    lv_obj_scroll_to_y(b, 9999, LV_ANIM_OFF);
    run(300); snap("mock-settings-d");

    b = mock_screen("Personalization", NULL);
    mock_row(b, "Appearance", "Dark, accent colour, wallpaper", 0);
    mock_row(b, "Layout", "Navigation bar, home screen, status bar", 0);
    mock_row(b, "Shells and themes", "Holo, Froyo, installed themes", 0);
    mock_row(b, "Brightness and sleep", "Auto, screen off after 1 minute", 0);
    mock_row(b, "Rotation", "Auto", 0);
    run(300); snap("mock-personal");

    b = mock_screen("Appearance", NULL);
    mock_hdr(b, "COLOURS");
    mock_swatches(b);
    purr_ui_switch(b, "Dark mode", 1, NULL);
    mock_hdr(b, "WALLPAPER");
    mock_row(b, "Wallpaper", "On the start, lock and sign-in screens", 0);
    mock_hdr(b, "EFFECTS");
    purr_ui_switch(b, "Transparency effects", 1, NULL);
    run(300); snap("mock-appearance");

    b = mock_screen("Shells and themes", NULL);
    mock_hdr(b, "LOOK");
    mock_row(b, "Holo", "The 4.4 look, built in", 1);
    mock_row(b, "Froyo", "The 2.2 look, built in (coming back)", 0);
    mock_hdr(b, "INSTALLED THEMES");
    mock_row(b, "Type", "Installed. Tap to use, hold to remove", 0);
    mock_row(b, "Get more", "Open the Store", 0);
    run(300); snap("mock-shells");

    b = mock_screen("Updates", NULL);
    mock_hdr(b, "SYSTEM");
    mock_row(b, "PURR OS 1.3.0", "Up to date. Checked today 21:40", 0);
    mock_row(b, "Check for updates", NULL, 0);
    mock_hdr(b, "CHANNEL");
    mock_row(b, "Stable", "Tested releases", 1);
    mock_row(b, "Beta", "Developer mode only. Shows the build id", 0);
    mock_hdr(b, "REINSTALL");
    mock_row(b, "Reinstall PURR OS", "Keeps your files and accounts", 0);
    run(300); snap("mock-updates");

    b = mock_screen("Messages", "+");
    mock_thread_row(b, "Mum", "Are you home for dinner?", "20:41", 0x1BA1E2, 1);
    mock_thread_row(b, "Dev crew", "The OTA works on the T-Deck now", "19:05", 0xAA00FF, 1);
    mock_thread_row(b, "Alex", "Sent a picture", "Mon", 0x66A818, 0);
    mock_thread_row(b, "Mesh channel 2", "Node 4f21: weather is clear", "Sun", 0xF472D0, 0);
    mock_thread_row(b, "Sam", "Thanks!", "Fri", 0x0050EF, 0);
    run(300); snap("mock-msg-list");

    b = mock_screen("Mum", "...");
    mock_bubble(b, "Are you home for dinner?", 0, "20:41");
    mock_bubble(b, "Yes, back at seven", 1, "20:43");
    mock_bubble(b, "Good. I made the soup you like", 0, "20:44");
    mock_compose(b);
    run(300); snap("mock-msg-thread");
}
#endif


int main(int argc, char **argv)
{
    g_prefix = argc > 1 ? argv[1] : "";
    lv_init();
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(d, flush_cb);
    lv_display_set_buffers(d, buf, NULL, sizeof(buf), LV_DISPLAY_RENDER_MODE_FULL);
    host_register_settings();
#ifdef CONFIG_PURR_SHELL_HOLO          /* what main.c / oobe_ui.c do for the built-in Holo shell: the Android skin with the 4.4 look */
    purr_theme_set_skin(PURR_SKIN_ANDROID);
    purr_theme_set_holo_look(1);
#endif
    purr_theme_init();
#ifdef HOST_APP_STORE
    app_store_frames();
#elif defined(HOST_APP_DEVICES)            /* only the app's own pages */
    app_devices_frames();
    return 0;
#endif
#ifdef CONFIG_PURR_SHELL_HOLO
    mock_remote();
    mock_apps();                                   /* the Settings and Messages proposals first: no wizard has been started yet, so no wizard timer is running */
#endif

    char name[32];

    /* the first run of a blank device */
    g_reasons = PURR_RR_BLANK | PURR_RR_NO_SYSTEM;
    purr_oobe_start(PURR_OOBE_PART_LOADER, &k_ops, 0);
    run(400);
    snap("loader-first");
    fresh();
    g_reasons = PURR_RR_ALTERED | PURR_RR_REPEATED;

    /* the bootloader allowed a dev server: one extra page before the install */
    g_devrec = 1;
    purr_oobe_start(PURR_OOBE_PART_LOADER, &k_ops, 0);
    run(300);
    press("OK");
    run(500);
    press("HomeWifi");
    run(500);
    press("Next");
    run(900);
    snap("loader-dev-0");
    press("Claudes_Mac");
    run(700);
    snap("loader-dev-1");
    fresh();
    g_devrec = 0;

    /* part 1: the recovery loader. Each page is reached the way a person would: by pressing the buttons. */
    g_bg = -1;
    purr_oobe_start(PURR_OOBE_PART_LOADER, &k_ops, 0);
    run(400);
    snap("loader-0");
    press("OK");
    run(600);
    snap("loader-1");
    press("HomeWifi");              /* a remembered network: it connects without a password */
    run(600);
    press("Next");
    run(900);                       /* the legal text is "downloaded" (read from the file) */
    snap("loader-2");
    press("Continue");
    run(300);
    snap("loader-3");

#ifndef CONFIG_PURR_SHELL_HOLO
    /* part 2: KittenOS first boot, with the install still running in the background */
    fresh();
    g_bg = 240;
    purr_oobe_start(PURR_OOBE_PART_FIRSTBOOT, &k_ops, 0);
    run(300);
    snap("first-0");
    press("Next");
    run(300);
    settext(0, "catto"); settext(1, "mypassword"); settext(2, "mypassword");
    run(200);
    g_bg = 480;
    snap("first-1");
    press("Next");                  /* creates the account (a job), then moves on */
    run(800);
    g_bg = 700;
    run(100);
    snap("first-2");
    press("Next");
    run(300);
    g_bg = 1000;
    run(700);
    { lv_obj_t *b = find_button(lv_screen_active(), "Finish"); printf("finish button disabled=%d\n", b ? lv_obj_has_state(b, LV_STATE_DISABLED) : -1); }
    snap("first-3");

#else
    /* the built-in Holo shell's first run: six pages (Welcome, Wi-Fi, licence, account, look and time, done), each opened directly, with the install running behind them */
    {
        static const int bg_at[6] = {-1, -1, -1, 420, 700, 1000};      /* the install starts when Next leaves the licence page */
        static const char *const holo_name[6] = {"holo-0", "holo-1", "holo-2", "holo-3", "holo-4", "holo-5"};
        for (int i = 0; i < 6; i++) {
            fresh();
            g_bg = bg_at[i];
            purr_oobe_start(PURR_OOBE_PART_FIRSTBOOT, &k_ops, i);
            run(500);
            if (i == 3) { settext(0, "catto"); settext(1, "mypassword"); settext(2, "mypassword"); run(200); }
            snap(holo_name[i]);
        }
    }
#endif

#ifdef CONFIG_PURR_SHELL_ANDROID
    /* the Froyo skin's first run: six pages (the owner's draft), each opened directly, the install at three points of its progress */
    static const int bg_at[7] = {240, 240, 240, 240, 240, 620, 1000};
    for (int i = 0; i < 7; i++) {
        char name[16];
        fresh();
        g_bg = bg_at[i];
        purr_oobe_start(PURR_OOBE_PART_FIRSTBOOT, &k_ops, i);
        run(500);
        if (i == 2) { settext(0, "catto"); settext(1, "mypassword"); settext(2, "mypassword"); run(200); }
        snprintf(name, sizeof(name), "froyo-%d", i);
        snap(name);
    }
    fresh();
    g_bg = 300;
    purr_oobe_start(PURR_OOBE_PART_FIRSTBOOT, &k_ops, 5);
    run(300);
    snap("froyo-5-early");

    /* the legal page as the connection test: the text could not be loaded */
    g_legal_fail = 1;
    fresh();
    g_bg = 240;
    purr_oobe_start(PURR_OOBE_PART_FIRSTBOOT, &k_ops, 4);
    run(600);
    snap("froyo-legal-fail");
    g_legal_fail = 0;

    /* the install could not get online: the Wi-Fi page already in the list is the one that comes, not a second one (this was seven pages) */
    purr_oobe_ops_t k_need = k_ops;
    k_need.need_wifi = fake_need;
    fresh();
    g_bg = 240;
    purr_oobe_start(PURR_OOBE_PART_FIRSTBOOT, &k_need, 0);
    run(300);
    press("Next");
    run(400);
    snap("froyo-needwifi");
#endif
    return 0;
}
