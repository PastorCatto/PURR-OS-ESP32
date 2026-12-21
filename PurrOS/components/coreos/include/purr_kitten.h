/*
 * purr_kitten.h - the KittenOS recovery screens (plan1.md D26 "decisions"): the one with the control. Broken Kitty (purr_bk.h) is basic; this has reinstall
 * (keep my files), repair, choose a version, choose the source, Wi-Fi and dev server, a read-only SD card browser, the log, the security page, and wipe.
 * Same shape as purr_bk.h: a state machine over purr_tui widgets and a table of calls into the system, host-tested with a mock system. The Wi-Fi pages are
 * Broken Kitty's, run embedded (purr_bk_open_wifi).
 */
#ifndef PURR_KITTEN_H
#define PURR_KITTEN_H

#include <stddef.h>
#include <stdint.h>

#include "purr_bk.h"
#include "purr_tui.h"
#include "purr_tui_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_KT_MAX_VER 6
#define PURR_KT_MAX_DIR 12
#define PURR_KT_LOG_LINES 10

typedef enum { PURR_KT_SRC_NET = 0, PURR_KT_SRC_SD, PURR_KT_SRC_DEV } purr_kt_source_t;

typedef struct { char name[24]; int is_dir; unsigned kb; } purr_kt_dirent_t;

typedef enum {
    PURR_KT_JOB_REINSTALL_KEEP,         /* reinstall, the files stay */
    PURR_KT_JOB_REPAIR,                 /* repair the part that is broken */
    PURR_KT_JOB_WIPE,                   /* erase everything, then reinstall */
    PURR_KT_JOB_DEV_ON_WIPE,            /* weaken security (developer mode) after wiping */
    PURR_KT_JOB_DEV_ON_KEEP,            /* the same, keeping the data ("I understand") */
    PURR_KT_JOB_DEV_OFF                 /* restore full security */
} purr_kt_job_t;

typedef struct {
    const char *(*reason)(void *ctx);
    int (*gate_open)(void *ctx);                                  /* 1: the system is damaged or there are no accounts, so no password is asked for reinstall and wipe */
    int (*check_admin)(void *ctx, const char *user, const char *pass);   /* 0 when it is an administrator */
    int (*hardened)(void *ctx);                                   /* DEV_LOCKED: nothing on this device can weaken security */
    int (*dev_mode)(void *ctx);                                   /* developer mode is on */
    int (*get_source)(void *ctx);
    void (*set_source)(void *ctx, int source);                    /* a purr_kt_source_t; the dev server is only offered when dev_allowed */
    int (*dev_allowed)(void *ctx);
    int (*versions)(void *ctx, char (*out)[24], int max, int *current);
    void (*set_version)(void *ctx, int index);
    int (*sd_list)(void *ctx, const char *path, purr_kt_dirent_t *out, int max);   /* entries, or -1 when there is no card */
    int (*log_line)(void *ctx, int index, char *out, size_t cap);   /* line `index` counted from the newest; 1 if it exists */
    int (*job_start)(void *ctx, purr_kt_job_t kind);
    int (*job_poll)(void *ctx, purr_kt_job_t kind, char *msg, size_t cap, int *per_mille);   /* -1 running, 0 done, 1 failed */
    void (*reboot)(void *ctx);
} purr_kitten_ops_t;

typedef enum {
    PURR_KT_HOME, PURR_KT_CONFIRM, PURR_KT_GATE, PURR_KT_VERSION, PURR_KT_SOURCE, PURR_KT_NET, PURR_KT_SD, PURR_KT_LOG, PURR_KT_SECURITY,
    PURR_KT_WIPE, PURR_KT_RUN, PURR_KT_DONE, PURR_KT_ERROR
} purr_kt_screen_t;

typedef struct {
    const purr_kitten_ops_t *ops;
    void *ctx;
    const purr_bk_style_t *style;
    int cols, rows, small;
    purr_kt_screen_t screen;
    purr_tui_menu_t home, list;
    purr_tui_buttons_t btn;
    purr_tui_field_t user, pass, confirm;
    char user_buf[32], pass_buf[64], confirm_buf[16];
    int gate_field;                     /* 0 user, 1 password */
    purr_kt_screen_t after_gate;        /* where the administrator check leads */
    const char *home_item[10];
    char ver[PURR_KT_MAX_VER][24];
    const char *ver_item[PURR_KT_MAX_VER];
    int n_ver;
    int source;
    purr_kt_dirent_t dir[PURR_KT_MAX_DIR + 1];
    char dir_item[PURR_KT_MAX_DIR + 1][32];
    const char *dir_ptr[PURR_KT_MAX_DIR + 1];
    int n_dir;
    char path[64];
    int no_card;
    char log[PURR_KT_LOG_LINES][48];
    int log_top, log_n;
    purr_kt_job_t job;                  /* what is confirmed, or running */
    int job_running, per_mille, restarts;
    int keep_ok;                        /* the "I understand" switch (weaken, keeping the data) */
    char msg[64], title[24], note[48];
    int reboot_wait_ms;
    purr_bk_t net;                      /* the embedded Wi-Fi pages */
} purr_kitten_t;

/* net_ops / net_ctx: Broken Kitty's system calls, for the embedded Wi-Fi pages. */
void purr_kitten_init(purr_kitten_t *kt, const purr_kitten_ops_t *ops, void *ctx, const purr_bk_ops_t *net_ops, void *net_ctx, const purr_bk_style_t *style,
                      int cols, int rows, int small);
void purr_kitten_event(purr_kitten_t *kt, const purr_tui_event_t *ev);
void purr_kitten_tick(purr_kitten_t *kt, uint32_t dt_ms);
void purr_kitten_draw(const purr_kitten_t *kt, purr_tui_t *t);

#ifdef __cplusplus
}
#endif

#endif /* PURR_KITTEN_H */
