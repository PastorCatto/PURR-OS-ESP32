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

#include "mini_board.h"
#include "mini_link.h"
#include "mini_px.h"
#include "mini_setup.h"
#include "mini_touch.h"
#include "mini_ui.h"
#include "mini_wifi.h"
#include "purr_rdterm.h"

static const char *TAG = "mini-wm";

#define TASKBAR_H 24
#define WIN_X 4
#define WIN_Y 2
#define WIN_W 312
#define WIN_H (MINI_H - TASKBAR_H - 6)
#define WIN_FLAGS (MW_WINDOW_FLAG_HAS_BORDER | MW_WINDOW_FLAG_HAS_TITLE_BAR | MW_WINDOW_FLAG_CAN_BE_CLOSED | MW_WINDOW_FLAG_IS_VISIBLE)
#define CTRL_FLAGS (MW_CONTROL_FLAG_IS_VISIBLE | MW_CONTROL_FLAG_IS_ENABLED)

static volatile int s_leave;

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

static void text_dialog(const char *title, const char *initial, mw_handle_t owner)
{
    static char t[24];
    static char i[8];
    snprintf(t, sizeof(t), "%s", title);
    snprintf(i, sizeof(i), "%s", initial);
    mw_create_window_dialog_text_entry(20, 14, t, i, false, owner);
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
    fill_client(di, MW_HAL_LCD_BLACK);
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
    fill_client(di, MW_HAL_LCD_WHITE);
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
    fill_client(di, MW_HAL_LCD_WHITE);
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
    fill_client(di, MW_HAL_LCD_WHITE);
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

/* ================================================================ the desktop */

static mw_handle_t s_tb_menu, s_tb_term, s_tb_wifi, s_tb_setup, s_tb_pref;
static mw_ui_button_data_t s_tb_menu_d, s_tb_term_d, s_tb_wifi_d, s_tb_setup_d, s_tb_pref_d;

void mw_user_root_paint_function(const mw_gl_draw_info_t *draw_info)
{
    mw_gl_set_solid_fill_colour(MW_HAL_LCD_DARK_CYAN);
    mw_gl_clear_pattern();
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_set_fill(MW_GL_FILL);
    mw_gl_rectangle(draw_info, 0, 0, MW_ROOT_WIDTH, MW_ROOT_HEIGHT - TASKBAR_H);
    mw_gl_set_solid_fill_colour(MW_HAL_LCD_GREY2);
    mw_gl_rectangle(draw_info, 0, MW_ROOT_HEIGHT - TASKBAR_H, MW_ROOT_WIDTH, TASKBAR_H);
}

void mw_user_root_message_function(const mw_message_t *m)
{
    if (m->message_id != MW_BUTTON_PRESSED_MESSAGE) {
        return;
    }
    if (m->sender_handle == s_tb_menu) {
        s_leave = 1;
    } else if (m->sender_handle == s_tb_term) {
        open_terminal();
    } else if (m->sender_handle == s_tb_wifi) {
        open_wifi();
    } else if (m->sender_handle == s_tb_setup) {
        open_setup();
    } else if (m->sender_handle == s_tb_pref) {
        open_pref();
    }
}

void mw_user_init(void)
{
    int16_t y = MW_ROOT_HEIGHT - TASKBAR_H + 4;
    new_button(&s_tb_menu, &s_tb_menu_d, 2, y, MW_ROOT_WINDOW_HANDLE, "Menu");
    new_button(&s_tb_term, &s_tb_term_d, 70, y, MW_ROOT_WINDOW_HANDLE, "Terminal");
    new_button(&s_tb_wifi, &s_tb_wifi_d, 124, y, MW_ROOT_WINDOW_HANDLE, "Wi-Fi");
    new_button(&s_tb_setup, &s_tb_setup_d, 178, y, MW_ROOT_WINDOW_HANDLE, "Setup");
    new_button(&s_tb_pref, &s_tb_pref_d, 232, y, MW_ROOT_WINDOW_HANDLE, "Prefs");
    mw_paint_all();
}

void mini_wm_run(void)
{
    ESP_LOGI(TAG, "starting MiniWin");
    s_leave = 0;
    s_io = NULL;
    s_dlg = DLG_NONE;
    s_win_term = s_win_wifi = s_win_setup = s_win_pref = MW_INVALID_HANDLE;
    mw_init();
    while (!s_leave) {
        mw_process_message();
        if (s_connect_request) {
            s_connect_request = 0;
            term_say("connecting...\n");
            if (mini_link_shell(remote_run, NULL) != 0) {
                term_say("could not open a shell: the host is out of range, or its shell is off\n(remote.shell on the host)\n");
            }
            mw_paint_all();
        }
        vTaskDelay(1);
    }
    ESP_LOGI(TAG, "leaving MiniWin");
}
