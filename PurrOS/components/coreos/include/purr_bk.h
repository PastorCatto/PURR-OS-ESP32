/*
 * purr_bk.h - the Broken Kitty screens (the recovery loader's text UI, plan1.md D26 "decisions").
 *
 * Broken Kitty is basic: why you are here, restore over Wi-Fi (or the wired network), restore from the SD card, harden the device (loader only), start
 * KittenOS, reboot. KittenOS has the control (purr_kitten.h). This file is a state machine over purr_tui widgets and a small table of calls into the system
 * (purr_bk_ops_t), so it runs the same on the device and in a host test with a mock system. Slow work is a job: started, then polled from purr_bk_tick(),
 * never blocking. No heap, no LVGL, no display: purr_bk_draw() paints a purr_tui grid and the caller flushes it (purr_tui_panel.h).
 */
#ifndef PURR_BK_H
#define PURR_BK_H

#include <stddef.h>
#include <stdint.h>

#include "purr_tui.h"
#include "purr_tui_ui.h"
#include "purr_channel.h"      /* PURR_PICK_*, what installing a version needs */

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_BK_MAX_AP 8
#define PURR_BK_MAX_IMG 4
#define PURR_BK_MAX_SRV 4
#define PURR_BK_MAX_VER 8          /* a dev server, the three channels and the legacy releases */

typedef struct { char ssid[33]; int rssi; int secure; } purr_bk_ap_t;
typedef struct { char name[16]; char version[12]; } purr_bk_img_t;
/* A version on offer: a channel or a dev server ("Stable", its version, empty = nothing published there), or a legacy release (legacy = 1). */
typedef struct { char name[12]; char version[12]; uint8_t legacy; } purr_bk_ver_t;
typedef struct { char name[24]; char base[40]; } purr_bk_server_t;      /* a dev server found on the network: its name and where it listens */

typedef struct {
    int found;                          /* a card with a /purr-recovery folder */
    int card_mb;
    int n;
    purr_bk_img_t img[PURR_BK_MAX_IMG];
    int all_signed;                     /* every image verifies against the boot key */
} purr_bk_sd_t;

typedef enum {
    PURR_BK_LOCK_NONE = 0,              /* no lock block found */
    PURR_BK_LOCK_FOUND,                 /* a lock block that PURR signed (the check ran: the signature and the never-weaken rule) */
    PURR_BK_LOCK_ALREADY                /* the device is hardened already */
} purr_bk_lock_t;

typedef enum {
    PURR_BK_JOB_SCAN,                   /* list the Wi-Fi networks */
    PURR_BK_JOB_CONNECT,                /* a = ssid, b = password (empty for an open network) */
    PURR_BK_JOB_RESTORE_NET,            /* restore from the release channel (or the dev server) over the network */
    PURR_BK_JOB_RESTORE_SD,             /* restore from the SD card */
    PURR_BK_JOB_LOCK_FETCH,             /* fetch the lock block over the network (the glue connects with the remembered network first) */
    PURR_BK_JOB_HARDEN,                 /* write the checked lock block */
    PURR_BK_JOB_DEVSCAN,                /* listen for dev servers on the network */
    PURR_BK_JOB_VERSIONS                /* find what each channel and legacy release holds */
} purr_bk_job_t;

typedef struct {
    const char *(*reason)(void *ctx);                           /* "Boot failed 3 times: watchdog", or NULL */
    int (*wired)(void *ctx);                                    /* 1 on a wired network: no Wi-Fi pages */
    void (*sd_status)(void *ctx, purr_bk_sd_t *out);
    purr_bk_lock_t (*lock_status)(void *ctx);
    int (*scan_results)(void *ctx, purr_bk_ap_t *out, int max);
    int (*job_start)(void *ctx, purr_bk_job_t kind, const char *a, const char *b);                 /* 0 = started */
    int (*job_poll)(void *ctx, purr_bk_job_t kind, char *msg, size_t cap, int *per_mille);          /* -1 running, 0 done, 1 failed (msg says why) */
    void (*start_kitten)(void *ctx);
    void (*reboot)(void *ctx);
    /* The dev server page (developer mode with the dev-recovery flag only). A NULL call means "no dev server". */
    int (*dev_allowed)(void *ctx);                              /* 1: offer "Use a dev server" */
    int (*server_results)(void *ctx, purr_bk_server_t *out, int max);   /* after a DEVSCAN job */
    int (*use_server)(void *ctx, int idx);                      /* remember result idx as the restore source; 0 = ok */
    /* 1 when the system did not pass its security check (the home page then offers Weaken security, if relax allows). NULL = never. */
    int (*check_failed)(void *ctx);
    /* Weaken security (turn developer mode on, which lowers enforce to warn). relax(ctx, 0): 1 if this device may be weakened (not hardened). relax(ctx, 1): do it,
     * 0 = done, -2 = the device is hardened, other = could not write. NULL = the option is not offered. */
    int (*relax)(void *ctx, int do_it);
    /* The version picker (after the network is up). A NULL version_results or pick_version = no picker: restore the usual source at once. */
    int (*version_results)(void *ctx, purr_bk_ver_t *out, int max);    /* after a VERSIONS job: channels first, then legacy releases */
    int (*pick_version)(void *ctx, int idx);        /* PURR_PICK_* for result idx; on OK and OLDER it is the restore source from now on */
    const char *(*installed_version)(void *ctx);    /* "1.3.0", or NULL when unknown */
} purr_bk_ops_t;

typedef enum {
    PURR_BK_HOME, PURR_BK_SCANNING, PURR_BK_WIFI, PURR_BK_PASSWORD, PURR_BK_SD, PURR_BK_HARDEN, PURR_BK_RUN, PURR_BK_DONE, PURR_BK_ERROR, PURR_BK_SERVERS, PURR_BK_WEAKEN, PURR_BK_VERSIONS, PURR_BK_LEGACY, PURR_BK_OLDER
} purr_bk_screen_t;

/* The attributes the screens use (themes give the colours; see purr_tui.h for PURR_TUI_ATTR). */
typedef struct {
    uint8_t desk, bar, dlg, dlg_title, hot, warn, key, keyhot;
} purr_bk_style_t;

extern const purr_bk_style_t purr_bk_style_dos;
extern const purr_bk_style_t purr_bk_style_phosphor;
extern const purr_bk_style_t purr_bk_style_paper;

typedef struct {
    const purr_bk_ops_t *ops;
    void *ctx;
    const purr_bk_style_t *style;
    const char *app_title;              /* the bar's title: "Broken Kitty", or KittenOS's own when it runs the Wi-Fi pages */
    int cols, rows;                     /* the grid it draws on */
    int small;                          /* the 25 x 25 e-paper layout: shorter labels, two-row items */
    purr_bk_screen_t screen, back;      /* back: where Back goes from the pages below the home screen */
    purr_tui_menu_t home, wifi, srv;
    purr_tui_buttons_t btn;
    purr_tui_field_t pass, confirm;
    char pass_buf[64], confirm_buf[16];
    purr_bk_ap_t ap[PURR_BK_MAX_AP];
    int n_ap, chosen;
    char label[PURR_BK_MAX_AP][40];     /* the Wi-Fi list rows */
    const char *item[PURR_BK_MAX_AP];
    const char *home_item[6];
    int home_id[6];                     /* which action each home row is (HOME_* in purr_bk.c) */
    int n_home;
    purr_bk_server_t server[PURR_BK_MAX_SRV];
    int n_srv;
    char srv_label[PURR_BK_MAX_SRV][40];
    const char *srv_item[PURR_BK_MAX_SRV];
    int dev_net;                        /* the connect was for the dev server scan */
    purr_bk_ver_t ver[PURR_BK_MAX_VER];
    int n_ver;
    purr_tui_menu_t vm, lm;             /* the version list and the legacy list */
    char ver_label[PURR_BK_MAX_VER + 2][40], legacy_label[PURR_BK_MAX_VER + 1][24];
    const char *ver_item[PURR_BK_MAX_VER + 2], *legacy_item[PURR_BK_MAX_VER + 1];
    int ver_map[PURR_BK_MAX_VER + 2], legacy_map[PURR_BK_MAX_VER + 1];    /* the result each row is; -1 legacy list, -2 back */
    int pick, pick_code;                /* the version being confirmed, and what it needs (PURR_PICK_*) */
    purr_bk_screen_t older_from;        /* where Cancel on the older-version page goes */
    char older_install[20];
    const char *older_btn[2];
    int hfocus;                         /* the harden page: 0 the confirmation field, 1 the buttons */
    char note[48];                      /* a one-line hint on the current page */
    purr_bk_sd_t sd;
    purr_bk_lock_t lock;
    purr_bk_job_t job;                  /* the running job, while screen is SCANNING or RUN */
    int job_running;
    int per_mille;
    char msg[64];                       /* what the job reports, or why it failed */
    char title[24];                     /* the RUN page's heading */
    int after_connect;                  /* a CONNECT job finishes into the restore (or the lock fetch) */
    int lock_net;                       /* the connect was for the lock fetch, not the restore */
    int result_restart;                 /* DONE: a restore finished, so the device restarts */
    int embedded;                       /* KittenOS runs the Wi-Fi pages: a finished connection is the end (no restore), and leaving sets `exited` */
    int exited;
    int reboot_wait_ms;
} purr_bk_t;

/* The system asked for this reinstall (an update or a reset): no menu, restore over the saved network and restart. A failure ends on the
 * error page, then the menu. Call right after purr_bk_init. */
void purr_bk_auto(purr_bk_t *bk);
void purr_bk_init(purr_bk_t *bk, const purr_bk_ops_t *ops, void *ctx, const purr_bk_style_t *style, int cols, int rows, int small);
/* KittenOS's "Wi-Fi and dev server": scan, pick, password, connect, then `exited` is set (also on Esc). */
void purr_bk_open_wifi(purr_bk_t *bk);
void purr_bk_event(purr_bk_t *bk, const purr_tui_event_t *ev);
void purr_bk_tick(purr_bk_t *bk, uint32_t dt_ms);               /* polls the running job */
void purr_bk_draw(const purr_bk_t *bk, purr_tui_t *t);

#ifdef __cplusplus
}
#endif

#endif /* PURR_BK_H */
