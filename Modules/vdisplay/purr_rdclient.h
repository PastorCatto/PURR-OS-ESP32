/* purr_rdclient.h - the client of the remote shell over the link's terminal channel, as plain C: log in to a paired node and run command lines on it (the frames of purr_rdterm.h).
 * The Mini has this inside its own code (mini_link.c); the iPod Video shell's Server Tools uses this one. The radio is behind a small table, so a host test drives it with a pretend node. */
#ifndef PURR_RDCLIENT_H
#define PURR_RDCLIENT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t (*now_ms)(void *ctx);
    void (*sleep_ms)(void *ctx, uint32_t ms);
    int (*send)(void *ctx, const uint8_t id[8], uint8_t channel, const uint8_t *data, size_t len);     /* 0 on success */
    int (*recv)(void *ctx, const uint8_t id[8], uint8_t *channel, uint8_t *buf, size_t cap);           /* bytes, 0 for none */
} purr_rdc_link_t;

typedef struct {
    const purr_rdc_link_t *link;
    void *ctx;                      /* handed back to every call of the table */
    uint8_t peer[8];                /* the node */
    uint32_t login_wait_ms;         /* 0: 20000 (a password check on the node is a long hash) */
    uint32_t line_wait_ms;          /* 0: 12000 for the first answer; each frame of output gives it that long again */
} purr_rdc_t;

/* Signs in. 0 = signed in; 1 = refused (msg says why, from the node); -1 = no answer in time or the frame could not be sent. msg may be NULL. */
int purr_rdc_login(purr_rdc_t *c, const char *user, const char *pass, char *msg, size_t cap);

/* Runs one command line. out gets each frame of output as it comes (printable ASCII only; the node sends a frame per line, so each call is normally one line, without its newline). Returns the command's return code (0..127, or negative as the node sent it), or -1000 when the node
 * stopped answering, -1001 when the line could not be sent, -1002 when the node closed the session. */
typedef void (*purr_rdc_out_fn)(void *octx, const char *text);
int purr_rdc_run(purr_rdc_t *c, const char *line, purr_rdc_out_fn out, void *octx);

/* Ends the session on the node's side. */
void purr_rdc_close(purr_rdc_t *c);

#ifdef __cplusplus
}
#endif

#endif
