/* purr_share_tx.h - handing an installed app to a paired device (purr_share_tx.c, the frames in purr_share.h). */
#ifndef PURR_SHARE_TX_H
#define PURR_SHARE_TX_H

#include <stddef.h>
#include <stdint.h>

/* From the UI: sends the package (from heap_caps_malloc; taken, and freed when the transfer ends or at once on failure). 0, or -1 (why). */
int purr_share_send(const uint8_t peer[8], const char *peer_name, uint8_t *pkg, uint32_t len, const char *name, const char *version, char *why, size_t cap);
/* What is going on, or how the last one went ("" before any). 1 while one is under way. */
int purr_share_send_state(char *out, size_t cap);
void purr_share_send_cancel(void);

int purr_share_sending(void);                                  /* 1: the link task should read the share channel */
/* From the link task only: drives the transfer, and takes the receiver's answers. */
void purr_share_send_step(void);
void purr_share_send_message(const uint8_t id[8], const uint8_t *msg, int len);

#endif
