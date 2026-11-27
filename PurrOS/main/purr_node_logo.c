/* purr_node_logo.c - the boot logo of a board with a small screen (the Heltec node's 128 x 64 OLED), "PURR OS", like the big screens' boot logo on a smaller scale (plan9.md).
 * The display driver is loaded first thing at start (commands.c, boot_display_first) so the logo is up in about two seconds instead of the screen staying dark until every driver is in;
 * a progress bar and one line of text say what the start is doing. The console is not put on the screen until something needs it (the pairing question), so the logo stays. */
#include "sdkconfig.h"

#if CONFIG_PURR_PROFILE_FULL && !CONFIG_PURR_BOARD_COLOR_LCD

#include <string.h>

#include "purr_display.h"
#include "purr_gfx.h"
#include "purr_kernel.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "login.h"
#include "purr_link.h"
#include "purr_net.h"
#include "purr_settings.h"

/* The Heltec's glass shows the right edge cut off a little (seen on the bench: the name ran slightly off the screen), so the text sits this many pixels left of the middle. */
#define LOGO_SHIFT 6
#define ON 0xFFFF
#define OFF 0x0000

static int64_t s_ready_at;                                        /* when the start finished (the logo said SETUP MODE or READY) */
int purr_node_console_on;                                         /* set when the console has taken the screen (the pairing question): the status page keeps off it */

void purr_node_logo(int progress, const char *line)
{
    if (progress >= 100) {
        s_ready_at = esp_timer_get_time();
    }
    const purr_display_v2_t *d = purr_kernel_display();
    if (d == NULL || d->fill == NULL) {
        return;
    }
    d->fill(0, 0, 128, 64, OFF);
    int scale = 2;
    int w = purr_gfx_text_width("PURR OS", scale);                /* the real width of the text, not a guess: the cells are wider than they look */
    if (w > 124) {
        scale = 1;
        w = purr_gfx_text_width("PURR OS", scale);
    }
    int x = (128 - w) / 2 - LOGO_SHIFT;
    purr_gfx_text(d, x < 0 ? 0 : x, 12, "PURR OS", ON, OFF, scale);
    if (line != NULL) {
        int lw = purr_gfx_text_width(line, 1);
        int lx = (128 - lw) / 2 - LOGO_SHIFT;
        purr_gfx_text(d, lx < 0 ? 0 : lx, 36, line, ON, OFF, 1);
    }
    if (progress < 0) {
        progress = 0;
    }
    if (progress > 100) {
        progress = 100;
    }
    d->fill(4, 54, 120, 1, ON);                                  /* the bar: a frame and the part that is done */
    d->fill(4, 61, 120, 1, ON);
    d->fill(4, 54, 1, 8, ON);
    d->fill(123, 54, 1, 8, ON);
    d->fill(6, 56, (116 * progress) / 100, 4, ON);
}


/* After the start, the logo gives way to a page of facts about the node, redrawn every five seconds (the screen is the node's only display: a simple page to read, until it has a UI of
 * its own). Not while the console has the screen (the pairing question). */
void purr_node_status_tick(void)
{
    static int64_t last;
    int64_t now = esp_timer_get_time();
    const purr_display_v2_t *d = purr_kernel_display();
    if (d == NULL || s_ready_at == 0 || purr_node_console_on || now - s_ready_at < 4000000 || now - last < 5000000) {
        return;
    }
    last = now;
    char name[24] = "", mt[8] = "";
    purr_settings_kv_get("device.name", name, sizeof(name));
    purr_settings_kv_get("node.meshtastic", mt, sizeof(mt));
    purr_link_peer_t pr[4], all[8];
    int paired = purr_link_paired(pr, 4), heard = purr_link_nearby(all, 8);
    purr_net_status_t ns;
    purr_net_status(&ns);
    long up = (long)(now / 1000000);
    char l[8][40];
    snprintf(l[0], sizeof(l[0]), "PURR OS node");
    snprintf(l[1], sizeof(l[1]), "%.21s", name[0] != '\0' ? name : "(no name yet)");
    snprintf(l[2], sizeof(l[2]), "%s", purr_login_node_is_set_up() ? "READY" : "SETUP MODE");
    snprintf(l[3], sizeof(l[3]), "paired %d  heard %d", paired < 0 ? 0 : paired, heard < 0 ? 0 : heard);
    snprintf(l[4], sizeof(l[4]), "radio %s", purr_class_ops(PURR_DRV_CLASS_LORA, NULL) != NULL ? "ok" : "none");
    snprintf(l[5], sizeof(l[5]), "meshtastic %s", mt[0] == '1' ? "on" : "off");
    snprintf(l[6], sizeof(l[6]), "wifi %.18s", ns.connected ? ns.ip : "off");
    snprintf(l[7], sizeof(l[7]), "up %ld:%02ld  %uK", up / 3600, (up / 60) % 60, (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    d->fill(0, 0, 128, 64, OFF);
    for (int i = 0; i < 8; i++) {
        purr_gfx_text(d, 2, i * 8, l[i], ON, OFF, 1);
    }
}

#endif
