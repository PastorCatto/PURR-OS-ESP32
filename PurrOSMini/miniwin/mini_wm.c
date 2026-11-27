/* mini_wm.c - see mini_wm.h. The user side of MiniWin: the desktop, its taskbar, and the apps as windows (plan1.md "Mini PDA desktop = MiniWin with real windows", stage 2):
 * Terminal (purr_rdterm.h: local commands, and a shell on the paired host), Wi-Fi, Remote setup and Preferences. Everything runs on one task: MiniWin's message loop. A step that
 * has to wait (a scan, a connection, the remote shell's answer) blocks it for that time, as the drawn screens did. */
#include "mini_wm.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "miniwin.h"
#include "dialogs/dialog_text_entry.h"
#include "ui/ui_button.h"
#include "ui/ui_list_box.h"
#include "miniwin_settings.h"

#include "mini_board.h"
#include "mini_link.h"
#include "mini_px.h"
#include "mini_setup.h"
#include "mini_touch.h"
#include "mini_ui.h"
#include "mini_wifi.h"
#include "purr_rdterm.h"

static const char *TAG = "mini-wm";

#define TASKBAR_H 22
#define WIN_X 4
#define WIN_Y 2
#define WIN_W 312
#define WIN_H (MINI_H - TASKBAR_H - 6)
#define WIN_FLAGS (MW_WINDOW_FLAG_HAS_BORDER | MW_WINDOW_FLAG_HAS_TITLE_BAR | MW_WINDOW_FLAG_CAN_BE_CLOSED | MW_WINDOW_FLAG_IS_VISIBLE)
/* the Windows 95 look: silver surfaces, a navy title bar (miniwin_config.h), white and dark grey bevels */
#define W95_GREY 0xC0C0C0
#define W95_WHITE 0xFFFFFF
#define W95_SHADOW 0x808080
#define W95_DARK 0x404040
#define W95_NAVY 0x000080
#define W95_TEAL 0x008080
#define CTRL_FLAGS (MW_CONTROL_FLAG_IS_VISIBLE | MW_CONTROL_FLAG_IS_ENABLED)

static volatile int s_leave;
static volatile int s_action = -1;                 /* an app or panel item chosen, done in the main loop (never inside a message handler): 0..3 apps, 10..14 control panel, 100 back to the home screen */

/* ---------------------------------------------------------------- the assert hook */

void mw_debug_print_assert(bool expression, const char *function_name, int32_t line_number, const char *message)
{
    if (!expression) {
        ESP_LOGE("miniwin", "assert %s:%ld %s", function_name != NULL ? function_name : "?", (long)line_number, message != NULL ? message : "");
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();                      /* a window manager that asserts has lost its state: start over rather than hang */
    }
}

/* ---------------------------------------------------------------- small helpers */

static void set_label(char *dst, size_t cap, const char *src)
{
    snprintf(dst, cap, "%s", src);
}

static void new_button(mw_handle_t *h, mw_ui_button_data_t *d, int16_t x, int16_t y, mw_handle_t parent, const char *label)
{
    set_label(d->button_label, sizeof(d->button_label), label);
    *h = mw_ui_button_add_new(x, y, parent, CTRL_FLAGS, d);
}

static void kb_open(const char *title, mw_handle_t owner, int secret);
static void raised(const mw_gl_draw_info_t *d, int16_t x, int16_t y, int16_t w, int16_t h);
static void sunken(const mw_gl_draw_info_t *d, int16_t x, int16_t y, int16_t w, int16_t h);

/* text asked for with the on-screen keyboard (the bottom of the screen); a password is shown as stars */
static void text_dialog(const char *title, const char *initial, mw_handle_t owner)
{
    (void)initial;
    kb_open(title, owner, strcmp(title, "Password") == 0);
}

/* a bevelled rectangle's edges: raised (white top and left, dark bottom and right) or sunken (the other way round) */
static void bevel(const mw_gl_draw_info_t *di, int16_t x, int16_t y, int16_t w, int16_t h, int raised)
{
    mw_gl_set_line(MW_GL_SOLID_LINE);
    mw_gl_set_fg_colour(raised ? W95_WHITE : W95_SHADOW);
    mw_gl_hline(di, x, (int16_t)(x + w - 1), y);
    mw_gl_vline(di, x, y, (int16_t)(y + h - 1));
    mw_gl_set_fg_colour(raised ? W95_DARK : W95_WHITE);
    mw_gl_hline(di, x, (int16_t)(x + w - 1), (int16_t)(y + h - 1));
    mw_gl_vline(di, (int16_t)(x + w - 1), y, (int16_t)(y + h - 1));
}

/* the window's inside, filled, for apps that draw their own text */
static void fill_client(const mw_gl_draw_info_t *di, mw_hal_lcd_colour_t c)
{
    mw_gl_set_fill(MW_GL_FILL);
    mw_gl_set_solid_fill_colour(c);
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_clear_pattern();
    mw_gl_rectangle(di, 0, 0, WIN_W, WIN_H);
}

static void put_text(const mw_gl_draw_info_t *di, mw_gl_font_t font, int16_t x, int16_t y, const char *s, mw_hal_lcd_colour_t fg)
{
    mw_gl_set_font(font);
    mw_gl_set_fg_colour(fg);
    mw_gl_set_bg_transparency(MW_GL_BG_TRANSPARENT);
    mw_gl_string(di, x, y, s);
}

/* ================================================================ the on-screen keyboard: the lower part of the screen, big keys */

#define KB_Y 100
#define KB_H 140
#define KB_FIELD_H 20
#define KB_KEY_H 24
#define KB_KEY_W 32
#define KB_MAX 100
#define KEY_BS '\b'
#define KEY_SHIFT '\x01'

static mw_handle_t s_kb_win, s_kb_owner;
static char s_kb_buf[KB_MAX + 1], s_kb_title[24];
static int s_kb_len, s_kb_shift, s_kb_sym, s_kb_secret;
static volatile int s_kb_done;                      /* 1 OK, 2 Cancel: done in the main loop (the message goes to the owner, the window goes away) */
static const char *const k_kb_lo[4] = {"1234567890", "qwertyuiop", "asdfghjkl\b", "\x01zxcvbnm,."};
static const char *const k_kb_up[4] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL\b", "\x01ZXCVBNM,."};
static const char *const k_kb_sy[4] = {"!@#$%^&*()", "-_=+[]{}\\|", ";:'\"<>/?~\b", "\x01`.,@#$-+*"};

static void kb_key(const mw_gl_draw_info_t *d, int16_t x, int16_t y, int16_t w, const char *label, int pressed_look)
{
    raised(d, x, y, w, KB_KEY_H);
    (void)pressed_look;
    put_text(d, MW_GL_FONT_12, (int16_t)(x + w / 2 - (int16_t)strlen(label) * 3), (int16_t)(y + 6), label, MW_HAL_LCD_BLACK);
}

static void kb_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *d)
{
    (void)window_handle;
    mw_gl_set_fill(MW_GL_FILL);
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_set_solid_fill_colour(W95_GREY);
    mw_gl_rectangle(d, 0, 0, 320, KB_H);
    mw_gl_set_fg_colour(W95_WHITE);
    mw_gl_hline(d, 0, 319, 0);
    mw_gl_set_solid_fill_colour(MW_HAL_LCD_WHITE);                /* the field: the title and what has been typed, the end of it */
    mw_gl_rectangle(d, 2, 2, 316, KB_FIELD_H - 4);
    sunken(d, 2, 2, 316, KB_FIELD_H - 4);
    char shown[KB_MAX + 40];
    int n = s_kb_len;
    int first = n > 36 ? n - 36 : 0;
    int k = snprintf(shown, sizeof(shown), "%s: ", s_kb_title);
    for (int i = first; i < n && k < (int)sizeof(shown) - 2; i++) {
        shown[k++] = s_kb_secret ? '*' : s_kb_buf[i];
    }
    shown[k++] = '_';
    shown[k] = '\0';
    put_text(d, MW_GL_FONT_9, 6, 7, shown, MW_HAL_LCD_BLACK);
    const char *const *rows = s_kb_sym ? k_kb_sy : (s_kb_shift ? k_kb_up : k_kb_lo);
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 10; c++) {
            char ch = rows[r][c];
            char lab[4] = {ch, 0, 0, 0};
            if (ch == KEY_BS) {
                snprintf(lab, sizeof(lab), "<-");
            } else if (ch == KEY_SHIFT) {
                snprintf(lab, sizeof(lab), s_kb_shift ? "ABC" : "abc");
            }
            kb_key(d, (int16_t)(c * KB_KEY_W), (int16_t)(KB_FIELD_H + r * KB_KEY_H), KB_KEY_W, lab, 0);
        }
    }
    int16_t y4 = (int16_t)(KB_FIELD_H + 4 * KB_KEY_H);
    kb_key(d, 0, y4, 2 * KB_KEY_W, s_kb_sym ? "abc" : "?123", 0);
    kb_key(d, 2 * KB_KEY_W, y4, 4 * KB_KEY_W, "space", 0);
    kb_key(d, 6 * KB_KEY_W, y4, 2 * KB_KEY_W, "Cancel", 0);
    kb_key(d, 8 * KB_KEY_W, y4, 2 * KB_KEY_W, "OK", 0);
}

static void kb_message(const mw_message_t *m)
{
    if (m->message_id != MW_TOUCH_DOWN_MESSAGE) {
        return;
    }
    int cx = (int)(m->message_data >> 16), cy = (int)(m->message_data & 0xFFFFu);
    if (cy < KB_FIELD_H) {
        return;
    }
    int row = (cy - KB_FIELD_H) / KB_KEY_H, col = cx / KB_KEY_W;
    if (col > 9) {
        col = 9;
    }
    if (row < 4) {
        const char *const *rows = s_kb_sym ? k_kb_sy : (s_kb_shift ? k_kb_up : k_kb_lo);
        char ch = rows[row][col];
        if (ch == KEY_BS) {
            if (s_kb_len > 0) {
                s_kb_buf[--s_kb_len] = '\0';
            }
        } else if (ch == KEY_SHIFT) {
            s_kb_shift = !s_kb_shift;
        } else if (s_kb_len < KB_MAX) {
            s_kb_buf[s_kb_len++] = ch;
            s_kb_buf[s_kb_len] = '\0';
            if (s_kb_shift && !s_kb_sym) {
                s_kb_shift = 0;                               /* one capital, then back to lower case */
            }
        }
    } else if (col < 2) {
        s_kb_sym = !s_kb_sym;
    } else if (col < 6) {
        if (s_kb_len < KB_MAX) {
            s_kb_buf[s_kb_len++] = ' ';
            s_kb_buf[s_kb_len] = '\0';
        }
    } else if (col < 8) {
        s_kb_done = 2;
        return;
    } else {
        s_kb_done = 1;
        return;
    }
    mw_paint_window_client(s_kb_win);
}

static void kb_open(const char *title, mw_handle_t owner, int secret)
{
    if (mw_is_window_handle_valid(s_kb_win)) {
        return;
    }
    memset(s_kb_buf, 0, sizeof(s_kb_buf));
    snprintf(s_kb_title, sizeof(s_kb_title), "%s", title);
    s_kb_len = 0;
    s_kb_shift = s_kb_sym = 0;
    s_kb_secret = secret;
    s_kb_owner = owner;
    s_kb_done = 0;
    mw_util_rect_t r;
    mw_util_set_rect(&r, 0, KB_Y, 320, KB_H);
    s_kb_win = mw_add_window(&r, "", kb_paint, kb_message, NULL, 0, MW_WINDOW_FLAG_IS_VISIBLE | MW_WINDOW_FLAG_TOUCH_FOCUS_AND_EVENT, NULL);
    if (s_kb_win != MW_INVALID_HANDLE) {
        mw_set_window_modal(s_kb_win, true);
    }
    mw_paint_all();
}

/* the main loop's half of it: the answer goes to the window that asked, and the keyboard goes away */
static void kb_finish(void)
{
    int d = s_kb_done;
    s_kb_done = 0;
    if (mw_is_window_handle_valid(s_kb_owner)) {
        mw_post_message(d == 1 ? MW_DIALOG_TEXT_ENTRY_OK_MESSAGE : MW_DIALOG_TEXT_ENTRY_CANCEL_MESSAGE, MW_UNUSED_MESSAGE_PARAMETER, s_kb_owner, 0,
                        d == 1 ? (void *)s_kb_buf : NULL, MW_WINDOW_MESSAGE);
    }
    if (mw_is_window_handle_valid(s_kb_win)) {
        mw_set_window_modal(s_kb_win, false);
        mw_remove_window(s_kb_win);
    }
    s_kb_win = MW_INVALID_HANDLE;
    mw_paint_all();
}

/* ================================================================ Terminal */

#define TERM_ROWS 15
#define TERM_ROW_H 10
#define TERM_TOP 2

static mw_handle_t s_win_term, s_term_type, s_term_up, s_term_down, s_term_clear;
static mw_ui_button_data_t s_term_type_d, s_term_up_d, s_term_down_d, s_term_clear_d;
static purr_rdt_screen_t s_scr;
static int s_scroll;
static char s_host[24];
static enum { DLG_NONE, DLG_CMD, DLG_USER, DLG_PASS } s_dlg;
static char s_user[PURR_RDT_MAX_NAME], s_pass[65];
static volatile int s_connect_request;
static mini_shell_io_t *s_io;
static char s_pending[101];
static volatile int s_have_pending;
static int s_inited;

static int term_info(void *ctx, const char *key, char *out, size_t cap)
{
    (void)ctx;
    if (strcmp(key, "version") == 0) {
        snprintf(out, cap, "PURR OS Mini 1.2.0");
    } else if (strcmp(key, "uptime") == 0) {
        long s = (long)(esp_timer_get_time() / 1000000);
        snprintf(out, cap, "up %ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
    } else if (strcmp(key, "mem") == 0) {
        snprintf(out, cap, "%u KB internal RAM free", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    } else if (strcmp(key, "wifi") == 0) {
        char ssid[33], pw[4];
        if (mini_wifi_up() && mini_wifi_saved(ssid, sizeof(ssid), pw, sizeof(pw))) {
            snprintf(out, cap, "connected to %.30s", ssid);
        } else {
            snprintf(out, cap, mini_wifi_up() ? "connected" : "not connected");
        }
    } else if (strcmp(key, "ip") == 0) {
        esp_netif_t *n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        esp_netif_ip_info_t ip;
        if (n == NULL || esp_netif_get_ip_info(n, &ip) != ESP_OK || ip.ip.addr == 0) {
            return -1;
        }
        snprintf(out, cap, "%u.%u.%u.%u", (unsigned)(ip.ip.addr & 255), (unsigned)((ip.ip.addr >> 8) & 255), (unsigned)((ip.ip.addr >> 16) & 255), (unsigned)(ip.ip.addr >> 24));
    } else if (strcmp(key, "host") == 0) {
        purr_link_peer_t p;
        if (!mini_px_paired_host(&p)) {
            snprintf(out, cap, "no host paired");
        } else {
            snprintf(out, cap, "%.20s%s", p.name, p.ip != 0 ? " (in range)" : " (not in range)");
        }
    } else {
        return -1;
    }
    return 0;
}

static void term_say(const char *text)
{
    purr_rdt_screen_write(&s_scr, text);
    s_scroll = 0;
    if (mw_is_window_handle_valid(s_win_term)) {
        mw_paint_window_client(s_win_term);
    }
}

static void term_out(void *ctx, const char *text)
{
    (void)ctx;
    term_say(text);
}

static void term_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *di)
{
    (void)window_handle;
    fill_client(di, W95_GREY);
    mw_gl_set_solid_fill_colour(MW_HAL_LCD_BLACK);                 /* the text area is a sunken black box */
    mw_gl_rectangle(di, 2, 0, WIN_W - 12, TERM_ROWS * TERM_ROW_H + 4);
    bevel(di, 2, 0, WIN_W - 12, TERM_ROWS * TERM_ROW_H + 4, 0);
    for (int r = 0; r < TERM_ROWS; r++) {
        int back = s_scroll + TERM_ROWS - 1 - r;
        const char *row = purr_rdt_screen_row(&s_scr, back);
        if (row[0] != '\0') {
            put_text(di, MW_GL_FONT_9, 3, (int16_t)(TERM_TOP + r * TERM_ROW_H), row, MW_HAL_LCD_WHITE);
        }
    }
}

/* One line typed: local command, or (with a shell open) a line for the host. */
static void term_line(const char *line)
{
    char echo[110];
    snprintf(echo, sizeof(echo), "%s%s\n", s_io != NULL ? "$ " : "> ", line);
    term_say(echo);
    char out[200];
    int k = purr_rdt_local(line, s_io != NULL, term_info, NULL, out, sizeof(out));
    switch (k) {
    case PURR_RDT_L_DONE:
        term_say(out);
        break;
    case PURR_RDT_L_CLEAR:
        purr_rdt_screen_init(&s_scr);
        term_say("");
        break;
    case PURR_RDT_L_CONNECT:
        if (s_io != NULL) {
            term_say("already connected\n");
        } else if (!mini_px_have_paired()) {
            term_say("no host is paired: pair one first\n");
        } else {
            s_dlg = DLG_USER;
            text_dialog("Account", "", s_win_term);
        }
        break;
    case PURR_RDT_L_DISCONNECT:
        if (s_io == NULL) {
            term_say("no shell is open\n");
        } else {
            s_io = NULL;                                           /* the session loop sees it and closes */
        }
        break;
    case PURR_RDT_L_EXIT:
        s_leave = 1;
        break;
    default:                                                       /* not local, and a shell is open: the host runs it */
        snprintf(s_pending, sizeof(s_pending), "%s", line);
        s_have_pending = 1;
        break;
    }
}

static void term_message(const mw_message_t *m)
{
    if (m->message_id == MW_BUTTON_PRESSED_MESSAGE) {
        if (m->sender_handle == s_term_type) {
            s_dlg = DLG_CMD;
            text_dialog(s_io != NULL ? "Host command" : "Command", "", s_win_term);
        } else if (m->sender_handle == s_term_up) {
            if (s_scroll + TERM_ROWS / 2 < s_scr.count) {
                s_scroll += TERM_ROWS / 2;
            }
            mw_paint_window_client(s_win_term);
        } else if (m->sender_handle == s_term_down) {
            s_scroll = s_scroll > TERM_ROWS / 2 ? s_scroll - TERM_ROWS / 2 : 0;
            mw_paint_window_client(s_win_term);
        } else if (m->sender_handle == s_term_clear) {
            purr_rdt_screen_init(&s_scr);
            s_scroll = 0;
            mw_paint_window_client(s_win_term);
        }
    } else if (m->message_id == MW_DIALOG_TEXT_ENTRY_OK_MESSAGE) {
        const char *text = (const char *)m->message_pointer;
        if (s_dlg == DLG_CMD && text != NULL) {
            s_dlg = DLG_NONE;
            term_line(text);
        } else if (s_dlg == DLG_USER && text != NULL && text[0] != '\0') {
            snprintf(s_user, sizeof(s_user), "%s", text);
            s_dlg = DLG_PASS;
            text_dialog("Password", "", s_win_term);
        } else if (s_dlg == DLG_PASS && text != NULL && text[0] != '\0') {
            snprintf(s_pass, sizeof(s_pass), "%s", text);
            s_dlg = DLG_NONE;
            s_connect_request = 1;
        } else {
            s_dlg = DLG_NONE;
        }
    } else if (m->message_id == MW_DIALOG_TEXT_ENTRY_CANCEL_MESSAGE) {
        s_dlg = DLG_NONE;
    } else if (m->message_id == MW_WINDOW_REMOVED_MESSAGE) {
        s_win_term = MW_INVALID_HANDLE;
    }
}

static void open_terminal(void)
{
    if (mw_is_window_handle_valid(s_win_term)) {
        mw_set_window_minimised(s_win_term, false);
        mw_paint_all();
        return;
    }
    if (!s_inited) {
        purr_rdt_screen_init(&s_scr);
        purr_rdt_screen_write(&s_scr, "PURR OS Mini terminal. Type help.\n");
        s_inited = 1;
    }
    purr_link_peer_t p;
    snprintf(s_host, sizeof(s_host), "%s", mini_px_paired_host(&p) ? p.name : "host");
    mw_util_rect_t r;
    mw_util_set_rect(&r, WIN_X, WIN_Y, WIN_W, WIN_H);
    s_win_term = mw_add_window(&r, "Terminal", term_paint, term_message, NULL, 0, WIN_FLAGS, NULL);
    int16_t by = WIN_H - 40;
    new_button(&s_term_type, &s_term_type_d, 4, by, s_win_term, "Type");
    new_button(&s_term_up, &s_term_up_d, 60, by, s_win_term, "Up");
    new_button(&s_term_down, &s_term_down_d, 116, by, s_win_term, "Down");
    new_button(&s_term_clear, &s_term_clear_d, 172, by, s_win_term, "Clear");
    mw_paint_all();
}

/* The shell session on the paired host (mini_link.c calls this once it is up): sign in with what was typed, then keep MiniWin running until the person disconnects. */
static void remote_run(mini_shell_io_t *io, void *ctx)
{
    (void)ctx;
    char msg[PURR_RDT_MAX_TEXT + 1];
    if (io->login(io, s_user, s_pass, msg, sizeof(msg)) != 0) {
        term_say("the host said: ");
        term_say(msg);
        term_say("\n");
        memset(s_pass, 0, sizeof(s_pass));
        return;
    }
    memset(s_pass, 0, sizeof(s_pass));
    term_say("connected: commands now run on the host.\n!help lists the local ones, !disconnect closes.\n");
    s_io = io;
    while (s_io != NULL && !s_leave) {
        mw_process_message();
        if (s_have_pending) {
            s_have_pending = 0;
            int rc = io->line(io, s_pending, term_out, NULL);
            if (rc < 0) {
                term_say("the link to the host was lost\n");
                break;
            }
            if (rc != 0) {
                char m[24];
                snprintf(m, sizeof(m), "[%d]\n", rc);
                term_say(m);
            }
        }
        vTaskDelay(1);
    }
    s_io = NULL;
    term_say("disconnected\n");
}

/* ================================================================ Wi-Fi */

#define WIFI_MAX 8
static mw_handle_t s_win_wifi, s_wifi_scan_b, s_wifi_list;
static mw_ui_button_data_t s_wifi_scan_d;
static mw_ui_list_box_data_t s_wifi_list_d;
static mw_ui_list_box_entry s_wifi_entries[WIFI_MAX];
static mini_ap_t s_aps[WIFI_MAX];
static char s_wifi_labels[WIFI_MAX][40];
static int s_wifi_n, s_wifi_sel = -1;
static char s_wifi_status[64] = "Tap Scan.";

static void wifi_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *di)
{
    (void)window_handle;
    fill_client(di, W95_GREY);
    put_text(di, MW_GL_FONT_9, 4, WIN_H - 62, s_wifi_status, MW_HAL_LCD_BLACK);
}

static void wifi_status(const char *a, const char *b)
{
    snprintf(s_wifi_status, sizeof(s_wifi_status), "%s %s", a, b != NULL ? b : "");
    if (mw_is_window_handle_valid(s_win_wifi)) {
        mw_paint_window_client(s_win_wifi);
    }
}

static void wifi_scan(void)
{
    wifi_status("Scanning...", NULL);
    s_wifi_n = mini_wifi_scan(s_aps, WIFI_MAX);
    for (int i = 0; i < s_wifi_n; i++) {
        snprintf(s_wifi_labels[i], sizeof(s_wifi_labels[i]), "%.30s %s", s_aps[i].ssid, s_aps[i].secure ? "*" : "");
        s_wifi_entries[i].label = s_wifi_labels[i];
        s_wifi_entries[i].icon = NULL;
    }
    s_wifi_list_d.number_of_items = (uint8_t)s_wifi_n;
    s_wifi_list_d.line_enables = 0xFFFFu;
    s_wifi_sel = -1;
    wifi_status(s_wifi_n > 0 ? "Tap a network." : "No network found.", NULL);
    mw_paint_all();
}

static void wifi_join(const char *pass)
{
    if (s_wifi_sel < 0 || s_wifi_sel >= s_wifi_n) {
        return;
    }
    wifi_status("Joining", s_aps[s_wifi_sel].ssid);
    if (mini_wifi_connect(s_aps[s_wifi_sel].ssid, pass, 20000)) {
        mini_wifi_save(s_aps[s_wifi_sel].ssid, pass);
        wifi_status("Connected to", s_aps[s_wifi_sel].ssid);
    } else {
        wifi_status("Could not join", s_aps[s_wifi_sel].ssid);
    }
}

static void wifi_message(const mw_message_t *m)
{
    if (m->message_id == MW_BUTTON_PRESSED_MESSAGE && m->sender_handle == s_wifi_scan_b) {
        wifi_scan();
    } else if (m->message_id == MW_LIST_BOX_ITEM_PRESSED_MESSAGE) {
        s_wifi_sel = (int)m->message_data;
        if (s_wifi_sel >= 0 && s_wifi_sel < s_wifi_n) {
            if (s_aps[s_wifi_sel].secure) {
                text_dialog("Password", "", s_win_wifi);
            } else {
                wifi_join("");
            }
        }
    } else if (m->message_id == MW_DIALOG_TEXT_ENTRY_OK_MESSAGE && m->message_pointer != NULL) {
        wifi_join((const char *)m->message_pointer);
    } else if (m->message_id == MW_WINDOW_REMOVED_MESSAGE) {
        s_win_wifi = MW_INVALID_HANDLE;
    }
}

static void open_wifi(void)
{
    if (mw_is_window_handle_valid(s_win_wifi)) {
        mw_set_window_minimised(s_win_wifi, false);
        mw_paint_all();
        return;
    }
    mw_util_rect_t r;
    mw_util_set_rect(&r, WIN_X, WIN_Y, WIN_W, WIN_H);
    s_win_wifi = mw_add_window(&r, "Wi-Fi", wifi_paint, wifi_message, NULL, 0, WIN_FLAGS, NULL);
    s_wifi_list_d.number_of_lines = 6;
    s_wifi_list_d.number_of_items = (uint8_t)s_wifi_n;
    s_wifi_list_d.list_box_entries = s_wifi_entries;
    s_wifi_list_d.line_enables = 0xFFFFu;
    s_wifi_list = mw_ui_list_box_add_new(4, 4, 290, s_win_wifi, CTRL_FLAGS, &s_wifi_list_d);
    new_button(&s_wifi_scan_b, &s_wifi_scan_d, 4, WIN_H - 40, s_win_wifi, "Scan");
    mw_paint_all();
}

/* ================================================================ Remote setup */

static mw_handle_t s_win_setup, s_setup_find;
static mw_ui_button_data_t s_setup_find_d;

static void setup_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *di)
{
    (void)window_handle;
    fill_client(di, W95_GREY);
    put_text(di, MW_GL_FONT_12, 6, 6, "Set up another device", MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 28, "A device that has no account yet asks to be set up:", MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 40, "find it, pair with it (six digits on both screens),", MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 52, "then send it a name, an account, a Wi-Fi network", MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 64, "and apps. The steps use the full screen.", MW_HAL_LCD_BLACK);
}

static void setup_message(const mw_message_t *m)
{
    if (m->message_id == MW_BUTTON_PRESSED_MESSAGE && m->sender_handle == s_setup_find) {
        mini_setup_run();                    /* the whole flow, on the full screen, then back here */
        mw_paint_all();
    } else if (m->message_id == MW_WINDOW_REMOVED_MESSAGE) {
        s_win_setup = MW_INVALID_HANDLE;
    }
}

static void open_setup(void)
{
    if (mw_is_window_handle_valid(s_win_setup)) {
        mw_set_window_minimised(s_win_setup, false);
        mw_paint_all();
        return;
    }
    mw_util_rect_t r;
    mw_util_set_rect(&r, WIN_X, WIN_Y, WIN_W, WIN_H);
    s_win_setup = mw_add_window(&r, "Remote setup", setup_paint, setup_message, NULL, 0, WIN_FLAGS, NULL);
    new_button(&s_setup_find, &s_setup_find_d, 4, WIN_H - 40, s_win_setup, "Find");
    mw_paint_all();
}

/* ================================================================ Preferences */

static mw_handle_t s_win_pref, s_pref_forget, s_pref_cal;
static mw_ui_button_data_t s_pref_forget_d, s_pref_cal_d;
static char s_pref_line[2][48];

static void pref_text(void)
{
    snprintf(s_pref_line[0], sizeof(s_pref_line[0]), "PURR OS Mini 1.2.0");
    snprintf(s_pref_line[1], sizeof(s_pref_line[1]), "%u KB of internal memory free", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
}

static void pref_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *di)
{
    (void)window_handle;
    fill_client(di, W95_GREY);
    put_text(di, MW_GL_FONT_12, 6, 6, s_pref_line[0], MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 24, s_pref_line[1], MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 44, mini_px_have_paired() ? "A host is paired." : "No host is paired.", MW_HAL_LCD_BLACK);
}

static void pref_message(const mw_message_t *m)
{
    if (m->message_id == MW_BUTTON_PRESSED_MESSAGE) {
        if (m->sender_handle == s_pref_forget) {
            mini_px_forget_all();
            pref_text();
            mw_paint_window_client(s_win_pref);
        } else if (m->sender_handle == s_pref_cal) {
            mini_ui_calibrate();             /* four crosses, on the full screen */
            mw_paint_all();
        }
    } else if (m->message_id == MW_WINDOW_REMOVED_MESSAGE) {
        s_win_pref = MW_INVALID_HANDLE;
    }
}

static void open_pref(void)
{
    if (mw_is_window_handle_valid(s_win_pref)) {
        mw_set_window_minimised(s_win_pref, false);
        mw_paint_all();
        return;
    }
    pref_text();
    mw_util_rect_t r;
    mw_util_set_rect(&r, WIN_X, WIN_Y, WIN_W, WIN_H);
    s_win_pref = mw_add_window(&r, "Preferences", pref_paint, pref_message, NULL, 0, WIN_FLAGS, NULL);
    new_button(&s_pref_forget, &s_pref_forget_d, 4, WIN_H - 40, s_win_pref, "Forget");
    new_button(&s_pref_cal, &s_pref_cal_d, 60, WIN_H - 40, s_win_pref, "Touch");
    mw_paint_all();
}

/* ================================================================ Control Panel and Remote login */

static mw_handle_t s_win_panel, s_win_login, s_login_in, s_login_out, s_win_info, s_login_info, s_login_apps, s_login_net;
static mw_ui_button_data_t s_login_in_d, s_login_out_d, s_login_info_d, s_login_apps_d, s_login_net_d;
static const char *s_info_title = "";
static const char *s_info_lines[6];

/* The Control Panel's items: big icons in a grid (four across, three down), a label under each, a touch opens it. Actions are the numbers the main loop knows (10 and up). */
#define PANEL_COLS 4
#define PANEL_CELL_W 74
#define PANEL_CELL_H 56
#define PANEL_COUNT 9
static const char *const k_panel_label[PANEL_COUNT] = {"Login", "Setup", "Wi-Fi", "Touch", "System", "Updates", "Drivers", "Packages", "About"};
static const int k_panel_action[PANEL_COUNT] = {10, 15, 11, 12, 13, 16, 17, 18, 19};

static void icon_art(const mw_gl_draw_info_t *di, int i, int16_t x, int16_t y);

static void panel_art(const mw_gl_draw_info_t *di, int i, int16_t x, int16_t y)
{
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_set_fill(MW_GL_FILL);
    switch (i) {
    case 0:                                                        /* Login: a terminal with a key */
        icon_art(di, 0, x, y);
        mw_gl_set_solid_fill_colour(MW_HAL_LCD_YELLOW);
        mw_gl_rectangle(di, (int16_t)(x + 20), (int16_t)(y + 20), 12, 6);
        mw_gl_rectangle(di, (int16_t)(x + 14), (int16_t)(y + 22), 7, 2);
        break;
    case 1:                                                        /* Setup: two devices and a link */
        icon_art(di, 2, x, y);
        break;
    case 2:                                                        /* Wi-Fi */
        icon_art(di, 1, x, y);
        break;
    case 3:                                                        /* Touch: a card with a crosshair */
        mw_gl_set_solid_fill_colour(W95_GREY);
        mw_gl_rectangle(di, x, y, 32, 30);
        bevel(di, x, y, 32, 30, 1);
        mw_gl_set_fg_colour(W95_NAVY);
        mw_gl_hline(di, (int16_t)(x + 6), (int16_t)(x + 25), (int16_t)(y + 15));
        mw_gl_vline(di, (int16_t)(x + 16), (int16_t)(y + 5), (int16_t)(y + 24));
        mw_gl_set_solid_fill_colour(MW_HAL_LCD_RED);
        mw_gl_rectangle(di, (int16_t)(x + 14), (int16_t)(y + 13), 5, 5);
        break;
    case 4:                                                        /* System: three sliders */
        icon_art(di, 3, x, y);
        break;
    case 5:                                                        /* Updates: a green arrow down onto a tray */
        mw_gl_set_solid_fill_colour(W95_GREY);
        mw_gl_rectangle(di, x, y, 32, 30);
        bevel(di, x, y, 32, 30, 1);
        mw_gl_set_solid_fill_colour(MW_HAL_LCD_GREEN);
        mw_gl_rectangle(di, (int16_t)(x + 13), (int16_t)(y + 4), 6, 12);
        mw_gl_rectangle(di, (int16_t)(x + 9), (int16_t)(y + 14), 14, 3);
        mw_gl_rectangle(di, (int16_t)(x + 11), (int16_t)(y + 17), 10, 3);
        mw_gl_rectangle(di, (int16_t)(x + 13), (int16_t)(y + 20), 6, 2);
        mw_gl_set_solid_fill_colour(W95_DARK);
        mw_gl_rectangle(di, (int16_t)(x + 5), (int16_t)(y + 25), 22, 3);
        break;
    case 6:                                                        /* Drivers: a chip with pins */
        mw_gl_set_solid_fill_colour(W95_DARK);
        mw_gl_rectangle(di, (int16_t)(x + 7), (int16_t)(y + 5), 18, 20);
        mw_gl_set_solid_fill_colour(W95_SHADOW);
        for (int p = 0; p < 4; p++) {
            mw_gl_rectangle(di, (int16_t)(x + 3), (int16_t)(y + 7 + p * 5), 4, 2);
            mw_gl_rectangle(di, (int16_t)(x + 25), (int16_t)(y + 7 + p * 5), 4, 2);
        }
        mw_gl_set_solid_fill_colour(W95_WHITE);
        mw_gl_rectangle(di, (int16_t)(x + 10), (int16_t)(y + 8), 3, 3);
        break;
    case 7:                                                        /* Packages: a box with a tape stripe */
        mw_gl_set_solid_fill_colour(0xA06020);
        mw_gl_rectangle(di, (int16_t)(x + 3), (int16_t)(y + 8), 26, 20);
        mw_gl_set_solid_fill_colour(0xD0A060);
        mw_gl_rectangle(di, (int16_t)(x + 13), (int16_t)(y + 8), 6, 20);
        mw_gl_rectangle(di, (int16_t)(x + 3), (int16_t)(y + 8), 26, 4);
        break;
    default:                                                       /* About: a card with an i */
        mw_gl_set_solid_fill_colour(W95_NAVY);
        mw_gl_rectangle(di, x, y, 32, 30);
        mw_gl_set_solid_fill_colour(W95_WHITE);
        mw_gl_rectangle(di, (int16_t)(x + 14), (int16_t)(y + 12), 4, 12);
        mw_gl_rectangle(di, (int16_t)(x + 14), (int16_t)(y + 6), 4, 4);
        break;
    }
}

static void panel_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *di)
{
    (void)window_handle;
    fill_client(di, W95_GREY);
    for (int i = 0; i < PANEL_COUNT; i++) {
        int16_t cx = (int16_t)((i % PANEL_COLS) * PANEL_CELL_W + 8), cy = (int16_t)((i / PANEL_COLS) * PANEL_CELL_H + 4);
        panel_art(di, i, (int16_t)(cx + 10), cy);
        int16_t tw = (int16_t)(strlen(k_panel_label[i]) * 6);
        put_text(di, MW_GL_FONT_9, (int16_t)(cx + 26 - tw / 2), (int16_t)(cy + 36), k_panel_label[i], MW_HAL_LCD_BLACK);
    }
}

static void panel_message(const mw_message_t *m)
{
    if (m->message_id == MW_TOUCH_DOWN_MESSAGE) {
        int tx = (int)(m->message_data >> 16), ty = (int)(m->message_data & 0xFFFFu);
        int col = tx / PANEL_CELL_W, row = ty / PANEL_CELL_H;
        int i = row * PANEL_COLS + col;
        if (col < PANEL_COLS && row >= 0 && i >= 0 && i < PANEL_COUNT) {
            s_action = k_panel_action[i];
        }
    } else if (m->message_id == MW_WINDOW_REMOVED_MESSAGE) {
        s_win_panel = MW_INVALID_HANDLE;
    }
}

static void open_panel(void)
{
    if (mw_is_window_handle_valid(s_win_panel)) {
        mw_set_window_minimised(s_win_panel, false);
        mw_bring_window_to_front(s_win_panel);
        mw_paint_all();
        return;
    }
    mw_util_rect_t r;
    mw_util_set_rect(&r, WIN_X, WIN_Y, WIN_W, WIN_H);
    s_win_panel = mw_add_window(&r, "Control Panel", panel_paint, panel_message, NULL, 0, WIN_FLAGS | MW_WINDOW_FLAG_TOUCH_FOCUS_AND_EVENT, NULL);
    mw_paint_all();
}

/* a window with a few lines of text: for the items that are not built yet (they say so) and for About */
static void info_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *di)
{
    (void)window_handle;
    fill_client(di, W95_GREY);
    put_text(di, MW_GL_FONT_12, 6, 6, s_info_title, MW_HAL_LCD_BLACK);
    for (int i = 0; i < 6 && s_info_lines[i] != NULL; i++) {
        put_text(di, MW_GL_FONT_9, 6, (int16_t)(26 + i * 12), s_info_lines[i], MW_HAL_LCD_BLACK);
    }
}

static void info_message(const mw_message_t *m)
{
    if (m->message_id == MW_WINDOW_REMOVED_MESSAGE) {
        s_win_info = MW_INVALID_HANDLE;
    }
}

static void open_info(const char *title, const char *l0, const char *l1, const char *l2, const char *l3, const char *l4)
{
    if (mw_is_window_handle_valid(s_win_info)) {
        mw_remove_window(s_win_info);
    }
    s_info_title = title;
    s_info_lines[0] = l0;
    s_info_lines[1] = l1;
    s_info_lines[2] = l2;
    s_info_lines[3] = l3;
    s_info_lines[4] = l4;
    s_info_lines[5] = NULL;
    mw_util_rect_t r;
    mw_util_set_rect(&r, WIN_X + 6, WIN_Y + 6, WIN_W - 12, WIN_H - 12);
    s_win_info = mw_add_window(&r, title, info_paint, info_message, NULL, 0, WIN_FLAGS, NULL);
    mw_paint_all();
}

static void login_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *di)
{
    (void)window_handle;
    fill_client(di, W95_GREY);
    purr_link_peer_t p;
    char line[64];
    put_text(di, MW_GL_FONT_12, 6, 6, "Remote login to a server", MW_HAL_LCD_BLACK);
    if (mini_px_paired_host(&p)) {
        snprintf(line, sizeof(line), "Server: %.20s (%s)", p.name, p.ip != 0 ? "in range" : "not in range");
    } else {
        snprintf(line, sizeof(line), "No server is paired. Pair one first.");
    }
    put_text(di, MW_GL_FONT_9, 6, 26, line, MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 40, s_io != NULL ? "Status: logged in. Commands run in the Terminal." : "Status: not logged in.", MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 58, "Log in asks for the account and password of the user", MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 70, "signed in on the server. The server must have", MW_HAL_LCD_BLACK);
    put_text(di, MW_GL_FONT_9, 6, 82, "remote.shell turned on, and its screen unlocked.", MW_HAL_LCD_BLACK);
}

static void login_message(const mw_message_t *m)
{
    if (m->message_id == MW_BUTTON_PRESSED_MESSAGE) {
        if (m->sender_handle == s_login_in) {
            if (s_io != NULL) {
                term_say("already connected\n");
            } else if (!mini_px_have_paired()) {
                term_say("no server is paired: pair one first\n");
            } else {
                s_action = 20;                                       /* the main loop opens the Terminal and asks for the account */
            }
        } else if (m->sender_handle == s_login_out) {
            s_io = NULL;                                             /* the session loop sees it and closes */
            mw_paint_window_client(s_win_login);
        } else if (m->sender_handle == s_login_info || m->sender_handle == s_login_apps || m->sender_handle == s_login_net) {
            if (s_io == NULL) {
                term_say("log in to the server first\n");
            } else {                                                 /* a server tool: one command on the host, the answer in the Terminal */
                snprintf(s_pending, sizeof(s_pending), "%s", m->sender_handle == s_login_info ? "info" : (m->sender_handle == s_login_apps ? "apps" : "net"));
                s_have_pending = 1;
            }
            s_action = 0;                                            /* show the Terminal */
        }
    } else if (m->message_id == MW_WINDOW_REMOVED_MESSAGE) {
        s_win_login = MW_INVALID_HANDLE;
    }
}

static void open_login(void)
{
    if (mw_is_window_handle_valid(s_win_login)) {
        mw_set_window_minimised(s_win_login, false);
        mw_bring_window_to_front(s_win_login);
        mw_paint_all();
        return;
    }
    mw_util_rect_t r;
    mw_util_set_rect(&r, WIN_X, WIN_Y, WIN_W, WIN_H);
    s_win_login = mw_add_window(&r, "Remote login", login_paint, login_message, NULL, 0, WIN_FLAGS, NULL);
    new_button(&s_login_in, &s_login_in_d, 4, WIN_H - 40, s_win_login, "Log in");
    new_button(&s_login_out, &s_login_out_d, 60, WIN_H - 40, s_win_login, "Log out");
    new_button(&s_login_info, &s_login_info_d, 116, WIN_H - 40, s_win_login, "Info");
    new_button(&s_login_apps, &s_login_apps_d, 172, WIN_H - 40, s_win_login, "Apps");
    new_button(&s_login_net, &s_login_net_d, 228, WIN_H - 40, s_win_login, "Net");
    mw_paint_all();
}

/* ================================================================ the desktop: icons on the desktop, the "Meow!" taskbar of the old WCE Classic shell */

#define ICON_COUNT 4
#define ICON_X 14
#define ICON_Y0 6
#define ICON_PITCH 51
static const char *const k_icon_label[ICON_COUNT] = {"Terminal", "Wi-Fi", "Setup", "Panel"};
static int s_icon_sel = -1;

static void icon_art(const mw_gl_draw_info_t *di, int i, int16_t x, int16_t y)
{
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_set_fill(MW_GL_FILL);
    if (i == 0) {                                                  /* Terminal: a screen on a stand, a green prompt */
        mw_gl_set_solid_fill_colour(W95_GREY);
        mw_gl_rectangle(di, x, y, 32, 24);
        bevel(di, x, y, 32, 24, 1);
        mw_gl_set_solid_fill_colour(MW_HAL_LCD_BLACK);
        mw_gl_rectangle(di, (int16_t)(x + 4), (int16_t)(y + 4), 24, 14);
        mw_gl_set_fg_colour(MW_HAL_LCD_GREEN);
        mw_gl_line(di, (int16_t)(x + 7), (int16_t)(y + 7), (int16_t)(x + 11), (int16_t)(y + 10));
        mw_gl_line(di, (int16_t)(x + 11), (int16_t)(y + 10), (int16_t)(x + 7), (int16_t)(y + 13));
        mw_gl_hline(di, (int16_t)(x + 13), (int16_t)(x + 18), (int16_t)(y + 13));
        mw_gl_set_solid_fill_colour(W95_GREY);
        mw_gl_rectangle(di, (int16_t)(x + 10), (int16_t)(y + 25), 12, 4);
        bevel(di, (int16_t)(x + 10), (int16_t)(y + 25), 12, 4, 1);
    } else if (i == 1) {                                           /* Wi-Fi: four bars rising on a card */
        mw_gl_set_solid_fill_colour(W95_GREY);
        mw_gl_rectangle(di, x, y, 32, 30);
        bevel(di, x, y, 32, 30, 1);
        mw_gl_set_solid_fill_colour(W95_NAVY);
        for (int b = 0; b < 4; b++) {
            mw_gl_rectangle(di, (int16_t)(x + 5 + b * 6), (int16_t)(y + 24 - (4 + b * 5)), 4, (int16_t)(4 + b * 5));
        }
    } else if (i == 2) {                                           /* Setup: a small device and a bigger one, with a link between them */
        mw_gl_set_solid_fill_colour(W95_NAVY);
        mw_gl_rectangle(di, (int16_t)(x + 1), (int16_t)(y + 12), 9, 15);
        mw_gl_set_solid_fill_colour(W95_TEAL);
        mw_gl_rectangle(di, (int16_t)(x + 20), (int16_t)(y + 4), 11, 23);
        mw_gl_set_solid_fill_colour(MW_HAL_LCD_YELLOW);
        for (int d = 0; d < 3; d++) {
            mw_gl_rectangle(di, (int16_t)(x + 12 + d * 3), (int16_t)(y + 18), 2, 2);
        }
        mw_gl_set_solid_fill_colour(W95_WHITE);
        mw_gl_rectangle(di, (int16_t)(x + 23), (int16_t)(y + 8), 5, 3);
    } else {                                                       /* Prefs: three sliders */
        mw_gl_set_solid_fill_colour(W95_GREY);
        mw_gl_rectangle(di, x, y, 32, 30);
        bevel(di, x, y, 32, 30, 1);
        for (int b = 0; b < 3; b++) {
            mw_gl_set_solid_fill_colour(W95_DARK);
            mw_gl_rectangle(di, (int16_t)(x + 5), (int16_t)(y + 7 + b * 8), 22, 2);
            mw_gl_set_solid_fill_colour(MW_HAL_LCD_RED);
            mw_gl_rectangle(di, (int16_t)(x + 7 + ((b * 7) % 15)), (int16_t)(y + 4 + b * 8), 4, 8);
        }
    }
}

void mw_user_root_paint_function(const mw_gl_draw_info_t *draw_info)
{
    mw_gl_set_solid_fill_colour(W95_TEAL);
    mw_gl_clear_pattern();
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_set_fill(MW_GL_FILL);
    mw_gl_rectangle(draw_info, 0, 0, MW_ROOT_WIDTH, MW_ROOT_HEIGHT);
    for (int i = 0; i < ICON_COUNT; i++) {                         /* the desktop icons */
        int16_t x = ICON_X, y = (int16_t)(ICON_Y0 + i * ICON_PITCH);
        icon_art(draw_info, i, x, y);
        int16_t tw = (int16_t)(strlen(k_icon_label[i]) * 6), tx = (int16_t)(x + 16 - tw / 2), ty = (int16_t)(y + 34);
        if (i == s_icon_sel) {
            mw_gl_set_solid_fill_colour(W95_NAVY);
            mw_gl_rectangle(draw_info, (int16_t)(tx - 2), (int16_t)(ty - 1), (int16_t)(tw + 4), 11);
        }
        put_text(draw_info, MW_GL_FONT_9, tx, ty, k_icon_label[i], W95_WHITE);
    }
}

/* ---------------------------------------------------------------- the taskbar and its menu (the layout of the old WCE Classic shell, archive/ui_backends_v1/modules/miniwin)
 *
 * A strip of TASKBAR_H along the bottom: the raised "Meow!" button (52 x 18) at the left, a groove, one raised button per open app window (the front one sunken; a touch brings a
 * window forward, restores a minimised one, or minimises the front one), and at the right a sunken 48 x 18 box with the free memory in kB. The menu opens upward from the Meow! button:
 * "Programs >" (a second box with the four apps), a separator and "Back to home screen". It is a window of its own that grows upward when the menu opens, so it draws over the apps. */

#define SCR_W MW_ROOT_WIDTH
#define TASKBAR_Y (MINI_H - TASKBAR_H)
#define START_X 2
#define START_W 52
#define START_H (TASKBAR_H - 4)
#define SMENU_W 130
#define SUB_W 96
#define SMENU_IH 18
#define SMENU_SEP_H 8
#define TOP_H (3 * SMENU_IH + SMENU_SEP_H + 4)
#define SUB_H (3 * SMENU_IH + 4)
#define MENU_MBKG 0xD4D0C8

static mw_handle_t s_tb;
static int s_menu_open, s_sub_open;

static void raised(const mw_gl_draw_info_t *d, int16_t x, int16_t y, int16_t w, int16_t h)
{
    mw_gl_set_fill(MW_GL_FILL);
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_set_solid_fill_colour(W95_GREY);
    mw_gl_rectangle(d, x, y, w, h);
    mw_gl_set_line(MW_GL_SOLID_LINE);
    mw_gl_set_fg_colour(W95_WHITE);
    mw_gl_hline(d, x, (int16_t)(x + w - 1), y);
    mw_gl_vline(d, x, y, (int16_t)(y + h - 1));
    mw_gl_set_fg_colour(W95_SHADOW);
    mw_gl_hline(d, (int16_t)(x + 1), (int16_t)(x + w - 2), (int16_t)(y + h - 2));
    mw_gl_vline(d, (int16_t)(x + w - 2), (int16_t)(y + 1), (int16_t)(y + h - 2));
    mw_gl_set_fg_colour(W95_DARK);
    mw_gl_hline(d, x, (int16_t)(x + w - 1), (int16_t)(y + h - 1));
    mw_gl_vline(d, (int16_t)(x + w - 1), y, (int16_t)(y + h - 1));
}

static void sunken(const mw_gl_draw_info_t *d, int16_t x, int16_t y, int16_t w, int16_t h)
{
    mw_gl_set_fill(MW_GL_FILL);
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_set_solid_fill_colour(W95_GREY);
    mw_gl_rectangle(d, x, y, w, h);
    mw_gl_set_line(MW_GL_SOLID_LINE);
    mw_gl_set_fg_colour(W95_DARK);
    mw_gl_hline(d, x, (int16_t)(x + w - 1), y);
    mw_gl_vline(d, x, y, (int16_t)(y + h - 1));
    mw_gl_set_fg_colour(W95_SHADOW);
    mw_gl_hline(d, (int16_t)(x + 1), (int16_t)(x + w - 2), (int16_t)(y + 1));
    mw_gl_vline(d, (int16_t)(x + 1), (int16_t)(y + 1), (int16_t)(y + h - 2));
    mw_gl_set_fg_colour(W95_WHITE);
    mw_gl_hline(d, x, (int16_t)(x + w - 1), (int16_t)(y + h - 1));
    mw_gl_vline(d, (int16_t)(x + w - 1), y, (int16_t)(y + h - 1));
}

static int menu_height(void)
{
    if (!s_menu_open) {
        return 0;
    }
    return s_sub_open ? SUB_H : TOP_H;
}

static void tb_layout(void)
{
    int h = menu_height();
    mw_reposition_window(s_tb, 0, (int16_t)(TASKBAR_Y - h));
    mw_resize_window(s_tb, SCR_W, (int16_t)(TASKBAR_H + h));
    mw_paint_all();
}

static const struct { const char *name; mw_handle_t *win; } k_apps[6] = {{"Term", &s_win_term}, {"Wi-Fi", &s_win_wifi}, {"Setup", &s_win_setup}, {"Panel", &s_win_panel}, {"Login", &s_win_login}, {"Prefs", &s_win_pref}};
#define TB_MAX_BUTTONS 6

static void tb_buttons_geometry(int *n, int idx[TB_MAX_BUTTONS], int16_t *pitch, int16_t *area_x)
{
    *n = 0;
    for (int i = 0; i < 6; i++) {
        if (mw_is_window_handle_valid(*k_apps[i].win)) {
            idx[(*n)++] = i;
        }
    }
    *area_x = (int16_t)(START_X + START_W + 6);
    int16_t area_w = (int16_t)((SCR_W - 52) - *area_x);
    *pitch = *n > 0 ? (int16_t)(area_w / *n) : 0;
}

static void tb_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *d)
{
    (void)window_handle;
    int16_t mh = (int16_t)menu_height();
    if (mh > 0) {                                                  /* beside the menu: the desktop, as the window grew over it */
        mw_gl_set_fill(MW_GL_FILL);
        mw_gl_set_border(MW_GL_BORDER_OFF);
        mw_gl_set_solid_fill_colour(W95_TEAL);
        mw_gl_rectangle(d, 0, 0, SCR_W, mh);
    }
    mw_gl_set_fill(MW_GL_FILL);
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_set_solid_fill_colour(W95_GREY);
    mw_gl_rectangle(d, 0, mh, SCR_W, TASKBAR_H);
    mw_gl_set_line(MW_GL_SOLID_LINE);
    mw_gl_set_fg_colour(W95_WHITE);
    mw_gl_hline(d, 0, (int16_t)(SCR_W - 1), mh);
    mw_gl_set_fg_colour(W95_DARK);
    mw_gl_hline(d, 0, (int16_t)(SCR_W - 1), (int16_t)(mh + TASKBAR_H - 1));
    int16_t sy = (int16_t)(mh + 2);
    if (s_menu_open) {
        sunken(d, START_X, sy, START_W, START_H);
    } else {
        raised(d, START_X, sy, START_W, START_H);
    }
    put_text(d, MW_GL_FONT_9, (int16_t)(START_X + 6), (int16_t)(sy + 5), "Meow!", MW_HAL_LCD_BLACK);
    mw_gl_set_fg_colour(W95_SHADOW);                                /* the groove after the button */
    mw_gl_vline(d, (int16_t)(START_X + START_W + 2), sy, (int16_t)(mh + TASKBAR_H - 3));
    mw_gl_set_fg_colour(W95_WHITE);
    mw_gl_vline(d, (int16_t)(START_X + START_W + 3), sy, (int16_t)(mh + TASKBAR_H - 3));
    int n, idx[TB_MAX_BUTTONS];
    int16_t pitch, ax;
    tb_buttons_geometry(&n, idx, &pitch, &ax);
    mw_handle_t front = mw_find_window_with_focus();
    for (int b = 0; b < n; b++) {                                   /* one button per open app window */
        int16_t bx = (int16_t)(ax + b * pitch), bw = (int16_t)(pitch - 2);
        mw_handle_t h = *k_apps[idx[b]].win;
        if (h == front && !(mw_get_window_flags(h) & MW_WINDOW_FLAG_IS_MINIMISED)) {
            sunken(d, bx, sy, bw, START_H);
        } else {
            raised(d, bx, sy, bw, START_H);
        }
        put_text(d, MW_GL_FONT_9, (int16_t)(bx + 3), (int16_t)(sy + 5), k_apps[idx[b]].name, MW_HAL_LCD_BLACK);
    }
    char ram[12];                                                    /* the tray: the free memory in kB, sunken at the right */
    snprintf(ram, sizeof(ram), "%uk", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    sunken(d, (int16_t)(SCR_W - 50), sy, 48, START_H);
    put_text(d, MW_GL_FONT_9, (int16_t)(SCR_W - 44), (int16_t)(sy + 5), ram, MW_HAL_LCD_BLACK);
    if (s_menu_open) {                                               /* the menu: "Programs >", a separator, "Back to home screen" */
        int16_t ty = (int16_t)(mh - TOP_H);
        mw_gl_set_fill(MW_GL_FILL);
        mw_gl_set_border(MW_GL_BORDER_OFF);
        mw_gl_set_solid_fill_colour(MENU_MBKG);
        mw_gl_rectangle(d, 0, ty, SMENU_W, TOP_H);
        mw_gl_set_fg_colour(W95_DARK);
        mw_gl_hline(d, 0, (int16_t)(SMENU_W - 1), ty);
        mw_gl_vline(d, 0, ty, (int16_t)(ty + TOP_H - 1));
        mw_gl_vline(d, (int16_t)(SMENU_W - 1), ty, (int16_t)(ty + TOP_H - 1));
        put_text(d, MW_GL_FONT_9, 8, (int16_t)(ty + 7), "Control Panel", MW_HAL_LCD_BLACK);
        if (s_sub_open) {
            mw_gl_set_solid_fill_colour(W95_NAVY);
            mw_gl_rectangle(d, 2, (int16_t)(ty + 2 + SMENU_IH), (int16_t)(SMENU_W - 4), SMENU_IH);
            put_text(d, MW_GL_FONT_9, 8, (int16_t)(ty + 7 + SMENU_IH), "Programs", W95_WHITE);
            put_text(d, MW_GL_FONT_9, (int16_t)(SMENU_W - 14), (int16_t)(ty + 7 + SMENU_IH), ">", W95_WHITE);
        } else {
            put_text(d, MW_GL_FONT_9, 8, (int16_t)(ty + 7 + SMENU_IH), "Programs", MW_HAL_LCD_BLACK);
            put_text(d, MW_GL_FONT_9, (int16_t)(SMENU_W - 14), (int16_t)(ty + 7 + SMENU_IH), ">", MW_HAL_LCD_BLACK);
        }
        mw_gl_set_fg_colour(W95_SHADOW);
        mw_gl_hline(d, 4, (int16_t)(SMENU_W - 5), (int16_t)(ty + 2 + 2 * SMENU_IH + 3));
        mw_gl_set_fg_colour(W95_WHITE);
        mw_gl_hline(d, 4, (int16_t)(SMENU_W - 5), (int16_t)(ty + 2 + 2 * SMENU_IH + 4));
        put_text(d, MW_GL_FONT_9, 8, (int16_t)(ty + 2 + 2 * SMENU_IH + SMENU_SEP_H + 5), "Back to home screen", MW_HAL_LCD_BLACK);
        if (s_sub_open) {                                            /* the second box: the apps, its bottom on the taskbar */
            int16_t sy2 = (int16_t)(mh - SUB_H);
            mw_gl_set_fill(MW_GL_FILL);
            mw_gl_set_border(MW_GL_BORDER_OFF);
            mw_gl_set_solid_fill_colour(MENU_MBKG);
            mw_gl_rectangle(d, SMENU_W, sy2, SUB_W, SUB_H);
            mw_gl_set_fg_colour(W95_DARK);
            mw_gl_hline(d, SMENU_W, (int16_t)(SMENU_W + SUB_W - 1), sy2);
            mw_gl_vline(d, (int16_t)(SMENU_W + SUB_W - 1), sy2, (int16_t)(sy2 + SUB_H - 1));
            static const char *const prog[3] = {"Terminal", "Wi-Fi", "Remote setup"};
            for (int i = 0; i < 3; i++) {
                put_text(d, MW_GL_FONT_9, (int16_t)(SMENU_W + 8), (int16_t)(sy2 + 2 + i * SMENU_IH + 5), prog[i], MW_HAL_LCD_BLACK);
            }
        }
    }
}

static void tb_message(const mw_message_t *m)
{
    if (m->message_id != MW_TOUCH_DOWN_MESSAGE) {
        return;
    }
    int tx = (int)(m->message_data >> 16), ty = (int)(m->message_data & 0xFFFFu);
    int mh = menu_height();
    ESP_LOGI(TAG, "taskbar touch %d,%d menu_h %d", tx, ty, mh);
    if (ty >= mh) {                                                  /* on the strip */
        if (tx >= START_X && tx < START_X + START_W) {
            s_menu_open = !s_menu_open;
            s_sub_open = 0;
            tb_layout();
            return;
        }
        int n, idx[TB_MAX_BUTTONS];
        int16_t pitch, ax;
        tb_buttons_geometry(&n, idx, &pitch, &ax);
        for (int b = 0; b < n; b++) {
            if (tx >= ax + b * pitch && tx < ax + (b + 1) * pitch - 2) {
                mw_handle_t h = *k_apps[idx[b]].win;
                if (mw_get_window_flags(h) & MW_WINDOW_FLAG_IS_MINIMISED) {
                    mw_set_window_minimised(h, false);
                    mw_bring_window_to_front(h);
                } else if (h == mw_find_window_with_focus()) {
                    mw_set_window_minimised(h, true);
                } else {
                    mw_bring_window_to_front(h);
                }
                mw_paint_all();
                return;
            }
        }
        if (s_menu_open) {
            s_menu_open = s_sub_open = 0;
            tb_layout();
        }
        return;
    }
    if (!s_menu_open) {
        return;
    }
    int top_y = mh - TOP_H;
    if (tx < SMENU_W && ty >= top_y) {                               /* the first box */
        int rel = ty - top_y - 2;
        if (rel < SMENU_IH) {
            s_action = 14;                                           /* Control Panel */
            s_menu_open = s_sub_open = 0;
        } else if (rel < 2 * SMENU_IH) {
            s_sub_open = !s_sub_open;                                /* Programs */
        } else {
            s_action = 100;                                          /* Back to home screen */
            s_menu_open = s_sub_open = 0;
        }
        tb_layout();
        return;
    }
    if (s_sub_open && tx >= SMENU_W && tx < SMENU_W + SUB_W && ty >= mh - SUB_H) {
        int i = (ty - (mh - SUB_H) - 2) / SMENU_IH;
        if (i >= 0 && i < 3) {
            s_action = i;
        }
    }
    s_menu_open = s_sub_open = 0;                                    /* a choice, or a touch beside the menu, closes it */
    tb_layout();
}

void mw_user_root_message_function(const mw_message_t *m)
{
    if (m->message_id == MW_TOUCH_DOWN_MESSAGE) {                  /* a touch on the bare desktop: an icon opens its app */
        int tx = (int)(m->message_data >> 16), ty = (int)(m->message_data & 0xFFFFu);
        int hit = -1;
        for (int i = 0; i < ICON_COUNT; i++) {
            int y = ICON_Y0 + i * ICON_PITCH;
            if (tx >= ICON_X - 8 && tx < ICON_X + 40 && ty >= y - 2 && ty < y + 47) {
                hit = i;
            }
        }
        if (hit >= 0) {
            s_icon_sel = hit;
            s_action = hit;
        } else if (s_icon_sel >= 0) {
            s_icon_sel = -1;
            mw_paint_all();
        }
    }
}

static void open_by_index(int i)
{
    switch (i) {
    case 0: open_terminal(); break;
    case 1: open_wifi(); break;
    case 2: open_setup(); break;
    case 3: open_panel(); break;
    case 10: open_login(); break;
    case 11: open_wifi(); break;
    case 12: mini_ui_calibrate(); mw_paint_all(); break;       /* the four crosses, on the full screen */
    case 13: open_pref(); break;
    case 14: open_panel(); break;
    case 15: open_setup(); break;
    case 16: open_info("System update", "Not built yet.", "This will check the server's system for a newer release,", "show what changes, and update it from here:", "the same update the server's Settings offers.", NULL); break;
    case 17: open_info("Drivers", "Not built yet.", "This will list the drivers on the server, update one,", "or put one back, from the driver index.", NULL, NULL); break;
    case 18: open_info("Packages", "Not built yet.", "Hold a package at its version on a server,", "and deploy packages to other systems: pick the", "systems, pick the packages, send them signed.", NULL); break;
    case 19: open_info("About", "PURR OS Mini 1.2.0 (desktop)", "A client for a PURR OS server: remote login, remote", "setup of new devices, and the server tools to come.", NULL, NULL); break;
    default: break;
    }
}

void mw_user_init(void)
{
    mw_util_rect_t r;
    mw_util_set_rect(&r, 0, TASKBAR_Y, SCR_W, TASKBAR_H);
    s_tb = mw_add_window(&r, "", tb_paint, tb_message, NULL, 0, MW_WINDOW_FLAG_IS_VISIBLE | MW_WINDOW_FLAG_TOUCH_FOCUS_AND_EVENT, NULL);
    mw_paint_all();
}

void mini_wm_run(void)
{
    ESP_LOGI(TAG, "starting MiniWin");
    s_leave = 0;
    s_io = NULL;
    s_dlg = DLG_NONE;
    s_icon_sel = -1;
    s_action = -1;
    s_menu_open = s_sub_open = 0;
    s_win_term = s_win_wifi = s_win_setup = s_win_pref = s_win_panel = s_win_login = s_win_info = s_tb = s_kb_win = MW_INVALID_HANDLE;
    {   /* The Mini hands MiniWin touches that are already screen pixels (its own four-cross calibration, Prefs, Touch). MiniWin's own three-point calibration would put a second,
         * rougher correction on top (found on the CYD: a touch at the bottom edge came out 17 pixels away, so the Start button never answered). So MiniWin is told it is calibrated,
         * with the identity: what it reads is what it gets. */
        MATRIX_CAL id = {1, 0, 0, 0, 1, 0, 1};
        mw_settings_set_to_defaults();
        mw_settings_set_calibration_matrix(&id);
        mw_settings_set_calibrated(true);
        mw_settings_save();
    }
    mw_init();
    int64_t last_tray = 0;
    while (!s_leave) {
        mw_process_message();
        if (s_kb_done) {
            kb_finish();
        }
        if (s_action >= 0) {
            int a = s_action;
            s_action = -1;
            if (a == 100) {
                s_leave = 1;
            } else if (a == 20) {                                    /* Remote login: the Terminal shows the session, and asks for the account first */
                open_terminal();
                s_dlg = DLG_USER;
                text_dialog("Account", "", s_win_term);
            } else {
                open_by_index(a);
            }
        }
        if (s_connect_request) {
            s_connect_request = 0;
            term_say("connecting...\n");
            if (mini_link_shell(remote_run, NULL) != 0) {
                term_say("could not open a shell: the host is out of range, or its shell is off\n(remote.shell on the host)\n");
            }
            mw_paint_all();
        }
        int64_t now = esp_timer_get_time();
        if (now - last_tray > 3000000 && mw_is_window_handle_valid(s_tb) && !s_menu_open) {
            last_tray = now;
            mw_paint_window_client(s_tb);                            /* the memory figure in the tray */
        }
        vTaskDelay(1);
    }
    ESP_LOGI(TAG, "leaving MiniWin");
}
