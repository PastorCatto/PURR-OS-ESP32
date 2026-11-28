/* mini_term.c - see mini_term.h. */
#include "mini_term.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_timer.h"

#include "mini_board.h"
#include "mini_gfx.h"
#include "mini_link.h"
#include "mini_px.h"
#include "mini_ui.h"
#include "mini_wifi.h"
#include "purr_rdterm.h"

#define BAR_H 22
#define STRIP_H 30
#define LINE_H 12
#define ROWS ((MINI_H - BAR_H - STRIP_H) / LINE_H)
#define HIST 8                            /* the lines kept for the Up key */
#define MAX_LINE 100                     /* a line must fit one message (mini_link.c sends up to 128 bytes) */
#define TERM_BG MINI_RGB(0x12, 0x14, 0x18)
#define TERM_FG MINI_RGB(0xD8, 0xDE, 0xE6)
#define TERM_DIM MINI_RGB(0x80, 0x88, 0x94)

static purr_rdt_screen_t s_scr;
static int s_scroll;                     /* rows back from the last */
static char s_host[24];

static void draw(bool remote)
{
    mini_fill_gradient(0, 0, MINI_W, BAR_H - 2, MINI_SILVER0, MINI_SILVER1);
    mini_fill(0, BAR_H - 2, MINI_W, 1, MINI_EDGE);
    mini_fill(0, BAR_H - 1, MINI_W, 1, MINI_HAIR);
    char title[40];
    snprintf(title, sizeof(title), remote ? "Terminal: %.20s" : "Terminal (local)", s_host);
    mini_draw_text_in(0, 2, MINI_W, 1, &mini_font_row, title, MINI_INK, mini_mix(MINI_SILVER0, MINI_SILVER1, 128));
    for (int r = 0; r < ROWS; r++) {
        int back = s_scroll + ROWS - 1 - r;
        mini_draw_text_in(4, BAR_H + r * LINE_H, MINI_W - 8, 0, &mini_font_small, purr_rdt_screen_row(&s_scr, back), TERM_FG, TERM_BG);
    }
    int y = MINI_H - STRIP_H;
    mini_fill(0, y, MINI_W, STRIP_H, MINI_SILVER1);
    mini_frame(4, y + 3, MINI_W - 8, STRIP_H - 6, MINI_EDGE);
    mini_fill(5, y + 4, MINI_W - 10, STRIP_H - 8, MINI_WHITE);
    mini_draw_text_in(10, y + 8, MINI_W - 20, 0, &mini_font_small, s_scroll > 0 ? "(scrolled: tap here to type)" : "tap here and type a command", MINI_DIM, MINI_WHITE);
}

static int info(void *ctx, const char *key, char *out, size_t cap)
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

static void on_out(void *ctx, const char *text)
{
    (void)ctx;
    purr_rdt_screen_write(&s_scr, text);
    s_scroll = 0;
    draw(true);
}

#define TERM_EXIT 0
#define TERM_CONNECT 1
#define TERM_DISCONNECT 2

/* The one loop, local (io NULL) or on an open remote shell. */
static int term_loop(mini_shell_io_t *io)
{
    bool remote = io != NULL;
    draw(remote);
    for (;;) {
        int x, y;
        mini_ui_tap(&x, &y, 0);
        if (y < BAR_H) {
            return remote ? TERM_DISCONNECT : TERM_EXIT;               /* the bar is Back */
        }
        if (y < MINI_H - STRIP_H) {
            int step = ROWS / 2;
            if (y < BAR_H + (MINI_H - BAR_H - STRIP_H) / 2) {
                if (s_scroll + step < s_scr.count) {
                    s_scroll += step;
                }
            } else {
                s_scroll = s_scroll > step ? s_scroll - step : 0;
            }
            draw(remote);
            continue;
        }
        char line[MAX_LINE + 1];
        static char hist[HIST][MAX_LINE + 1];                          /* the lines typed in this Terminal, oldest first, for the Up and Down keys */
        static int nhist;
        const char *hp[HIST];
        for (int i = 0; i < nhist; i++) {
            hp[i] = hist[i];
        }
        if (!mini_ui_text_soft("Terminal", remote ? "command (!help for the local ones)" : "command (help lists them)", line, sizeof(line), hp, nhist)) {
            draw(remote);
            continue;
        }
        if (line[0] != '\0' && (nhist == 0 || strcmp(hist[nhist - 1], line) != 0)) {
            if (nhist == HIST) {
                memmove(hist[0], hist[1], (size_t)(HIST - 1) * sizeof(hist[0]));
                nhist--;
            }
            snprintf(hist[nhist++], sizeof(hist[0]), "%s", line);
        }
        s_scroll = 0;
        purr_rdt_screen_write(&s_scr, remote ? "$ " : "> ");
        purr_rdt_screen_write(&s_scr, line);
        purr_rdt_screen_write(&s_scr, "\n");
        char out[200];
        int k = purr_rdt_local(line, remote, info, NULL, out, sizeof(out));
        switch (k) {
        case PURR_RDT_L_DONE:
            purr_rdt_screen_write(&s_scr, out);
            break;
        case PURR_RDT_L_CLEAR:
            purr_rdt_screen_init(&s_scr);
            break;
        case PURR_RDT_L_CONNECT:
            if (remote) {
                purr_rdt_screen_write(&s_scr, "already connected\n");
                break;
            }
            return TERM_CONNECT;
        case PURR_RDT_L_DISCONNECT:
            if (!remote) {
                purr_rdt_screen_write(&s_scr, "no shell is open\n");
                break;
            }
            return TERM_DISCONNECT;
        case PURR_RDT_L_EXIT:
            return remote ? TERM_DISCONNECT : TERM_EXIT;
        default: {                                                  /* not local, and a shell is open: the host runs it */
            int rc = io->line(io, line, on_out, NULL);
            if (rc < 0) {
                purr_rdt_screen_write(&s_scr, "the link to the host was lost\n");
                draw(remote);
                return TERM_DISCONNECT;
            }
            if (rc != 0) {
                char m[24];
                snprintf(m, sizeof(m), "[%d]\n", rc);
                purr_rdt_screen_write(&s_scr, m);
            }
            break;
        }
        }
        draw(remote);
    }
}

static void remote_run(mini_shell_io_t *io, void *ctx)
{
    (void)ctx;
    char user[PURR_RDT_MAX_NAME], pass[65], msg[PURR_RDT_MAX_TEXT + 1];
    if (!mini_ui_text("Sign in on the host", "account name", user, sizeof(user), false) || user[0] == '\0') {
        purr_rdt_screen_write(&s_scr, "cancelled\n");
        return;
    }
    if (!mini_ui_text("Sign in on the host", "its password", pass, sizeof(pass), true) || pass[0] == '\0') {
        purr_rdt_screen_write(&s_scr, "cancelled\n");
        return;
    }
    if (io->login(io, user, pass, msg, sizeof(msg)) != 0) {
        purr_rdt_screen_write(&s_scr, "the host said: ");
        purr_rdt_screen_write(&s_scr, msg);
        purr_rdt_screen_write(&s_scr, "\n");
        memset(pass, 0, sizeof(pass));
        return;
    }
    memset(pass, 0, sizeof(pass));
    purr_rdt_screen_write(&s_scr, "connected: commands now run on the host.\n!help lists the local ones, !disconnect closes.\n");
    term_loop(io);
    purr_rdt_screen_write(&s_scr, "disconnected\n");
}

void mini_term_run(void)
{
    purr_rdt_screen_init(&s_scr);
    s_scroll = 0;
    purr_link_peer_t p;
    snprintf(s_host, sizeof(s_host), "%s", mini_px_paired_host(&p) ? p.name : "host");
    mini_fill(0, 0, MINI_W, MINI_H, TERM_BG);
    purr_rdt_screen_write(&s_scr, "PURR OS Mini terminal. Type help.\n");
    for (;;) {
        mini_fill(0, 0, MINI_W, MINI_H, TERM_BG);
        int r = term_loop(NULL);
        if (r == TERM_EXIT) {
            return;
        }
        if (r == TERM_CONNECT) {
            mini_ui_status("Terminal", "Connecting to the host", s_host);
            if (mini_link_shell(remote_run, NULL) != 0) {
                purr_rdt_screen_write(&s_scr, "could not open a shell: the host is out of range, or its shell is off\n(Settings > remote.shell on the host)\n");
            }
        }
    }
}
