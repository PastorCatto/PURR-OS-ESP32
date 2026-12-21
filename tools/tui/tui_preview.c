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
    purr_tui_text(t, 1, 0, small ? "PURR OS Loader" : "PURR OS Recovery Loader", st->bar);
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
    purr_tui_text(t, 1, 0, "PURR OS Recovery Loader", st->bar);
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
    return write_ppm(argv[1], "waveshare-menu-paper", &t, &purr_tui_font_8x8, &purr_tui_theme_paper) != 0;
}
