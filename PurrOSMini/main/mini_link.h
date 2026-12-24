/* mini_link.h - the remote display client (RemoteDisplay/SPEC.md): finds a PURR host on the network, opens a session and draws what it sends.
 * NOT YET: pairing and encryption (spec section 4). Until they exist this link is open, and the host it reconnects to is simply the one it used last. */
#ifndef MINI_LINK_H
#define MINI_LINK_H

#include <stdbool.h>

#define MINI_LINK_LOST 0                 /* a session ran and the host went away or ended it */
#define MINI_LINK_MENU 1                 /* the user held the top right corner during a session: back to the iPod home */
#define MINI_LINK_NOHOST 2               /* no host answered in time, or the user tapped Cancel */

bool mini_link_have_last(void);          /* a host this Mini has used before */
/* Quiet: tries the host used last time first, then asks the network, for up to timeout_ms, with a small "Connecting" screen (Cancel works). If one answers it runs the session. */
int mini_link_reconnect(int timeout_ms);
/* The searching screen with a Cancel button: looks until a host answers (then runs the session) or the user cancels. */
int mini_link_search(void);
/* What the next searches and reconnects ask the host for: its own screen (PURR_RD_MODE_MIRROR, the start) or a second one (PURR_RD_MODE_EXTEND). */
void mini_link_display_mode(int mode);

/* The pairing question, for whatever screen is waiting: if a pairing has reached the six digits (the other device started it, or ours did), shows the code screen until it is answered or gone.
 * 1 if it took over the screen. Hand it to mini_ui_set_interrupt. */
int mini_link_pair_interrupt(void);
/* Pairs with a device in range (the whole exchange: the request, the six digits on both screens, the answer): true once it is paired. */
#include "purr_driver_class.h"
bool mini_link_pair(const purr_link_peer_t *p);


/* The Terminal's connection (purr_rdterm.h): a session with the paired host that asks for the shell only (no screen stream). run is called once the encrypted session is up, with the
 * two calls it needs; when it returns the session is closed. Returns 0 if run was called, -1 if there is no paired host in range or it refused (the shell is off there). */
typedef struct mini_shell_io {
    /* Signs in on the host: 0 if accepted, else -1 with the host's reason in msg (cap bytes), or "no answer". */
    int (*login)(struct mini_shell_io *io, const char *user, const char *pass, char *msg, int cap);
    /* Sends one line and hands every piece of output to out as it arrives. Returns the command's result, or -1 if the link was lost or the host stopped answering. */
    int (*line)(struct mini_shell_io *io, const char *line, void (*out)(void *ctx, const char *text), void *ctx);
    int sock;
} mini_shell_io_t;
int mini_link_shell(void (*run)(mini_shell_io_t *io, void *ctx), void *ctx);
/* The same, to a node that has no network: over the encrypted session of the radio link (the terminal channel), id the paired device. 0 if run was called, -1 if the session did not come up. */
int mini_link_node_shell(const uint8_t id[8], void (*run)(mini_shell_io_t *io, void *ctx), void *ctx);
#endif
