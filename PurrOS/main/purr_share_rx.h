/* purr_share_rx.h - apps handed over by a paired device (purr_share_rx.c, the frames in purr_share.h). */
#ifndef PURR_SHARE_RX_H
#define PURR_SHARE_RX_H

#include <stdint.h>

#define PURR_SHARE_OPEN_S 120          /* how long "Receive an app" waits */

void purr_share_open(int seconds);     /* a person asks to receive (Settings, Connectivity); 0 closes it */
int purr_share_open_left(void);        /* seconds left; 0: closed */
int purr_share_listening(void);        /* 1: the link task should read the share channel (open, or a transfer under way) */

/* From the link task only: a message of the share channel (`session` is the peer's session number), each paired device's session every round, and a look every round. */
void purr_share_message(const uint8_t id[8], uint8_t session, const uint8_t *msg, int len);
void purr_share_session(const uint8_t id[8], uint8_t session);
void purr_share_drained(void);         /* every session has been read once while listening: offers count from here on */
void purr_share_poll(void);

#endif
