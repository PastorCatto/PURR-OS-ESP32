/* purr_node_term.h - the shell on the link's session (purr_node_term.c): one message of the terminal channel from a paired device. */
#ifndef PURR_NODE_TERM_H
#define PURR_NODE_TERM_H

#include <stdint.h>

/* `session` is the peer's session number (purr_link_peer_t): a sign-in belongs to the one it was made in. */
void purr_node_term_handle(const uint8_t id[8], uint8_t session, const uint8_t *msg, int len);

/* The device of the signed-in administrator, or NULL. Only looks: it does not count as use of the sign-in. */
const uint8_t *purr_node_term_admin(void);
void purr_node_term_session(const uint8_t id[8], uint8_t session);      /* each poll, for every paired device (0: no session) */
void purr_node_term_drop(void);                                          /* forget any sign-in (the shell was switched off) */

#endif
