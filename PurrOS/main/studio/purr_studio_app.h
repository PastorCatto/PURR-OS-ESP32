/*
 * purr_studio_app.h - what PURR Studio knows and does: the helper's state, its job output, and the build flows (a system: build each part, then sign and
 * publish it; an app: build, sign, publish). Portable C over purr_studio_wire.h, so it is tested on a computer against the real helper.
 *
 * Every call is made with the caller's one lock held: the UI and the network task share this.
 */
#ifndef PURR_STUDIO_APP_H
#define PURR_STUDIO_APP_H

#include "purr_studio_wire.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_ST_BOARDS 12
#define PURR_ST_APPS   48
#define PURR_ST_KEYS   6
#define PURR_ST_LINES  64               /* kept output lines, newest last */
#define PURR_ST_LINE   72
#define PURR_ST_PASS   97

/* The parts of a system, in the order they are built and published (Studio/SPEC.md, "Actions"). Kernel, Broken Kitty (the loader) and KittenOS are the three
 * firmware images; the bootloader is built but never published. */
enum { PURR_ST_KERNEL, PURR_ST_LOADER, PURR_ST_KITTENOS, PURR_ST_DRIVERS, PURR_ST_BOOTMENU, PURR_ST_BOOTLOADER, PURR_ST_PARTS };
/* Which keys a choice of parts needs: these are signed with the boot key to be published ... */
#define PURR_ST_BOOT_PARTS (1u << PURR_ST_KERNEL | 1u << PURR_ST_LOADER | 1u << PURR_ST_KITTENOS | 1u << PURR_ST_BOOTMENU)
/* ... and building these signs what they carry with the developer key (a kernel's pairing, radio and Meshtastic files). */
#define PURR_ST_DEV_PARTS  (1u << PURR_ST_KERNEL | 1u << PURR_ST_DRIVERS)

typedef struct {
    char name[24];
    int id;                             /* -1: the system does not trust it */
    char role[12];                      /* "boot", "developer", ... */
} purr_st_key_t;

typedef struct {
    int ready;                          /* the helper answered (WELCOME) */
    int have_status;
    char host[16];                      /* "linux" */
    char computer[24];                  /* the computer's name */
    char branch[40], commit[16];
    int changed, ahead, behind;         /* ahead and behind -1: the branch follows nothing */
    char boards[PURR_ST_BOARDS][24];
    int n_boards;
    char apps[PURR_ST_APPS][24];
    int n_apps;
    purr_st_key_t keys[PURR_ST_KEYS];
    int n_keys;
    char keys_dir[40];                  /* the keys folder's name, to show which file a passphrase opens */
    char lines[PURR_ST_LINES][PURR_ST_LINE];
    int first, count;                   /* the ring of output lines */
    int prog_done, prog_total;          /* from the build's [n/m]; 0 of 0 when unknown */
    char pulled[64];                    /* what the last source pull said */
    char error[160];                    /* the last problem to show */
    unsigned rev;                       /* changes on every change */
} purr_st_view_t;

enum { PURR_ST_FLOW_NONE, PURR_ST_FLOW_SYSTEM, PURR_ST_FLOW_APP, PURR_ST_FLOW_PULL };
enum { PURR_ST_IDLE, PURR_ST_BUILDING, PURR_ST_SIGNING, PURR_ST_PUBLISHING, PURR_ST_PULLING, PURR_ST_DONE_OK, PURR_ST_DONE_FAILED, PURR_ST_DONE_CANCELLED };

typedef struct {
    int kind, phase;
    char board[24], version[16], app[24], key[24], dev_key[24];
    int key_id, dev_key_id;             /* key: the boot key (a system) or the developer key (an app); dev_key: a system's developer key */
    unsigned parts;                     /* bit n: part n is built */
    int part;                           /* the one being built or published */
    int artifact[PURR_ST_PARTS];
    long size[PURR_ST_PARTS];
    int req, job;                       /* the request and the job waited for */
    char pass[PURR_ST_PASS];            /* key's passphrase: wiped as soon as the last signature is asked for, and on any end */
    char dev_pass[PURR_ST_PASS];        /* dev_key's: wiped as soon as the last build that needs it is asked for, and on any end */
    char title[64];                     /* "Kernel for T-Deck Plus, 1.3.0" */
    char outcome[128];                  /* what the Done screen says under the title */
} purr_st_flow_t;

typedef struct {
    purr_st_wire_t wire;
    purr_st_view_t view;
    purr_st_flow_t flow;
    int next_id;
    int status_req;
    uint32_t pinged_ms, heard_ms;
} purr_st_app_t;

void purr_st_app_init(purr_st_app_t *a, const purr_st_io_t *io, uint8_t *in, size_t in_cap);
int purr_st_app_connected(purr_st_app_t *a, uint32_t now_ms);                    /* a new secure stream: says hello. 0, or -1 */
void purr_st_app_dropped(purr_st_app_t *a, const char *why);                       /* the stream is gone: a running flow has failed */
int purr_st_app_feed(purr_st_app_t *a, const uint8_t *data, size_t n, uint32_t now_ms);    /* 0, or -1: end the stream */
int purr_st_app_tick(purr_st_app_t *a, uint32_t now_ms);                          /* pings; -1 when the helper has gone quiet */

int purr_st_app_status(purr_st_app_t *a);                                          /* asks again. 0, or -1 */
int purr_st_app_pull(purr_st_app_t *a);                                            /* 0, or -1 with view.error */
/* pass is the boot key's (needed when parts meet PURR_ST_BOOT_PARTS), dev_pass the developer key's (PURR_ST_DEV_PARTS); one that is not needed may be NULL. */
int purr_st_app_build_system(purr_st_app_t *a, const char *board, unsigned parts, const char *version, const char *pass, const char *dev_pass);
int purr_st_app_build_app(purr_st_app_t *a, const char *app, const char *pass);
int purr_st_app_cancel(purr_st_app_t *a);
int purr_st_app_busy(const purr_st_app_t *a);                                      /* a flow is under way */

const purr_st_key_t *purr_st_app_key(const purr_st_app_t *a, const char *role);    /* the folder's trusted key of a role, or NULL */
const char *purr_st_line(const purr_st_view_t *v, int i);                          /* output line i of view.count, oldest first */
const char *purr_st_board_name(const char *id);                                    /* "tdeck_plus" -> "T-Deck Plus" */
const char *purr_st_part_name(int part);                                           /* "Kernel", ..., "Drivers and system modules" */

#ifdef __cplusplus
}
#endif

#endif
