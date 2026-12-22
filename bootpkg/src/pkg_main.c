/*
 * PURR OS boot package: the boot menu (bootloader/SPEC.md section 9). The look is pkg_ui.c: one frame (mark,
 * wordmark, status chips) and a bottom band that changes; here the band is the entry list and a draining bar.
 *
 * The menu rules are PurrOS/components/coreos/src/purr_menu.c, shared with the host
 * tests. This file draws it and feeds it keys and time.
 *
 * Version 0.3: on the keyboard boards the menu is only up when it is needed (the bootloader decides, and says why in the services: held Space, a start
 * that failed, a system that did not verify, or Settings asking). A normal start is the splash (SPLASH, then KEYCHECK for the menu key) and no menu at all.
 */
#include <stdint.h>

#include "board.h"
#include "pkg_hw.h"
#include "pkg_ui.h"
#include "purr_abi.h"
#include "purr_menu.h"

#define TICK_MS 50
#if defined(PKG_UI_IPOD) || defined(PKG_UI_FB)
#define Y_ABOVE_TEXT 190
#else
#define Y_ABOVE_TEXT 188
#endif

/* No snprintf here: these build the few strings the menu shows. */
static void put_str(char *dst, int *n, const char *s)
{
    while (*s && *n < 47) dst[(*n)++] = *s++;
    dst[*n] = '\0';
}

/* The display is brought up by whichever call comes first (a progress call from the bootloader while it verifies,
 * or the menu), and the frame is drawn once: the menu then continues on the same screen without clearing it. */
static int s_up, s_frame;

static int bring_up(const purr_boot_services_t *svc)
{
    if (!s_up) {
        hw_init(svc);
        if (hw_display_init() != 0) {
            return 0;
        }
        s_up = 1;
#ifdef BOARD_CODENAME
        svc->log("bootpkg: " BOARD_CODENAME " (" BOARD_NAME ")");
#endif
        svc->log("bootpkg: display up");
        svc->log(hw_secure_boot_enabled() ? "bootpkg: secure boot HW = ON" : "bootpkg: secure boot HW = off");
    }
    return 1;
}

#if BOARD_HAS_KEYBOARD
static void put_num(char *dst, int *n, int v)
{
    char t[6];
    int k = 0;
    if (v <= 0) t[k++] = '0';
    while (v > 0 && k < 5) { t[k++] = (char)('0' + v % 10); v /= 10; }
    while (k > 0 && *n < 47) dst[(*n)++] = t[--k];
    dst[*n] = '\0';
}
#endif

/* The status chips under the wordmark, in priority order (pkg_ui_chips drops the last ones that do not fit):
 * the development-mode mark if it applies, the policy the bootloader is enforcing and whether its trust block is
 * signed, the chip's hardware Secure Boot (only when it is on), and the input. */
static int build_chips(const purr_boot_services_t *svc, ui_chip_t *c)
{
    static const char *const modes[] = {"OFF", "WARN", "ENFORCE", "WARN"};
    int n = 0;
    if (svc->version >= 2) {
        uint32_t s = svc->secure_state;
        if (s & PURR_SECST_DEV) {
            c[n].label = "DEV MODE"; c[n++].kind = UI_CHIP_HOT;
        }
        c[n].label = modes[PURR_SECST_MODE(s)];
        c[n++].kind = PURR_SECST_MODE(s) == 2 ? UI_CHIP_OK : UI_CHIP_WARN;
        if (!(s & PURR_SECST_DEV)) {
            c[n].label = (s & PURR_SECST_SIGNED) ? "SIGNED" : "UNSIGNED";
            c[n++].kind = (s & PURR_SECST_SIGNED) ? UI_CHIP_OK : UI_CHIP_WARN;
        }
    }
    if (hw_secure_boot_enabled()) {
        c[n].label = "HW SB on"; c[n++].kind = UI_CHIP_OK;
    }
#if BOARD_HAS_KEYBOARD
    c[n].label = hw_kbd_ok() ? "kbd ok" : "NO KBD";
    c[n++].kind = hw_kbd_ok() ? UI_CHIP_OK : UI_CHIP_WARN;
#else
    c[n].label = "BOOT / PWR"; c[n++].kind = UI_CHIP_PLAIN;
#endif
    return n;
}

#if !BOARD_HAS_KEYBOARD          /* the e-ink board keeps the original menu; the keyboard boards use kbd_menu() below */
typedef struct {
    const purr_menu_part_t *mp;
    int preferred;
} menu_view_t;

/* The entry rows (or the message when there is nothing to show). */
static void draw_band(const purr_menu_t *m, const menu_view_t *v)
{
    ui_clear_band();
    if (!purr_menu_visible(m)) {
        ui_row(0, "No system found...", "", 0, 0);
        return;
    }
    for (int i = 0; i < m->count; i++) {
        int part = m->entries[i].part;
        int usable = part < 0 || v->mp[part].bootable;
        const char *tag = part == v->preferred && part >= 0 ? "default" : (!usable ? "unusable" : "");
        ui_row(i, m->entries[i].label, tag, i == m->selected, usable);
    }
    if (m->no_boot_options) {
        ui_row(m->count, "Nothing to boot.", "", 0, 0);
    }
}

/* How much of the countdown is left, 0..1000; 0 once a key has stopped it. */
static int countdown_per_mille(const purr_menu_t *m)
{
    if (!m->counting || m->elapsed_ms >= m->timeout_ms) {
        return 0;
    }
    return (int)((m->timeout_ms - m->elapsed_ms) * 1000u / m->timeout_ms);
}

static void draw_footer(const purr_menu_t *m)
{
    ui_bar(countdown_per_mille(m));
    char foot[48];
    int n = 0;
    foot[0] = '\0';
    int s = purr_menu_seconds_left(m);
    if (s >= 0) {
        char d[2] = {(char)('0' + (s % 10)), 0};
        put_str(foot, &n, "Booting in ");
        put_str(foot, &n, d);
        put_str(foot, &n, "...");
        ui_above(foot, "any key stops");
    } else {
#if BOARD_HAS_KEYBOARD
        ui_above("W up   S down   D select", 0);
#else
        ui_above("BOOT=down  PWR=up", 0);
#endif
    }
    hw_flush();
}

#endif

#ifdef PKG_UI_FB
/* The lock status for the boot logo: 0 locked, 1 unlocked (development mode), 2 not enforced or not signed. */
static int lock_state(const purr_boot_services_t *svc)
{
    if (svc->version < 2) {
        return 2;
    }
    uint32_t s = svc->secure_state;
    if (s & PURR_SECST_DEV) {
        return 1;
    }
    return PURR_SECST_MODE(s) == 2 && (s & PURR_SECST_SIGNED) ? 0 : 2;
}

static int has_text(const char *s, const char *needle)
{
    for (; *s; s++) {
        int i = 0;
        while (needle[i] && s[i] == needle[i]) i++;
        if (!needle[i]) return 1;
    }
    return 0;
}

/* The boot logo of the OS that is about to start: its wordmark and the padlock. */
static void fb_logo(const purr_boot_services_t *svc, int recovery)
{
    ui_set_word(recovery ? PKG_BRAND_RECOVERY : PKG_BRAND_PRODUCT);
    ui_lock(lock_state(svc));
    ui_frame();
    s_frame = 1;
    hw_flush();
}
#endif

/* A progress call from the bootloader: "Verifying <slot>" and how far along. */
static void draw_progress(const purr_boot_services_t *svc, const char *label, int per_mille)
{
#if BOARD_HAS_KEYBOARD                      /* a slow e-ink panel would spend seconds on every refresh */
    if (!bring_up(svc)) {
        return;
    }
#ifdef PKG_UI_FB                            /* the boot logo and the lock, and nothing that moves or says anything while the bootloader checks */
    (void)per_mille;
    if (!s_frame) {
        fb_logo(svc, label[0] == 'K' && label[1] == 'i');
    }
    return;
#endif
    ui_chip_t chips[5];
    if (!s_frame) {
        ui_frame();
        s_frame = 1;
    }
    char stage[48], pct[8];
    int n = 0, m = 0;
    if (per_mille >= 1000) {
        put_str(stage, &n, "Verified");
    } else {
        put_str(stage, &n, "Verifying ");
        put_str(stage, &n, label);
    }
    put_num(pct, &m, per_mille / 10);
    put_str(pct, &m, "%");
    ui_above(stage, pct);
    ui_bar(per_mille);
    ui_chips(chips, build_chips(svc, chips));
    hw_flush();
#else
    (void)svc; (void)label; (void)per_mille;
#endif
}

#if !BOARD_HAS_KEYBOARD
/* The last screen before the bootloader takes over: the same frame, the bar full. */
static void draw_handoff(const purr_boot_services_t *svc, const char *what)
{
    ui_chip_t chips[5];
    char stage[48];
    int n = 0;
    put_str(stage, &n, what);
    ui_splash(chips, build_chips(svc, chips), stage, "100%", 1000);
}

#endif

#if BOARD_HAS_KEYBOARD

/* The normal-start screen: logo, version, the stage line, the chips. No bar. (The fastboot look: the OS's wordmark and the padlock only.) */
static int stage_splash(const purr_boot_services_t *svc, const char *what)
{
    if (!bring_up(svc)) {
        return 0;
    }
#ifdef PKG_UI_FB
    fb_logo(svc, has_text(what, PKG_BRAND_RECOVERY) || has_text(what, "ecovery"));
    return 0;
#endif
    ui_chip_t chips[5];
    ui_frame();
    s_frame = 1;
    ui_centred(Y_ABOVE_TEXT, what, UI_WHITE);
    ui_chips(chips, build_chips(svc, chips));
    hw_flush();
    return 0;
}

/* Watches the keyboard for `ms`; 1 if Space was pressed. Anything already waiting in the controller counts (it was pressed while the system was
 * being checked). */
static int stage_keycheck(const purr_boot_services_t *svc, int ms)
{
    if (!bring_up(svc)) {
        return 0;
    }
    for (int t = 0; t <= ms; t += 10) {
        char c;
        while ((c = hw_key()) != 0) {
            if (c == ' ') {
                return 1;
            }
        }
        hw_delay_ms(10);
    }
    return 0;
}

static const char *display_name(const char *label, int problem)
{
    if (label[0] == 'K' && label[1] == 'e') {                   /* "Kernel" */
        return PKG_BRAND_PRODUCT;
    }
    if (problem && label[0] == 'K' && label[1] == 'i') {        /* "KittenOS" */
        return "Start recovery";
    }
    if (problem && label[0] == 'B') {                           /* "Broken Kitty": on a failed check it is the rescue mode, by that name */
        return "Rescue mode";
    }
    return label;
}

static int is_kittenos(const char *label) { return label[0] == 'K' && label[1] == 'i'; }

static void put_secs(char *dst, int *n, int s)
{
    char t[4];
    int k = 0;
    if (s <= 0) t[k++] = '0';
    while (s > 0 && k < 3) { t[k++] = (char)('0' + s % 10); s /= 10; }
    while (k > 0 && *n < 47) dst[(*n)++] = t[--k];
    dst[*n] = '\0';
}

#ifndef PKG_UI_FB
typedef struct {
    int problem;                      /* the system did not verify: heading in orange, the reason in the description */
    int rows_y;
} kview_t;

static void kbd_draw_rows(const purr_menu_t *m, const kview_t *v, const purr_menu_part_t *mp, int nparts)
{
    ui_clear_rect(v->rows_y, UI_ROW_PITCH * 4);
    int row = 0;
    for (int i = 0; i < m->count; i++, row++) {
        const char *lab = m->entries[i].part >= 0 ? m->entries[i].label : (m->entries[i].part == -2 ? "Restart" : "Broken Kitty");
        ui_menu_row(v->rows_y + row * UI_ROW_PITCH, display_name(lab, v->problem), i == m->default_sel ? "default" : "", 1, i == m->selected, 1);
    }
    for (int p = 0; p < nparts && row < 4; p++) {                     /* what is not bootable, listed but never selectable */
        if (!mp[p].bootable) {
            ui_menu_row(v->rows_y + row * UI_ROW_PITCH, display_name(mp[p].label, v->problem), "unusable", 0, 0, 0);
            row++;
        }
    }
}

static void kbd_draw_desc(const purr_boot_services_t *svc, const purr_menu_t *m, const kview_t *v)
{
    ui_clear_rect(UI_Y_DESC - 2, 24);
    const char *l1 = 0, *l2 = 0;
    if (v->problem) {
        l1 = svc->detail1;
        l2 = svc->detail2;
    } else if (m->entries[m->selected].part == -2) {
        l1 = "Restarts the device.";
    } else if (m->entries[m->selected].part == -1) {
        l1 = "Starts Broken Kitty.";
        l2 = "Restore from Wi-Fi or an SD card.";
    } else if (m->entries[m->selected].part >= 0) {
        const char *lab = m->entries[m->selected].label;
        if (is_kittenos(lab)) {
            l1 = "Repairs or reinstalls " PKG_BRAND_PRODUCT ".";
            l2 = "Your files are kept.";
        } else if (lab[0] == 'K') {
            l1 = "Starts " PKG_BRAND_PRODUCT " normally.";
        }
    }
    if (l1) ui_left(UI_Y_DESC, l1, UI_GREY);
    if (l2) ui_left(UI_Y_DESC2, l2, UI_GREY);
}

static void kbd_draw_foot(const purr_boot_services_t *svc, const purr_menu_t *m, const kview_t *v)
{
    ui_clear_rect(UI_Y_FOOT, 22);
    ui_centred(UI_Y_HINT, "W up   S down   D select", UI_GREY);
    int s = purr_menu_seconds_left(m);
    if (s >= 0) {
        char line[48];
        int n = 0;
        put_str(line, &n, display_name(m->entries[m->default_sel].label, v->problem));
        put_str(line, &n, " starts in ");
        put_secs(line, &n, s);
        put_str(line, &n, " s");
        ui_centred(UI_Y_COUNT, line, UI_GREY);
    }
    (void)svc;
}

static int kbd_menu(const purr_boot_services_t *svc, const purr_boot_part_t *parts, int n, int preferred)
{
    purr_menu_part_t mp[PURR_PKG_MAX_PARTS];
    for (int i = 0; i < n; i++) {
        int j = 0;
        for (; j < 15 && parts[i].name[j]; j++) mp[i].label[j] = parts[i].name[j];
        mp[i].label[j] = '\0';
        mp[i].bootable = parts[i].bootable;
    }
    int reason = svc->version >= 4 ? (int)svc->menu_reason : PURR_MENU_WHY_KEY;
    kview_t v = {reason == PURR_MENU_WHY_NO_VERIFY, 0};
    v.rows_y = v.problem ? UI_ROWS_Y_PROBLEM : UI_ROWS_Y;

    purr_menu_t m;
    purr_menu_init(&m, mp, n, preferred);
    /* A bootloader older than services version 4 shows this menu on EVERY start (it has no idea the menu is now only for trouble), so it must not wait
     * 20 seconds each time: it keeps the old three. A current bootloader says how long (menu_idle_ms). */
    if (!m.no_boot_options) {
        m.timeout_ms = svc->version >= 4 && svc->menu_idle_ms >= 1000 ? svc->menu_idle_ms : 3000;
    }
    if (v.problem) {
        purr_menu_add_restart(&m);
    }
    purr_menu_add_loader(&m);
    ui_chip_t chips[5];
    ui_frame_small();
    s_frame = 1;
    if (v.problem) {
        ui_left(UI_Y_HEAD + 4, PKG_BRAND_PRODUCT " did not pass its check.", UI_WARN);
    } else {
        if (reason == PURR_MENU_WHY_LAST_FAILED) {
            ui_left(UI_Y_HEAD + 4, PKG_BRAND_PRODUCT " did not start last time.", UI_WARN);
        } else {
            ui_heading(UI_Y_HEAD, "Boot menu", UI_WHITE);
        }
        ui_left(UI_Y_SUB, "Pick what to start.", UI_GREY);
    }
    ui_rule(UI_Y_RULE);
    ui_chips(chips, build_chips(svc, chips));
    hw_key();
    kbd_draw_rows(&m, &v, mp, n);
    kbd_draw_desc(svc, &m, &v);
    kbd_draw_foot(svc, &m, &v);
    hw_flush();

    int last_sel = m.selected, last_secs = purr_menu_seconds_left(&m), last_kbd = hw_kbd_ok();
    purr_menu_result_t r = {PURR_MENU_ACT_NONE, -1};
    while (r.action == PURR_MENU_ACT_NONE) {
        hw_delay_ms(TICK_MS);
        hw_tick(TICK_MS);
        r = purr_menu_step(&m, TICK_MS, purr_key_from_char(hw_key()));
        if (hw_kbd_ok() != last_kbd) {
            last_kbd = hw_kbd_ok();
            ui_chips(chips, build_chips(svc, chips));
        }
        if (m.selected != last_sel) {
            kbd_draw_rows(&m, &v, mp, n);
            kbd_draw_desc(svc, &m, &v);
        }
        int secs = purr_menu_seconds_left(&m);
        if (secs != last_secs || m.selected != last_sel) {
            kbd_draw_foot(svc, &m, &v);
        }
        last_sel = m.selected;
        last_secs = secs;
    }

    if (r.action == PURR_MENU_ACT_RESTART) {
        svc->log("bootpkg: restart chosen");
        return PURR_PKG_CHOICE_RESTART;
    }
    if (r.action == PURR_MENU_ACT_BOOT) {
        svc->log("bootpkg: booting the chosen slot");
        stage_splash(svc, is_kittenos(mp[r.index].label) ? "Starting " PKG_BRAND_RECOVERY : "Starting " PKG_BRAND_PRODUCT);
        return r.index;
    }
    svc->log("bootpkg: starting internet recovery");
    stage_splash(svc, "Starting Broken Kitty");
    return PURR_PKG_CHOICE_INTERNET_RECOVERY;
}

#else  /* PKG_UI_FB: the fastboot look draws one choice at a time (pkg_ui_fastboot.inc) */

static const char *entry_label(const purr_menu_t *m, int i)
{
    return m->entries[i].part >= 0 ? m->entries[i].label : (m->entries[i].part == -2 ? "Restart" : "Broken Kitty");
}

static void fb_upper(char *dst, const char *src)
{
    int n = 0;
    for (; src[n] && n < 23; n++) dst[n] = (src[n] >= 'a' && src[n] <= 'z') ? (char)(src[n] - 32) : src[n];
    dst[n] = '\0';
}

/* The choice in the middle of the screen: its name in capitals and colour, and what it does. */
static void fb_draw_choice(const purr_menu_t *m, int problem)
{
    const char *lab = entry_label(m, m->selected);
    char big[24];
    uint16_t col = UI_WHITE;
    const char *d1 = 0, *d2 = 0;
    if (m->entries[m->selected].part == -2) {
        fb_upper(big, "Restart");
        col = UI_WARN;
        d1 = "Restarts the device.";
    } else if (m->entries[m->selected].part < 0) {
        fb_upper(big, problem ? "Rescue mode" : "Broken Kitty");
        col = UI_ORANGE;
        d1 = problem ? "If you're seeing this," : "Starts Broken Kitty.";
        d2 = problem ? "you REALLY broke it." : 0;
    } else if (is_kittenos(lab)) {
        fb_upper(big, problem ? "Start recovery" : lab);
        col = UI_ORANGE;
        d1 = "Repairs or reinstalls " PKG_BRAND_PRODUCT ".";
        d2 = "Your files are kept.";
    } else if (lab[0] == 'K') {
        fb_upper(big, "Start");
        col = UI_GREEN;
        d1 = "Starts " PKG_BRAND_PRODUCT " normally.";
    } else {
        fb_upper(big, lab);
    }
    ui_fb_choice(big, col, d1, d2);
}

static void fb_draw_foot(const purr_menu_t *m, int problem)
{
    int s = purr_menu_seconds_left(m);
    char line[48];
    int n = 0;
    if (s >= 0) {
        const char *lab = entry_label(m, m->default_sel);
        put_str(line, &n, lab[0] == 'K' && lab[1] == 'e' ? PKG_BRAND_PRODUCT : display_name(lab, problem));
        put_str(line, &n, " starts in ");
        put_secs(line, &n, s);
        put_str(line, &n, " s");
    } else {
        put_str(line, &n, "Waiting for D");
    }
    ui_fb_foot("W / S move     D select", line);
}

/* The information block: what the bootloader is enforcing, in "LABEL - value" lines. */
static void fb_draw_info(const purr_boot_services_t *svc)
{
    static const char *const modes[] = {"off", "warn", "enforce", "warn"};
    int r = 0;
#ifdef BOARD_CODENAME
    ui_fb_info(r++, "PRODUCT NAME", BOARD_CODENAME, UI_WHITE);
#endif
    ui_fb_info(r++, "BOOT PACKAGE", PKG_VERSION, UI_WHITE);
    if (svc->version >= 2) {
        uint32_t s = svc->secure_state;
        ui_fb_info(r++, "SIGNING", (s & PURR_SECST_SIGNED) ? "production" : "unsigned", (s & PURR_SECST_SIGNED) ? UI_WHITE : UI_WARN);
        ui_fb_info(r++, "TRUST", modes[PURR_SECST_MODE(s)], PURR_SECST_MODE(s) == 2 ? UI_WHITE : UI_WARN);
        ui_fb_info(r++, "LOCK STATE", (s & PURR_SECST_DEV) ? "unlocked (dev mode)" : "locked", (s & PURR_SECST_DEV) ? UI_ORANGE : UI_WHITE);
    }
    ui_fb_info(r++, "HW SECURE BOOT", hw_secure_boot_enabled() ? "on" : "off", UI_WHITE);
    if (!hw_kbd_ok()) {
        ui_fb_info(r++, "KEYBOARD", "not answering", UI_WARN);
    }
}

static int kbd_menu(const purr_boot_services_t *svc, const purr_boot_part_t *parts, int n, int preferred)
{
    purr_menu_part_t mp[PURR_PKG_MAX_PARTS];
    for (int i = 0; i < n; i++) {
        int j = 0;
        for (; j < 15 && parts[i].name[j]; j++) mp[i].label[j] = parts[i].name[j];
        mp[i].label[j] = '\0';
        mp[i].bootable = parts[i].bootable;
    }
    int reason = svc->version >= 4 ? (int)svc->menu_reason : PURR_MENU_WHY_KEY;
    int problem = reason == PURR_MENU_WHY_NO_VERIFY;
    purr_menu_t m;
    purr_menu_init(&m, mp, n, preferred);
    if (!m.no_boot_options) {
        m.timeout_ms = svc->version >= 4 && svc->menu_idle_ms >= 1000 ? svc->menu_idle_ms : 3000;
    }     /* see the other look's menu: an old bootloader shows this every start */
    if (problem) {
        purr_menu_add_restart(&m);
    }
    purr_menu_add_loader(&m);
    if (problem) {                                        /* a failed check: rescue mode (Broken Kitty) is the default and opens by itself after a short count */
        for (int i = 0; i < m.count; i++) {
            if (m.entries[i].part == -1) {
                m.selected = m.default_sel = i;
            }
        }
        m.timeout_ms = 5000;
        m.counting = 1;
    }
    ui_frame_small();
    s_frame = 1;
    if (problem) {
        ui_fb_header("CHECK FAILED", svc->detail1 && svc->detail1[0] ? svc->detail1 : PKG_BRAND_PRODUCT " did not pass its check.", UI_WARN);
        if (svc->detail2 && svc->detail2[0]) hw_text(76, 44, svc->detail2, UI_GREY, UI_BLACK, 1);
    } else if (reason == PURR_MENU_WHY_LAST_FAILED) {
        ui_fb_header("START FAILED", PKG_BRAND_PRODUCT " did not start last time.", UI_WARN);
    } else {
        ui_fb_header("BOOT MENU", PKG_BRAND_PRODUCT " bootloader", UI_WARN);
    }
    hw_key();
    fb_draw_info(svc);
    fb_draw_choice(&m, problem);
    fb_draw_foot(&m, problem);
    hw_flush();

    int last_sel = m.selected, last_secs = purr_menu_seconds_left(&m);
    purr_menu_result_t r = {PURR_MENU_ACT_NONE, -1};
    while (r.action == PURR_MENU_ACT_NONE) {
        hw_delay_ms(TICK_MS);
        hw_tick(TICK_MS);
        r = purr_menu_step(&m, TICK_MS, purr_key_from_char(hw_key()));
        int secs = purr_menu_seconds_left(&m);
        if (m.selected != last_sel) {
            fb_draw_choice(&m, problem);
        }
        if (secs != last_secs || m.selected != last_sel) {
            fb_draw_foot(&m, problem);
        }
        last_sel = m.selected;
        last_secs = secs;
    }

    if (r.action == PURR_MENU_ACT_RESTART) {
        svc->log("bootpkg: restart chosen");
        return PURR_PKG_CHOICE_RESTART;
    }
    if (r.action == PURR_MENU_ACT_BOOT) {
        svc->log("bootpkg: booting the chosen slot");
        stage_splash(svc, is_kittenos(mp[r.index].label) ? "Starting " PKG_BRAND_RECOVERY : "Starting " PKG_BRAND_PRODUCT);
        return r.index;
    }
    svc->log("bootpkg: starting internet recovery");
    stage_splash(svc, "Starting Broken Kitty");
    return PURR_PKG_CHOICE_INTERNET_RECOVERY;
}
#endif

#endif /* BOARD_HAS_KEYBOARD */

extern const char *g_sysver;               /* pkg_ui.c */

int purr_pkg_entry(const purr_boot_services_t *svc, const purr_boot_part_t *parts,
                   int nparts, int preferred)
{
    g_sysver = svc->version >= 5 ? svc->system_version : NULL;      /* an older bootloader has no such field: the package shows its own number */
    if (nparts < 0) {                       /* a stage call (purr_abi.h); `parts` is the label or the stage text */
#if BOARD_HAS_KEYBOARD
        if (-nparts == PURR_PKG_STAGE_SPLASH) {
            return stage_splash(svc, (const char *)parts);
        }
        if (-nparts == PURR_PKG_STAGE_KEYCHECK) {
            return stage_keycheck(svc, preferred);
        }
#endif
        if (-nparts == PURR_PKG_STAGE_VERIFY) {
            draw_progress(svc, (const char *)parts, preferred);
        }
        return 0;
    }
    if (!bring_up(svc)) {
        return -1;
    }
#if BOARD_HAS_KEYBOARD
    return kbd_menu(svc, parts, nparts > PURR_PKG_MAX_PARTS ? PURR_PKG_MAX_PARTS : nparts, preferred);
#else

    for (;;) {
        purr_menu_part_t mp[PURR_PKG_MAX_PARTS];
        int n = nparts > PURR_PKG_MAX_PARTS ? PURR_PKG_MAX_PARTS : nparts;
        for (int i = 0; i < n; i++) {
            int j = 0;
            for (; j < 15 && parts[i].name[j]; j++) mp[i].label[j] = parts[i].name[j];
            mp[i].label[j] = '\0';
            mp[i].bootable = parts[i].bootable;
        }

        purr_menu_t m;
        purr_menu_init(&m, mp, n, preferred);
        if (!m.no_boot_options) {
            m.timeout_ms = svc->version >= 4 && svc->menu_idle_ms >= 1000 ? svc->menu_idle_ms : 3000;     /* see kbd_menu() */
        }
        purr_menu_add_loader(&m);
        menu_view_t view = {mp, preferred};
        ui_chip_t chips[5];
        hw_key();
        if (!s_frame) {
            ui_frame();
            s_frame = 1;
        }
        ui_chips(chips, build_chips(svc, chips));
        draw_band(&m, &view);
        draw_footer(&m);

        int last_sel = m.selected, last_secs = purr_menu_seconds_left(&m);
        int last_vis = purr_menu_visible(&m);
        int last_kbd = hw_kbd_ok();
        int last_step = countdown_per_mille(&m) * UI_BAR_STEPS / 1000;
        purr_menu_result_t r = {PURR_MENU_ACT_NONE, -1};
        while (r.action == PURR_MENU_ACT_NONE) {
            hw_delay_ms(TICK_MS);
            hw_tick(TICK_MS);
            r = purr_menu_step(&m, TICK_MS, purr_key_from_char(hw_key()));
            if (hw_kbd_ok() != last_kbd) {
                last_kbd = hw_kbd_ok();
                ui_chips(chips, build_chips(svc, chips));       /* the keyboard chip changed */
                hw_flush();
            }
            int secs = purr_menu_seconds_left(&m), vis = purr_menu_visible(&m);
            int step = countdown_per_mille(&m) * UI_BAR_STEPS / 1000;
            if (m.selected != last_sel || vis != last_vis) {
                draw_band(&m, &view);
            }
            if (secs != last_secs || vis != last_vis || m.selected != last_sel || step != last_step) {
                draw_footer(&m);
            }
            last_sel = m.selected;
            last_secs = secs;
            last_vis = vis;
            last_step = step;
        }

        if (r.action == PURR_MENU_ACT_BOOT) {
            svc->log("bootpkg: booting the chosen slot");
            char what[48];
            int w = 0;
            put_str(what, &w, "Starting ");
            put_str(what, &w, mp[r.index].label);
            draw_handoff(svc, what);
            return r.index;
        }
        svc->log("bootpkg: starting internet recovery");
        draw_handoff(svc, "Starting Broken Kitty");
        return PURR_PKG_CHOICE_INTERNET_RECOVERY;
    }
#endif /* BOARD_HAS_KEYBOARD */
}
