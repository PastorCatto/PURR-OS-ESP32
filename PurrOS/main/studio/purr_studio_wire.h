/*
 * purr_studio_wire.h - the messages between PURR Studio and the computer's helper (Studio/SPEC.md), over an already secured stream.
 *
 * Portable C: the caller gives the sealing, the opening and the sending, and passes in the bytes it receives. A message is [type u8][flags u8][seq u16][length u32]
 * [payload], sealed, and sent as [u16 length][sealed bytes]; a payload over 3000 bytes goes on in further records with the MORE flag.
 */
#ifndef PURR_STUDIO_WIRE_H
#define PURR_STUDIO_WIRE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PURR_ST_HELLO = 1, PURR_ST_WELCOME, PURR_ST_REQUEST, PURR_ST_REPLY, PURR_ST_OUTPUT, PURR_ST_DONE, PURR_ST_PING, PURR_ST_PONG };

#define PURR_ST_PORT        47810
#define PURR_ST_CHUNK       3000u               /* payload bytes in one record */
#define PURR_ST_MAX_RECORD  4200u               /* the largest sealed record taken or made */
#define PURR_ST_MAX_IN      (64u * 1024u)       /* the largest whole message taken from the helper */

typedef struct {
    int (*seal)(void *ctx, const uint8_t *pt, size_t n, uint8_t *out, size_t cap);    /* the sealed length, < 0 on failure */
    int (*open)(void *ctx, const uint8_t *rec, size_t n, uint8_t *pt, size_t cap);    /* the plain length, < 0 for a record that does not check out */
    int (*send)(void *ctx, const uint8_t *data, size_t n);                            /* all n bytes: 0, or < 0 */
    void *ctx;
} purr_st_io_t;

/* The caller owns the memory: `in` collects a whole message (PURR_ST_MAX_IN + 1 bytes), the rest is for one record. */
typedef struct {
    purr_st_io_t io;
    uint8_t rec[2 + PURR_ST_MAX_RECORD];        /* the record being received */
    size_t rec_n;
    uint8_t plain[PURR_ST_MAX_RECORD];
    uint8_t out[2 + PURR_ST_MAX_RECORD];
    uint8_t msg[8 + PURR_ST_CHUNK];
    uint8_t *in;                                /* the message being put together */
    size_t in_cap, in_n;
    int in_type;                                /* 0: none */
    uint16_t seq;
    int (*got)(void *ctx, int type, char *json, size_t n);      /* a whole message; json is n bytes and a terminator. < 0 ends the session */
    void *got_ctx;
} purr_st_wire_t;

void purr_st_wire_init(purr_st_wire_t *w, const purr_st_io_t *io, uint8_t *in, size_t in_cap, int (*got)(void *, int, char *, size_t), void *got_ctx);
void purr_st_wire_reset(purr_st_wire_t *w);     /* a new stream: nothing half received is kept */
int purr_st_wire_send(purr_st_wire_t *w, int type, const char *json, size_t n);     /* 0, or -1 if it could not be sealed or sent */
int purr_st_wire_feed(purr_st_wire_t *w, const uint8_t *data, size_t n);           /* bytes from the stream: 0, or -1 for anything that does not check out */

/* A JSON string written into out (with its quotes): the bytes written, or -1 if it does not fit. For requests that carry a passphrase, so that no copy of it is
 * left in a JSON tree. */
int purr_st_json_str(char *out, size_t cap, const char *s);

void purr_st_wipe(void *p, size_t n);           /* memory that held a secret, cleared in a way the compiler keeps */

#ifdef __cplusplus
}
#endif

#endif
