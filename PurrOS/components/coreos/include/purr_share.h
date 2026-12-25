/* purr_share.h - sharing a signed package between paired devices, on the link session's share channel (PURR_PX_CH_SHARE, plan1.md "Status 2026-12-23").
 *
 * What can be sent: an app, a theme (a shell module) or a driver. The receiver takes what the signed header says it is, never what the offer claims.
 *
 * Pure: the frames and what the receiving side does with them. No radio, no files, no screen; the kernel (purr_share_rx.c) does those. Sharing needs no new trust: a paired
 * sender, a receiver that is waiting for one because a person opened it, and a signed package the receiver checks itself under its own install rules.
 *
 *   sender                                   receiver
 *   OFFER kind, size, name, version  ----->
 *                                    <-----  ANSWER code (0: send it)
 *   DATA offset, bytes (in order)    ----->
 *                                    <-----  RESULT code (0: installed), once a person has said yes or no
 *   CANCEL (either way)
 *
 * The name and version in an offer are only what the sender says; what is shown for approval and installed comes from the signed header of the package. */
#ifndef PURR_SHARE_H
#define PURR_SHARE_H

#include <stdint.h>

#define PURR_SHARE_OFFER   1
#define PURR_SHARE_ANSWER  2
#define PURR_SHARE_DATA    3
#define PURR_SHARE_RESULT  4
#define PURR_SHARE_CANCEL  5

#define PURR_SHARE_KIND_APP    1
#define PURR_SHARE_KIND_THEME  2
#define PURR_SHARE_KIND_DRIVER 3
#define PURR_SHARE_KIND_SYSTEM 4       /* a node's new system, to a node only (purr_nodeupd.h); a device with a screen does not take it */

/* ANSWER and RESULT codes */
#define PURR_SHARE_OK       0
#define PURR_SHARE_REFUSED  1          /* not waiting, locked, said no, or the package is not acceptable */
#define PURR_SHARE_BUSY     2          /* another transfer is under way */
#define PURR_SHARE_TOO_BIG  3
#define PURR_SHARE_FAILED   4          /* it arrived but could not be installed */

#define PURR_SHARE_CHUNK    960        /* data bytes in one frame: with its header it fits the link's reliable queue */
#define PURR_SHARE_NAME_MAX 32
#define PURR_SHARE_VER_MAX  12
#define PURR_SHARE_IDLE_MS  30000u     /* no data for this long: the transfer is given up */
#define PURR_SHARE_ANSWER_MS 15000u    /* the sender: no answer to its offer for this long */
#define PURR_SHARE_RESULT_MS 120000u   /* the sender: the receiver asks its person, then installs */
#define PURR_SHARE_FRAME_MAX (5 + PURR_SHARE_CHUNK)

typedef struct {
    uint8_t kind;
    uint32_t size;                     /* the whole package file */
    char name[PURR_SHARE_NAME_MAX];
    char version[PURR_SHARE_VER_MAX];
} purr_share_offer_t;

/* Frames: each returns the length written, or -1 if it does not fit. */
int purr_share_offer_put(const purr_share_offer_t *o, uint8_t *out, int cap);
int purr_share_reply_put(uint8_t type, uint8_t code, const char *text, uint8_t *out, int cap);       /* ANSWER or RESULT; long text is cut */
int purr_share_data_put(uint32_t offset, const uint8_t *data, int n, uint8_t *out, int cap);
int purr_share_offer_get(const uint8_t *msg, int len, purr_share_offer_t *o);                         /* 0, or -1: not a well formed offer */
int purr_share_kind_of(const uint8_t *package, uint32_t len);                                         /* PURR_SHARE_KIND_* by the package's header, or 0 */

typedef enum { PURR_SHARE_RX_IDLE = 0, PURR_SHARE_RX_DATA, PURR_SHARE_RX_COMPLETE } purr_share_state_t;

typedef struct {
    purr_share_state_t state;
    uint8_t peer[8];                   /* who is sending */
    purr_share_offer_t offer;
    uint32_t got;
    uint32_t last_ms;                  /* when data last came (or it was accepted) */
} purr_share_rx_t;

typedef enum {
    PURR_SHARE_EV_NONE = 0,            /* nothing for the caller to do */
    PURR_SHARE_EV_OFFER,               /* an offer that fits, in r->offer and r->peer: the caller accepts or refuses it. It may replace an unfinished one of the same device */
    PURR_SHARE_EV_BUSY,                /* an offer while one is under way: refuse it */
    PURR_SHARE_EV_TOO_BIG,             /* an offer larger than max_size: refuse it */
    PURR_SHARE_EV_DATA,                /* more of it came in */
    PURR_SHARE_EV_COMPLETE,            /* all of it is in the buffer: check it */
    PURR_SHARE_EV_ENDED,               /* the sender gave up or broke the order: the transfer is over */
} purr_share_event_t;

void purr_share_rx_reset(purr_share_rx_t *r);
/* One message of the share channel from `peer`. `buf` must hold r->offer.size bytes once accepted (NULL before). */
purr_share_event_t purr_share_rx_feed(purr_share_rx_t *r, const uint8_t peer[8], const uint8_t *msg, int len, uint32_t max_size, uint8_t *buf, uint32_t now_ms);
void purr_share_rx_accept(purr_share_rx_t *r, uint32_t now_ms);          /* after EV_OFFER: data may come */
int purr_share_rx_timed_out(const purr_share_rx_t *r, uint32_t now_ms);  /* 1: waiting for data for too long */

/* The sending side. The package stays the caller's until the state is DONE; then code (PURR_SHARE_*) and text say how it went. */
typedef enum {
    PURR_SHARE_TX_IDLE = 0,
    PURR_SHARE_TX_OFFER,               /* the offer is to go out */
    PURR_SHARE_TX_ASKED,               /* waiting for the answer */
    PURR_SHARE_TX_DATA,                /* sending */
    PURR_SHARE_TX_SENT,                /* all of it went: waiting for the result */
    PURR_SHARE_TX_DONE,
} purr_share_tx_state_t;

typedef struct {
    purr_share_tx_state_t state;
    uint8_t peer[8];
    purr_share_offer_t offer;
    const uint8_t *data;               /* offer.size bytes */
    uint32_t sent;
    uint32_t last_ms;                  /* the last step forward */
    uint8_t code;
    char text[64];                     /* what was said about it, printable ASCII */
} purr_share_tx_t;

/* 0, or -1: the offer is not well formed or there is nothing to send. */
int purr_share_tx_start(purr_share_tx_t *t, const uint8_t peer[8], const purr_share_offer_t *o, const uint8_t *data, uint32_t now_ms);
/* The next frame for the link into out (PURR_SHARE_FRAME_MAX is enough): its length, or 0 when there is nothing to send now. */
int purr_share_tx_next(const purr_share_tx_t *t, uint8_t *out, int cap);
void purr_share_tx_sent(purr_share_tx_t *t, uint32_t now_ms);                     /* the link took that frame */
/* A message of the share channel from `peer`. 1: the transfer is over now; 0: not over, or not for us. */
int purr_share_tx_feed(purr_share_tx_t *t, const uint8_t peer[8], const uint8_t *msg, int len, uint32_t now_ms);
int purr_share_tx_timed_out(const purr_share_tx_t *t, uint32_t now_ms);

#endif
