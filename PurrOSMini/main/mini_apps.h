/* mini_apps.h - the apps of the server, painted on the Mini from the descriptions the server sends (plan6.md, "Why apps are headless"). */
#ifndef MINI_APPS_H
#define MINI_APPS_H

#include "mini_link.h"
#include "purr_rdclient.h"

/* Lists the apps the server serves and opens the one tapped: its description and records come over the signed-in session (purr_rdview.h) and are painted with the Mini's own list and
 * text screens. Returns 0 when the person leaves, -1 if the link was lost, 1 if the server serves no apps (the caller may show its plain list instead). */
int mini_apps_run(mini_shell_io_t *io);

/* The link of a shell session as the client of purr_rdview.h wants it (the encrypted TCP stream of the host, or the radio session of a node). Defined in mini_link.c. */
void mini_link_rdc_init(mini_shell_io_t *io, purr_rdc_t *c);

#endif
