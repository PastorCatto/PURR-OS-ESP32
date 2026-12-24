/* Paints mock-up screens of the text UI (plan1.md D26) with the real grid, font, renderer, input model and widgets (purr_tui_ui.c), and writes them as PPM files.
 * The screens are mock-ups: the loader's real screens do not exist yet, so this shows the look and the widgets, not the loader.
 * Built and run by preview.py; usage: tui_preview <outdir> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "purr_tui.h"
#include "purr_tui_font.h"
#include "purr_tui_render.h"
#include "purr_tui_ui.h"
#include "purr_bk.h"
#include "purr_finish.h"

typedef struct {
    uint8_t desk, bar, dlg, dlg_title, hot, warn, key, keyhot, bar_ok;
} style_t;

static const style_t k_dos = {PURR_TUI_ATTR(PURR_TUI_LCYAN, PURR_TUI_BLUE), PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_LGREY),
                              PURR_TUI_ATTR(PURR_TUI_WHITE, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_WHITE, PURR_TUI_BLACK), PURR_TUI_ATTR(PURR_TUI_RED, PURR_TUI_LGREY),
                              PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_CYAN), PURR_TUI_ATTR(PURR_TUI_RED, PURR_TUI_CYAN), PURR_TUI_ATTR(PURR_TUI_GREEN, PURR_TUI_LGREY)};
/* The phosphor themes map the 16 colours to brightness steps of one hue, so the roles are chosen by brightness: bars and dialogs black on light grey (mid
 * brightness), the highlight and the warning white on black (strongest). */
static const style_t k_phos = {PURR_TUI_ATTR(PURR_TUI_LGREY, PURR_TUI_BLACK), PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_LGREY),
                               PURR_TUI_ATTR(PURR_TUI_WHITE, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_WHITE, PURR_TUI_BLACK), PURR_TUI_ATTR(PURR_TUI_WHITE, PURR_TUI_BLACK),
                               PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_WHITE, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_WHITE, PURR_TUI_LGREY)};
/* Paper: the usual light-on-dark attributes come out dark on white (see purr_tui_theme_paper), the highlight is the inverse. */
static const style_t k_paper = {PURR_TUI_ATTR(PURR_TUI_LGREY, PURR_TUI_BLACK), PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_LGREY, PURR_TUI_BLACK),
                                PURR_TUI_ATTR(PURR_TUI_LGREY, PURR_TUI_BLACK), PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_LGREY, PURR_TUI_BLACK),
                                PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_BLACK, PURR_TUI_LGREY), PURR_TUI_ATTR(PURR_TUI_LGREY, PURR_TUI_BLACK)};

/* The loader's front screen: why you are here, and what you can do. */
static void screen_menu(purr_tui_t *t, const style_t *st, int small)
{
    static const char *const full[7] = {"Start KittenOS", "Repair the broken part", "Reinstall (keep my files)", "Choose a version or channel", "Wi-Fi and dev server", "Show the log", "Reboot"};
    static const char *const brief[7] = {"Start KittenOS", "Repair", "Reinstall", "Version / channel", "Wi-Fi", "Show the log", "Reboot"};
    const char *const *items = small ? brief : full;
    purr_tui_clear(t, st->desk);
    purr_tui_fill(t, (purr_tui_rect_t){0, 0, t->cols, 1}, ' ', st->bar);
    purr_tui_text(t, 1, 0, "Broken Kitty", st->bar);
    purr_tui_text(t, t->cols - 4, 0, "1.3", st->bar);
    purr_tui_rect_t d = small ? (purr_tui_rect_t){1, 2, t->cols - 3, 19} : (purr_tui_rect_t){2, 1, t->cols - 4, 12};
    purr_tui_dialog(t, d, "Why you are here", st->dlg, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 2, small ? "Boot failed x3" : "Boot failed 3 times: watchdog", st->warn);
    purr_tui_menu_t m;
    purr_tui_menu_init(&m, items, 7);
    m.sel = 1;
    purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
    purr_tui_rect_t mr = {d.x + 1, d.y + (small ? 5 : 4), d.w - 2, small ? 14 : 7};
    purr_tui_menu_draw(t, &m, mr, small ? 2 : 1, look);
    purr_tui_text(t, mr.x + mr.w - 3, mr.y + (small ? 2 : 1), "\x1A", st->hot);        /* the arrow on the highlighted row */
    if (small) {
        const char *k[2] = {"Next", "Pick"}, *l[2] = {" ", " "};
        purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 2);
        purr_tui_text(t, 2, t->rows - 3, "Slot A ok  Slot B ok", st->desk);
    } else {
        const char *k[4] = {"Enter", "Esc", "\x18\x19", "F1"}, *l[4] = {"Select", "Back", "Move", "Help"};
        purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 4);
    }
}

/* The update screen: a progress bar and a log pane. */
static void screen_install(purr_tui_t *t, const style_t *st)
{
    purr_tui_clear(t, st->desk);
    purr_tui_fill(t, (purr_tui_rect_t){0, 0, t->cols, 1}, ' ', st->bar);
    purr_tui_text(t, 1, 0, "Broken Kitty", st->bar);
    purr_tui_text(t, t->cols - 4, 0, "1.3", st->bar);
    purr_tui_rect_t d = {2, 2, t->cols - 4, 11};
    purr_tui_dialog(t, d, "Reinstalling", st->dlg, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 2, "Fetching KittenOS 1.3 from the", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 3, "release channel", st->dlg);
    purr_tui_hbar(t, d.x + 2, d.y + 5, d.w - 10, 62, 100, st->dlg_title);
    purr_tui_text(t, d.x + d.w - 7, d.y + 5, " 62%", st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 7, "\xFB verify \xFB erase > write . boot", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 8, "Do not switch off.", st->warn);
    const char *k[2] = {"Esc", "F2"}, *l[2] = {"Cancel", "Show log"};
    purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 2);
}


/* ---- v2: the split the owner asked for (2026-12-21). The loader is basic: restore from Wi-Fi or from an SD card, nothing else. KittenOS has the control. ---- */

static void frame(purr_tui_t *t, const style_t *st, const char *title)
{
    purr_tui_clear(t, st->desk);
    purr_tui_fill(t, (purr_tui_rect_t){0, 0, t->cols, 1}, ' ', st->bar);
    purr_tui_text(t, 1, 0, title, st->bar);
    purr_tui_text(t, t->cols - 4, 0, "1.3", st->bar);
}

static void keys4(purr_tui_t *t, const style_t *st, const char *a, const char *b)
{
    const char *k[4] = {"Enter", "Esc", "\x18\x19", "F1"}, *l[4] = {a, b, "Move", "Help"};
    purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 4);
}

static void list_menu(purr_tui_t *t, const style_t *st, purr_tui_rect_t r, const char *const *items, int n, int sel, int pitch)
{
    purr_tui_menu_t m;
    purr_tui_menu_init(&m, items, n);
    m.sel = sel;
    purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
    purr_tui_menu_draw(t, &m, r, pitch, look);
    purr_tui_text(t, r.x + r.w - 3, r.y + sel * pitch, "\x1A", st->hot);
}

/* Loader, front: the reason, and only the choices a person in trouble needs. */
static void v2_loader_home(purr_tui_t *t, const style_t *st, int small)
{
    static const char *const full[5] = {"Restore over Wi-Fi", "Restore from the SD card", "Harden this device", "More control (KittenOS)", "Reboot"};
    static const char *const brief[5] = {"Wi-Fi restore", "SD card restore", "Harden", "KittenOS", "Reboot"};
    frame(t, st, "Broken Kitty");
    purr_tui_rect_t d = small ? (purr_tui_rect_t){1, 2, t->cols - 3, 17} : (purr_tui_rect_t){2, 1, t->cols - 4, 12};
    purr_tui_dialog(t, d, "Restore PURR OS", st->dlg, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 2, small ? "Boot failed x3" : "Boot failed 3 times: watchdog", st->warn);
    list_menu(t, st, (purr_tui_rect_t){d.x + 1, d.y + 4, d.w - 2, small ? 10 : 5}, small ? brief : full, 5, 0, small ? 2 : 1);
    if (!small) {
        purr_tui_text(t, d.x + 2, d.y + 10, "Your files are kept.", st->dlg);
    }
    if (small) {
        const char *k[2] = {"Next", "Pick"}, *l[2] = {" ", " "};
        purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 2);
    } else {
        keys4(t, st, "Select", "Back");
    }
}

/* Loader, SD card: what was found on the card, and one button. */
static void v2_loader_sd(purr_tui_t *t, const style_t *st, int small, int found)
{
    frame(t, st, "Broken Kitty");
    purr_tui_rect_t d = small ? (purr_tui_rect_t){1, 2, t->cols - 3, 17} : (purr_tui_rect_t){2, 1, t->cols - 4, 12};
    purr_tui_dialog(t, d, "From the SD card", st->dlg, st->dlg_title);
    int y = d.y + 2;
    if (found) {
        purr_tui_text(t, d.x + 2, y++, small ? "Card: 14 GB" : "Card found: 14 GB", st->dlg);
        y++;
        purr_tui_text(t, d.x + 2, y++, "\xFB KittenOS   1.3", st->dlg);
        purr_tui_text(t, d.x + 2, y++, "\xFB Kernel     1.3", st->dlg);
        purr_tui_text(t, d.x + 2, y++, "\xFB Loader     1.3", st->dlg);
        y++;
        purr_tui_text(t, d.x + 2, y++, small ? "All signed." : "All signed by PURR.", st->dlg_title);
        const char *b[2] = {"Restore", "Back"};
        purr_tui_buttons_t bt;
        purr_tui_buttons_init(&bt, b, 2);
        purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
        purr_tui_buttons_draw(t, &bt, d.x + 2, d.y + d.h - 3, look);
    } else {
        purr_tui_text(t, d.x + 2, y++, small ? "No card found." : "No SD card found.", st->warn);
        y++;
        purr_tui_text(t, d.x + 2, y++, small ? "Put in a card with" : "Put in a card that has the", st->dlg);
        purr_tui_text(t, d.x + 2, y++, small ? "/purr-recovery" : "/purr-recovery folder.", st->dlg);
        const char *b[2] = {"Retry", "Back"};
        purr_tui_buttons_t bt;
        purr_tui_buttons_init(&bt, b, 2);
        purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
        purr_tui_buttons_draw(t, &bt, d.x + 2, d.y + d.h - 3, look);
    }
    if (small) {
        const char *k[2] = {"Next", "Pick"}, *l[2] = {" ", " "};
        purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 2);
    } else {
        keys4(t, st, "Select", "Back");
    }
}

/* Loader, Wi-Fi: pick a network, type the password. */
static void v2_loader_wifi(purr_tui_t *t, const style_t *st)
{
    static const char *const nets[4] = {"HomeNet       \xFE\xFE\xFE\xFE", "Neighbour-5G  \xFE\xFE\xFE", "CoffeeShop    \xFE\xFE", "Other network..."};
    frame(t, st, "Broken Kitty");
    purr_tui_rect_t d = {2, 1, t->cols - 4, 13};
    purr_tui_dialog(t, d, "Wi-Fi", st->dlg, st->dlg_title);
    list_menu(t, st, (purr_tui_rect_t){d.x + 1, d.y + 1, d.w - 2, 4}, nets, 4, 0, 1);
    purr_tui_text(t, d.x + 2, d.y + 6, "Password", st->dlg);
    char buf[32] = "hunter2hunter2";
    purr_tui_field_t f;
    purr_tui_field_init(&f, buf, sizeof(buf), 1);
    f.len = (int)strlen(buf);
    f.cur = f.len;
    purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
    purr_tui_field_draw(t, &f, d.x + 2, d.y + 7, d.w - 6, 1, look);
    const char *b[2] = {"Connect", "Back"};
    purr_tui_buttons_t bt;
    purr_tui_buttons_init(&bt, b, 2);
    purr_tui_buttons_draw(t, &bt, d.x + 2, d.y + d.h - 3, look);
    keys4(t, st, "Select", "Back");
}

/* The work screen, shared by both sources: the same steps, a different first line. */
static void v2_run(purr_tui_t *t, const style_t *st, const char *from, int pct)
{
    frame(t, st, "Broken Kitty");
    purr_tui_rect_t d = {2, 2, t->cols - 4, 11};
    purr_tui_dialog(t, d, "Restoring", st->dlg, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 2, "Reading KittenOS 1.3", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 3, from, st->dlg);
    purr_tui_hbar(t, d.x + 2, d.y + 5, d.w - 10, pct, 100, st->dlg_title);
    char n[8];
    snprintf(n, sizeof(n), "%3d%%", pct);
    purr_tui_text(t, d.x + d.w - 7, d.y + 5, n, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 7, "\xFB verify \xFB erase > write . boot", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 8, "Do not switch off.", st->warn);
    const char *k[1] = {"F2"}, *l[1] = {"Show log"};
    purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 1);
}

/* KittenOS: the full set of recovery tools. */
static void v2_kitten_menu(purr_tui_t *t, const style_t *st)
{
    static const char *const items[9] = {"Reinstall (keep my files)", "Repair the broken part", "Choose version or channel", "Choose the source",
                                         "Wi-Fi and dev server", "Browse the SD card", "Show the log", "Wipe everything...", "Reboot"};
    frame(t, st, "KittenOS 2  Recovery");
    purr_tui_rect_t d = {1, 1, t->cols - 2, 13};
    purr_tui_dialog(t, d, "What do you want to do?", st->dlg, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 1, "Boot failed 3 times: watchdog", st->warn);
    list_menu(t, st, (purr_tui_rect_t){d.x + 1, d.y + 2, d.w - 2, 9}, items, 9, 1, 1);
    keys4(t, st, "Select", "Back");
}

/* KittenOS: where the restore comes from. */
static void v2_kitten_source(purr_tui_t *t, const style_t *st)
{
    frame(t, st, "KittenOS 2  Recovery");
    purr_tui_rect_t d = {2, 1, t->cols - 4, 13};
    purr_tui_dialog(t, d, "Where from?", st->dlg, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 2, "(\x07) Release channel, over Wi-Fi", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 4, "( ) SD card  /purr-recovery", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 6, "( ) Dev server  10.0.2.2:47801", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 8, "Channel: release   Version: 1.3", st->dlg);
    const char *b[2] = {"Use this", "Back"};
    purr_tui_buttons_t bt;
    purr_tui_buttons_init(&bt, b, 2);
    purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
    purr_tui_buttons_draw(t, &bt, d.x + 2, d.y + d.h - 3, look);
    keys4(t, st, "Select", "Back");
}

/* KittenOS: the one destructive action, made hard to do by accident. */
static void v2_kitten_wipe(purr_tui_t *t, const style_t *st)
{
    frame(t, st, "KittenOS 2  Recovery");
    purr_tui_rect_t d = {2, 2, t->cols - 4, 11};
    purr_tui_dialog(t, d, "Wipe everything?", st->dlg, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 2, "This erases your files,", st->warn);
    purr_tui_text(t, d.x + 2, d.y + 3, "accounts and settings for good.", st->warn);
    purr_tui_text(t, d.x + 2, d.y + 5, "Type ERASE to go on:", st->dlg);
    char buf[16] = "ERA";
    purr_tui_field_t f;
    purr_tui_field_init(&f, buf, sizeof(buf), 0);
    f.len = (int)strlen(buf);
    f.cur = f.len;
    purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
    purr_tui_field_draw(t, &f, d.x + 2, d.y + 6, 12, 1, look);
    const char *b[2] = {"Wipe", "Cancel"};
    purr_tui_buttons_t bt;
    purr_tui_buttons_init(&bt, b, 2);
    bt.focus = 1;
    purr_tui_buttons_draw(t, &bt, d.x + 2, d.y + 8, look);
    keys4(t, st, "Select", "Back");
}

/* Loader only: harden the device with a lock block that PURR signed. The loader checks the signature; it holds no key. */
static void v2_loader_harden(purr_tui_t *t, const style_t *st, int found)
{
    frame(t, st, "Broken Kitty");
    purr_tui_rect_t d = {1, 1, t->cols - 2, 13};
    purr_tui_dialog(t, d, "Harden this device", st->dlg, st->dlg_title);
    if (found) {
        purr_tui_text(t, d.x + 2, d.y + 1, "\xFB Lock block found, signed by PURR", st->dlg);
        purr_tui_text(t, d.x + 2, d.y + 3, "Developer mode is locked out for", st->warn);
        purr_tui_text(t, d.x + 2, d.y + 4, "good. Only a reflash undoes it.", st->warn);
        purr_tui_text(t, d.x + 2, d.y + 6, "Type HARDEN to go on:", st->dlg);
        char buf[16] = "HARD";
        purr_tui_field_t f;
        purr_tui_field_init(&f, buf, sizeof(buf), 0);
        f.len = (int)strlen(buf);
        f.cur = f.len;
        purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
        purr_tui_field_draw(t, &f, d.x + 2, d.y + 7, 12, 1, look);
        const char *b[2] = {"Harden", "Cancel"};
        purr_tui_buttons_t bt;
        purr_tui_buttons_init(&bt, b, 2);
        bt.focus = 1;
        purr_tui_buttons_draw(t, &bt, d.x + 2, d.y + 9, look);
    } else {
        purr_tui_text(t, d.x + 2, d.y + 1, "No lock block found.", st->warn);
        purr_tui_text(t, d.x + 2, d.y + 3, "Put it on an SD card in", st->dlg);
        purr_tui_text(t, d.x + 2, d.y + 4, "/purr-recovery/lock.blk, or", st->dlg);
        purr_tui_text(t, d.x + 2, d.y + 5, "connect to Wi-Fi to fetch it.", st->dlg);
        const char *b[3] = {"SD card", "Wi-Fi", "Back"};
        purr_tui_buttons_t bt;
        purr_tui_buttons_init(&bt, b, 3);
        purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
        purr_tui_buttons_draw(t, &bt, d.x + 2, d.y + 8, look);
    }
    keys4(t, st, "Select", "Back");
}

/* Loader, after Wi-Fi: which version to restore. Beta only shows with developer mode; Legacy is for emergencies. */
static void v2_loader_version(purr_tui_t *t, const style_t *st, int dev)
{
    static const char *const with_beta[4] = {"Stable    1.3", "Beta      1.3 (dev)", "Legacy versions", "Back"};
    static const char *const no_beta[3] = {"Stable    1.3", "Legacy versions", "Back"};
    frame(t, st, "Broken Kitty");
    purr_tui_rect_t d = {1, 1, t->cols - 2, 13};
    purr_tui_dialog(t, d, "Which version?", st->dlg, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 1, "Connected: CatNet", st->dlg);
    list_menu(t, st, (purr_tui_rect_t){d.x + 1, d.y + 3, d.w - 2, 4}, dev ? with_beta : no_beta, dev ? 4 : 3, 0, 1);
    purr_tui_text(t, d.x + 2, d.y + 8, dev ? "Beta: for testers, may break." : "Beta needs developer mode.", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 10, "Stable is the safe choice.", st->dlg);
    keys4(t, st, "Select", "Back");
}

/* Loader, legacy: older releases, with a warning before an older system replaces a newer one. */
static void v2_loader_legacy(purr_tui_t *t, const style_t *st, int confirm)
{
    static const char *const rel[4] = {"1.2", "1.1", "1.0.1", "1.0.0"};
    frame(t, st, "Broken Kitty");
    purr_tui_rect_t d = {1, 1, t->cols - 2, 13};
    purr_tui_dialog(t, d, "Legacy versions", st->dlg, st->dlg_title);
    list_menu(t, st, (purr_tui_rect_t){d.x + 1, d.y + 1, d.w - 2, 4}, rel, 4, 1, 1);
    purr_tui_text(t, d.x + 2, d.y + 6, "Installed now: 1.3", st->dlg);
    if (confirm) {
        purr_tui_text(t, d.x + 2, d.y + 7, "1.1 is OLDER than 1.3.", st->warn);
        purr_tui_text(t, d.x + 2, d.y + 8, "Older systems may lack fixes.", st->warn);
        const char *b[2] = {"Install 1.1", "Cancel"};
        purr_tui_buttons_t bt;
        purr_tui_buttons_init(&bt, b, 2);
        bt.focus = 1;
        purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
        purr_tui_buttons_draw(t, &bt, d.x + 2, d.y + 10, look);
    }
    keys4(t, st, "Select", "Back");
}

/* Loader, after a check failed: only for an unhardened device, only after the administrator signs in. */
static void v2_loader_relax(purr_tui_t *t, const style_t *st, int signed_in)
{
    frame(t, st, "Broken Kitty");
    purr_tui_rect_t d = {1, 1, t->cols - 2, 13};
    purr_tui_dialog(t, d, "Checks failed", st->dlg, st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 1, "This system is failing to boot.", st->warn);
    purr_tui_look_t look = {st->dlg, st->hot, st->dlg};
    if (!signed_in) {
        purr_tui_text(t, d.x + 2, d.y + 3, "Administrator password:", st->dlg);
        char buf[16] = "****";
        purr_tui_field_t f;
        purr_tui_field_init(&f, buf, sizeof(buf), 0);
        f.len = (int)strlen(buf);
        f.cur = f.len;
        purr_tui_field_draw(t, &f, d.x + 2, d.y + 4, 16, 1, look);
        purr_tui_text(t, d.x + 2, d.y + 7, "Sign in to see your options.", st->dlg);
    } else {
        purr_tui_text(t, d.x + 2, d.y + 3, "You can switch the security checks", st->dlg);
        purr_tui_text(t, d.x + 2, d.y + 4, "off for now to see if that fixes", st->dlg);
        purr_tui_text(t, d.x + 2, d.y + 5, "it. It leaves you open to risks,", st->dlg);
        purr_tui_text(t, d.x + 2, d.y + 6, "so if it works, update soon.", st->dlg);
        const char *b[2] = {"Switch off", "Leave on"};
        purr_tui_buttons_t bt;
        purr_tui_buttons_init(&bt, b, 2);
        bt.focus = 1;
        purr_tui_buttons_draw(t, &bt, d.x + 2, d.y + 9, look);
    }
    keys4(t, st, "Select", "Back");
}

/* Second stage: the real purr_finish screen (the loader's look), driven by a fake poll. */
static int fin_pct, fin_fail;
static const char *fin_msg;
static int fin_poll(void *ctx, char *msg, size_t cap)
{
    (void)ctx;
    snprintf(msg, cap, "%s", fin_msg);
    return fin_fail ? -2 : fin_pct * 10;
}
static void v2_finish(purr_tui_t *t, const style_t *st, const char *what, int pct, int failed)
{
    (void)st;
    purr_finish_t f;
    fin_pct = pct;
    fin_fail = failed;
    fin_msg = failed ? "No network." : what;
    purr_finish_init(&f, &purr_bk_style_dos, fin_poll, NULL, 0);
    purr_finish_tick(&f, 300);
    f.hint = failed ? "Enter: choose Wi-Fi" : NULL;
    purr_finish_draw(&f, t);
}

/* The Wi-Fi screen the second stage shows when it needs a network: the REAL Broken Kitty one (purr_bk.c) over made-up networks. */
static int fw_wired(void *c) { (void)c; return 0; }
static const char *fw_reason(void *c) { (void)c; return NULL; }
static int fw_scan(void *c, purr_bk_ap_t *out, int max)
{
    (void)c;
    static const purr_bk_ap_t ap[] = {{"HomeNet", -52, 1}, {"Workshop 2.4", -67, 1}, {"Cafe Guest", -74, 0}};
    int n = max < 3 ? max : 3;
    memcpy(out, ap, (size_t)n * sizeof(ap[0]));
    return n;
}
static int fw_start(void *c, purr_bk_job_t k, const char *a, const char *b) { (void)c; (void)k; (void)a; (void)b; return 0; }
static int fw_job(void *c, purr_bk_job_t k, char *msg, size_t cap, int *per) { (void)c; (void)k; (void)msg; (void)cap; (void)per; return 0; }
static void v2_finish_wifi(purr_tui_t *t)
{
    static const purr_bk_ops_t ops = {.reason = fw_reason, .wired = fw_wired, .scan_results = fw_scan, .job_start = fw_start, .job_poll = fw_job};
    static purr_bk_t bk;
    purr_bk_init(&bk, &ops, NULL, &purr_bk_style_dos, 40, 15, 0);
    bk.app_title = "PURR OS";
    purr_bk_open_wifi(&bk);
    for (int i = 0; i < 4 && bk.screen != PURR_BK_WIFI; i++) {
        purr_bk_tick(&bk, 300);
    }
    purr_bk_draw(&bk, t);
}

/* The version picker drawn by the REAL Broken Kitty screens (purr_bk.c), driven by keys over a small stand-in system. */
static int rk_pick = PURR_PICK_OLDER;
static const char *rk_reason(void *c) { (void)c; return "Check failed."; }
static int rk_wired(void *c) { (void)c; return 1; }
static void rk_sd(void *c, purr_bk_sd_t *o) { (void)c; memset(o, 0, sizeof(*o)); }
static purr_bk_lock_t rk_lock(void *c) { (void)c; return PURR_BK_LOCK_NONE; }
static int rk_scan(void *c, purr_bk_ap_t *o, int max) { (void)c; (void)o; (void)max; return 0; }
static int rk_start(void *c, purr_bk_job_t k, const char *a, const char *b) { (void)c; (void)k; (void)a; (void)b; return 0; }
static int rk_poll(void *c, purr_bk_job_t k, char *m, size_t cap, int *pm) { (void)c; (void)k; (void)m; (void)cap; (void)pm; return 0; }
static void rk_none(void *c) { (void)c; }
static int rk_versions(void *c, purr_bk_ver_t *o, int max)
{
    static const purr_bk_ver_t v[4] = {{"Stable", "1.3.0", 0}, {"Beta", "1.3.0", 0}, {"Edge", "", 0}, {"PURR OS", "1.1", 1}};
    (void)c;
    int n = max < 4 ? max : 4;
    memcpy(o, v, (size_t)n * sizeof(o[0]));
    return n;
}
static int rk_do_pick(void *c, int i) { (void)c; (void)i; return rk_pick; }
static const char *rk_installed(void *c) { (void)c; return "1.3.0"; }
static const purr_bk_ops_t rk_ops = {rk_reason, rk_wired, rk_sd, rk_lock, rk_scan, rk_start, rk_poll, rk_none, rk_none, NULL, NULL, NULL, NULL, NULL,
                                     rk_versions, rk_do_pick, rk_installed};

static void rk_key(purr_bk_t *bk, int k)
{
    purr_tui_event_t ev = {PURR_TUI_EV_KEY, k, 0, 0};
    purr_bk_event(bk, &ev);
}

/* page: 0 the list, 1 legacy, 2 older, 3 older below the floor (weaken), 4 hardened */
static void rk_screen(purr_tui_t *t, int page, int small)
{
    purr_bk_t bk;
    rk_pick = page == 3 ? PURR_PICK_WEAKEN : page == 4 ? PURR_PICK_HARDENED : PURR_PICK_OLDER;
    purr_bk_init(&bk, &rk_ops, NULL, small ? &purr_bk_style_paper : &purr_bk_style_dos, t->cols, t->rows, small);
    rk_key(&bk, PURR_TUI_K_ENTER);
    for (int i = 0; i < 4; i++) {
        purr_bk_tick(&bk, 100);
    }
    if (page >= 1) {
        for (int i = 0; i < 3; i++) {
            rk_key(&bk, PURR_TUI_K_DOWN);
        }
        rk_key(&bk, PURR_TUI_K_ENTER);
    }
    if (page >= 2) {
        rk_key(&bk, PURR_TUI_K_ENTER);
    }
    purr_bk_draw(&bk, t);
}

static int write_ppm(const char *dir, const char *name, const purr_tui_t *t, const purr_tui_font_t *f, const purr_tui_theme_t *th)
{
    int w = t->cols * f->w, h = t->rows * f->h;
    uint16_t *fb = malloc((size_t)w * (size_t)h * sizeof(*fb));
    if (fb == NULL) {
        return -1;
    }
    purr_tui_render_all(t, f, th, fb);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        free(fb);
        return -1;
    }
    fprintf(fp, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        uint16_t p = fb[i];
        uint8_t rgb[3] = {(uint8_t)(((p >> 11) & 31) * 255 / 31), (uint8_t)(((p >> 5) & 63) * 255 / 63), (uint8_t)((p & 31) * 255 / 31)};
        fwrite(rgb, 1, 3, fp);
    }
    fclose(fp);
    free(fb);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: tui_preview <outdir>\n");
        return 2;
    }
    static purr_tui_cell_t front[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS], shown[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS];
    purr_tui_t t;
    const purr_tui_theme_t *themes[3] = {&purr_tui_theme_dos, &purr_tui_theme_amber, &purr_tui_theme_green};
    char name[64];
    for (int i = 0; i < 3; i++) {
        purr_tui_init(&t, 40, 15, front, shown);
        screen_menu(&t, i == 0 ? &k_dos : &k_phos, 0);
        if (i == 0) {                                   /* the pointer, as it is drawn over the screen: an inverted cell */
            purr_tui_input_t in;
            purr_tui_in_init(&in, 40, 15, 8, 16);
            purr_tui_in_trackball(&in, 0, 0, 0);
            purr_tui_in_touch(&in, 20 * 8 + 3, 7 * 16 + 5, 1);
            purr_tui_in_overlay(&t, &in);
        }
        snprintf(name, sizeof(name), "tdeck-menu-%s", themes[i]->name);
        if (write_ppm(argv[1], name, &t, &purr_tui_font_8x16, themes[i]) != 0) {
            return 1;
        }
        purr_tui_init(&t, 40, 15, front, shown);
        screen_install(&t, i == 0 ? &k_dos : &k_phos);
        snprintf(name, sizeof(name), "tdeck-install-%s", themes[i]->name);
        if (write_ppm(argv[1], name, &t, &purr_tui_font_8x16, themes[i]) != 0) {
            return 1;
        }
    }
    purr_tui_init(&t, 25, 25, front, shown);
    screen_menu(&t, &k_paper, 1);
    if (write_ppm(argv[1], "waveshare-menu-paper", &t, &purr_tui_font_8x8, &purr_tui_theme_paper) != 0) {
        return 1;
    }
    /* the v2 screens: the loader is basic (Wi-Fi or SD card), KittenOS has the control */
#define V2(name, call) do { purr_tui_init(&t, 40, 15, front, shown); call; if (write_ppm(argv[1], "tdeck-v2-" name, &t, &purr_tui_font_8x16, &purr_tui_theme_dos) != 0) return 1; } while (0)
    V2("1-loader-home", v2_loader_home(&t, &k_dos, 0));
    V2("2-loader-sd", v2_loader_sd(&t, &k_dos, 0, 1));
    V2("3-loader-sd-none", v2_loader_sd(&t, &k_dos, 0, 0));
    V2("4-loader-wifi", v2_loader_wifi(&t, &k_dos));
    V2("5-run-from-sd", v2_run(&t, &k_dos, "from the SD card", 38));
    V2("6-run-from-wifi", v2_run(&t, &k_dos, "from the release channel", 62));
    V2("7-kitten-menu", v2_kitten_menu(&t, &k_dos));
    V2("8-kitten-source", v2_kitten_source(&t, &k_dos));
    V2("9-kitten-wipe", v2_kitten_wipe(&t, &k_dos));
    V2("a-loader-harden", v2_loader_harden(&t, &k_dos, 1));
    V2("b-loader-harden-nolock", v2_loader_harden(&t, &k_dos, 0));
    V2("c-loader-version", v2_loader_version(&t, &k_dos, 1));
    V2("d-loader-version-nodev", v2_loader_version(&t, &k_dos, 0));
    V2("e-loader-legacy", v2_loader_legacy(&t, &k_dos, 0));
    V2("f-loader-legacy-confirm", v2_loader_legacy(&t, &k_dos, 1));
    V2("g-loader-relax-signin", v2_loader_relax(&t, &k_dos, 0));
    V2("h-loader-relax-offer", v2_loader_relax(&t, &k_dos, 1));
    V2("j-finish-modules", v2_finish(&t, &k_dos, "(3/3) Installing modules", 46, 0));
    V2("k-finish-failed", v2_finish(&t, &k_dos, "", 30, 1));
    V2("l-finish-wifi", v2_finish_wifi(&t));
    static const char *const rk_names[5] = {"1-versions", "2-legacy", "3-older", "4-older-weaken", "5-older-hardened"};
    for (int i = 0; i < 5; i++) {
        purr_tui_init(&t, 40, 15, front, shown);
        rk_screen(&t, i, 0);
        snprintf(name, sizeof(name), "tdeck-bk-%s", rk_names[i]);
        if (write_ppm(argv[1], name, &t, &purr_tui_font_8x16, &purr_tui_theme_dos) != 0) {
            return 1;
        }
        purr_tui_init(&t, 25, 25, front, shown);
        rk_screen(&t, i, 1);
        snprintf(name, sizeof(name), "waveshare-bk-%s", rk_names[i]);
        if (write_ppm(argv[1], name, &t, &purr_tui_font_8x8, &purr_tui_theme_paper) != 0) {
            return 1;
        }
    }
    purr_tui_init(&t, 25, 25, front, shown);
    v2_loader_home(&t, &k_paper, 1);
    if (write_ppm(argv[1], "waveshare-v2-1-loader-home", &t, &purr_tui_font_8x8, &purr_tui_theme_paper) != 0) {
        return 1;
    }
    purr_tui_init(&t, 25, 25, front, shown);
    v2_loader_sd(&t, &k_paper, 1, 1);
    return write_ppm(argv[1], "waveshare-v2-2-loader-sd", &t, &purr_tui_font_8x8, &purr_tui_theme_paper) != 0;
}
