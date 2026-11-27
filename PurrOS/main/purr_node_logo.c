/* purr_node_logo.c - the boot logo of a board with a small screen (the Heltec node's 128 x 64 OLED), "PURR OS", like the big screens' boot logo on a smaller scale (plan9.md).
 * The display driver is loaded first thing at start (commands.c, boot_display_first) so the logo is up in about two seconds instead of the screen staying dark until every driver is in;
 * a progress bar and one line of text say what the start is doing. The console is not put on the screen until something needs it (the pairing question), so the logo stays. */
#include "sdkconfig.h"

#if CONFIG_PURR_PROFILE_FULL && !CONFIG_PURR_BOARD_COLOR_LCD

#include <string.h>

#include "purr_display.h"
#include "purr_gfx.h"
#include "purr_kernel.h"

#define ON 0xFFFF
#define OFF 0x0000

void purr_node_logo(int progress, const char *line)
{
    const purr_display_v2_t *d = purr_kernel_display();
    if (d == NULL || d->fill == NULL) {
        return;
    }
    d->fill(0, 0, 128, 64, OFF);
    purr_gfx_text(d, 22, 12, "PURR OS", ON, OFF, 2);              /* the name, centred (84 px wide) */
    if (line != NULL) {
        int w = (int)strlen(line) * 6;
        purr_gfx_text(d, (128 - w) / 2, 36, line, ON, OFF, 1);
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

#endif
