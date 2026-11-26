/* purr_rdterm.h - the Terminal of the Mini PDA desktop, as plain C (RemoteDisplay/SPEC.md section 4a): the shell frames, the scrollback screen and the small set of LOCAL
 * commands that need no host. No libc beyond string.h, so it goes into the Mini and the host's session code alike, and is tested on the computer (test_rdterm.c).
 *
 * The frames travel as PURR_RD_T_SHELL messages whose first payload byte is one of PURR_RDT_*. Text is printable ASCII only (0x20..0x7E): every byte of anything the other
 * side sent that is not, is dropped before it reaches the screen, so a host cannot move the Mini's cursor, clear it or play tricks with escape codes. */
#ifndef PURR_RDTERM_H
#define PURR_RDTERM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_RDT_LOGIN  1          /* client -> host: [1][ulen][user][plen][password] */
#define PURR_RDT_RESULT 2          /* host -> client: [2][ok 0/1][text]: the answer to a login */
#define PURR_RDT_LINE   3          /* client -> host: [3][text]: one command line */
#define PURR_RDT_OUT    4          /* host -> client: [4][text]: a piece of output (may come many times) */
#define PURR_RDT_DONE   5          /* host -> client: [5][rc as int8]: the line has finished */
#define PURR_RDT_CLOSE  6          /* either way: the session ends */
#define PURR_RDT_MAX_TEXT 200      /* text bytes in one frame (the host's message buffer is 256) */
#define PURR_RDT_MAX_NAME 24

/* Each put returns the payload length, or -1 (too long or short buffer); each get returns 0 or -1 (wrong kind, short, a length that does not fit). Text gets are NUL-terminated and
 * cleaned of anything that is not printable ASCII. */
int purr_rdt_login_put(const char *user, const char *pass, uint8_t *out, int cap);
int purr_rdt_login_get(const uint8_t *in, int n, char *user, int ucap, char *pass, int pcap);
int purr_rdt_text_put(uint8_t kind, const char *text, uint8_t *out, int cap);      /* LINE, OUT */
int purr_rdt_text_get(uint8_t kind, const uint8_t *in, int n, char *text, int cap);
int purr_rdt_result_put(int ok, const char *text, uint8_t *out, int cap);
int purr_rdt_result_get(const uint8_t *in, int n, int *ok, char *text, int cap);
int purr_rdt_done_put(int rc, uint8_t *out, int cap);
int purr_rdt_done_get(const uint8_t *in, int n, int *rc);

/* ---------------------------------------------------------------- the scrollback screen */

#define PURR_RDT_COLS 40
#define PURR_RDT_ROWS 60           /* the history kept; the screen shows the last few */

typedef struct {
    char rows[PURR_RDT_ROWS][PURR_RDT_COLS + 1];
    int count;                     /* rows in use, 1..PURR_RDT_ROWS (the last is the one being written) */
    int col;
} purr_rdt_screen_t;

void purr_rdt_screen_init(purr_rdt_screen_t *s);
/* Appends text: '\n' ends a row, '\r' is dropped, a row wraps at PURR_RDT_COLS, anything not printable ASCII is dropped ('\t' becomes one space). The oldest row falls off. */
void purr_rdt_screen_write(purr_rdt_screen_t *s, const char *text);
/* The row `back` rows above the last one (0 = the last), or "" past the history. */
const char *purr_rdt_screen_row(const purr_rdt_screen_t *s, int back);

/* ---------------------------------------------------------------- the local commands */

/* What a local command may ask the Mini about itself: key is "version", "uptime", "mem", "wifi", "ip", "host"; the answer goes in out (cap bytes), 0 if there is one, -1 if not. */
typedef int (*purr_rdt_info_fn)(void *ctx, const char *key, char *out, size_t cap);

#define PURR_RDT_L_NOT_LOCAL 0     /* not one of the local commands */
#define PURR_RDT_L_DONE      1     /* handled; the text for the screen is in out */
#define PURR_RDT_L_CLEAR     2     /* clear the screen */
#define PURR_RDT_L_CONNECT   3     /* open the remote shell on the paired host (the screen asks for the account and password) */
#define PURR_RDT_L_DISCONNECT 4    /* close it */
#define PURR_RDT_L_EXIT      5     /* leave the Terminal */

/* The whole local set: help clear version uptime mem wifi ip host connect disconnect exit. Nothing in it writes, restarts or changes anything; a line with extra words after the
 * command is refused ("usage"), so a typo never runs something else. The line is trimmed. A local command is always typed with a leading "!" while a remote shell is open
 * (everything else then goes to the host), and with or without it when none is. */
int purr_rdt_local(const char *line, int remote_open, purr_rdt_info_fn info, void *ctx, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
