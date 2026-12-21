/* Paints mock-up screens of the text UI (plan1.md D26) with the real grid, font and renderer, and writes them as PPM files.
 * The screens are drawn with the primitives only: the widgets and the loader's real screens do not exist yet, so this shows the look, not the product.
 * Built and run by preview.py; usage: tui_preview <outdir> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "purr_tui.h"
#include "purr_tui_font.h"
#include "purr_tui_render.h"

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

static void centered(purr_tui_t *t, int x, int w, int y, const char *s, uint8_t attr)
{
    int n = (int)strlen(s);
    purr_tui_text(t, x + (w - n) / 2, y, s, attr);
}

static void dialog(purr_tui_t *t, purr_tui_rect_t r, const char *title, const style_t *st)
{
    purr_tui_shadow(t, r);
    purr_tui_fill(t, r, ' ', st->dlg);
    purr_tui_box(t, r, 1, st->dlg);
    char tt[48];
    snprintf(tt, sizeof(tt), " %s ", title);
    centered(t, r.x, r.w, r.y, tt, st->dlg_title);
}

static void keybar(purr_tui_t *t, int y, const style_t *st, const char *const *keys, const char *const *labels, int n)
{
    purr_tui_fill(t, (purr_tui_rect_t){0, y, t->cols, 1}, ' ', st->key);
    int x = 1;
    for (int i = 0; i < n; i++) {
        x += purr_tui_text(t, x, y, keys[i], st->keyhot) + 1;
        x += purr_tui_text(t, x, y, labels[i], st->key) + 1;
    }
}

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
    dialog(t, d, "Why you are here", st);
    purr_tui_text(t, d.x + 2, d.y + 2, small ? "Boot failed x3" : "Boot failed 3 times: watchdog", st->warn);
    int y0 = d.y + (small ? 5 : 4);
    for (int i = 0; i < 7; i++) {
        int sel = i == 1;
        int row = y0 + i * (small ? 2 : 1);      /* a finger needs two rows on the small screen */
        if (sel) {
            purr_tui_fill(t, (purr_tui_rect_t){d.x + 2, row, d.w - 4, 1}, ' ', st->hot);
        }
        purr_tui_text(t, d.x + 3, row, items[i], sel ? st->hot : st->dlg);
        if (sel) {
            purr_tui_put(t, d.x + d.w - 4, row, PURR_TUI_RIGHT, st->hot);
        }
    }
    if (small) {
        const char *k[2] = {"Next", "Pick"}, *l[2] = {" ", " "};
        keybar(t, t->rows - 1, st, k, l, 2);
        purr_tui_text(t, 2, t->rows - 3, "Slot A ok  Slot B ok", st->desk);
    } else {
        const char *k[4] = {"Enter", "Esc", "\x18\x19", "F1"}, *l[4] = {"Select", "Back", "Move", "Help"};
        keybar(t, t->rows - 1, st, k, l, 4);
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
    dialog(t, d, "Reinstalling", st);
    purr_tui_text(t, d.x + 2, d.y + 2, "Fetching KittenOS 1.3 from the", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 3, "release channel", st->dlg);
    purr_tui_hbar(t, d.x + 2, d.y + 5, d.w - 10, 62, 100, st->dlg_title);
    purr_tui_text(t, d.x + d.w - 7, d.y + 5, " 62%", st->dlg_title);
    purr_tui_text(t, d.x + 2, d.y + 7, "\xFB verify \xFB erase > write . boot", st->dlg);
    purr_tui_text(t, d.x + 2, d.y + 8, "Do not switch off.", st->warn);
    const char *k[2] = {"Esc", "F2"}, *l[2] = {"Cancel", "Show log"};
    keybar(t, t->rows - 1, st, k, l, 2);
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
