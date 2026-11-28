/* purr_rdview.h - an app's views, actions and description across the link, as plain C (plan6.md, "Why apps are headless").
 *
 * A device that has the app (a headless node, a T-Deck) SERVES it; a device with a screen (the Mini, the T-Deck's Server Tools) PAINTS it from the app's description.
 * Only plain text and a checked description cross: a request is "which app, which view, which arguments, which row", the answer is a record (`field=value` lines) or the
 * description blob. A tap is already an `open:` or an `action:` of the description, so the client sends only an action name and its arguments, never raw touches.
 *
 * The frames travel on the terminal channel AFTER the remote shell login (so the client is paired and signed in: the host decides who may ask). They are binary, unlike the
 * shell's text frames, and have their own first bytes:
 *     client -> host   [PURR_RDV_REQ][seq][op][strings, each ended by a NUL]
 *     host -> client   [PURR_RDV_REP][seq][index][last 0/1][data]     (index 0 starts with the result code as an int16, little endian)
 * Which permissions an action needs is the HOST's business (the app asks its own OS); the host serves only what the table lets it, and only declared actions run. */
#ifndef PURR_RDVIEW_H
#define PURR_RDVIEW_H

#include <stddef.h>
#include <stdint.h>

#include "purr_rdclient.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_RDV_REQ 7
#define PURR_RDV_REP 8
#define PURR_RDV_CHUNK 192                 /* data bytes in one reply frame (the shell's frames carry up to PURR_RDT_MAX_TEXT) */
#define PURR_RDV_MAX_REPLY 6144            /* the longest reply: a description blob */

#define PURR_RDV_OP_APPS  1                /* [] -> the names of the apps that serve views, one per line */
#define PURR_RDV_OP_DESC  2                /* [app][profile] -> the description blob (an app with none for the profile falls back to "default") */
#define PURR_RDV_OP_COUNT 3                /* [app][view][args] -> rc = the number of rows, or negative */
#define PURR_RDV_OP_ROW   4                /* [app][view][args][index] -> the record */
#define PURR_RDV_OP_ACT   5                /* [app][action][args] -> rc, and the app's answer text */
#define PURR_RDV_OP_HELLO 6                /* [profile name] -> rc 0; tells the host what is painting (it can pick what to offer) */
#define PURR_RDV_OP_OPEN  7                /* [app] -> rc 0 once the app is running and serves views (the host starts it), -3 if it does not serve views, other negative: could not start */
#define PURR_RDV_OP_GEN   8                /* [app] -> rc = a counter (15 bits) that moves whenever the app says a view changed: a client that sees it move asks for its rows again */
#define PURR_RDV_OP_IMAGE 9                /* [app][id] -> data = width (u16), height (u16), then RGB565 little endian, at most PURR_RDV_MAX_PX pixels */
#define PURR_RDV_MAX_PX   1024             /* 32 x 32 */

/* What the host offers. Each returns >= 0 / 0, or a negative error as the app runtime does. Strings are NUL-terminated and bounded by the caller. */
typedef struct {
    int (*apps)(void *ctx, char *out, size_t cap);                                                    /* names, '\n' separated; returns the length */
    const uint8_t *(*desc)(void *ctx, const char *app, const char *profile, uint32_t *len);          /* NULL if there is none */
    int (*count)(void *ctx, const char *app, const char *view, const char *args);
    int (*row)(void *ctx, const char *app, const char *view, const char *args, int index, char *out, size_t cap);   /* length or negative */
    int (*action)(void *ctx, const char *app, const char *action, const char *args, char *out, size_t cap);        /* rc; the answer text in out */
    int (*open)(void *ctx, const char *app);                                                          /* starts it if it is not running; 0 when it serves views */
    int (*gen)(void *ctx, const char *app);                                                           /* the change counter, >= 0, or negative */
    int (*image)(void *ctx, const char *app, const char *id, uint16_t *px, uint32_t cap_px, int *w, int *h);       /* 0 and the size, or negative */
} purr_rdv_host_t;

typedef int (*purr_rdv_send_fn)(void *sctx, const uint8_t *frame, int n);                              /* 0 on success */

/* Handles one request frame and sends the reply frames. Returns 0 if the frame was a request (answered, maybe with an error code), -1 if it is not one. */
int purr_rdv_serve(const purr_rdv_host_t *h, void *hctx, const uint8_t *req, int n, purr_rdv_send_fn send, void *sctx);

/* The client side, over the logged-in session `c` (purr_rdc_login). Each returns the host's result code (>= 0 normally), or -1000 no answer in time, -1001 could not send,
 * -1002 the host closed the session, -1003 a reply that does not fit or is malformed. `out`/`outlen` get the data of the reply (NUL-terminated if there is room). */
int purr_rdv_apps(purr_rdc_t *c, char *out, size_t cap);
int purr_rdv_hello(purr_rdc_t *c, const char *profile);
int purr_rdv_desc(purr_rdc_t *c, const char *app, const char *profile, uint8_t *out, size_t cap, size_t *outlen);
int purr_rdv_count(purr_rdc_t *c, const char *app, const char *view, const char *args);
int purr_rdv_row(purr_rdc_t *c, const char *app, const char *view, const char *args, int index, char *out, size_t cap);
int purr_rdv_action(purr_rdc_t *c, const char *app, const char *action, const char *args, char *out, size_t cap);
int purr_rdv_open(purr_rdc_t *c, const char *app);
int purr_rdv_gen(purr_rdc_t *c, const char *app);                                   /* the counter, or a negative error */
int purr_rdv_image(purr_rdc_t *c, const char *app, const char *id, uint16_t *px, uint32_t cap_px, int *w, int *h);   /* 0, or the host's error */

#ifdef __cplusplus
}
#endif

#endif
