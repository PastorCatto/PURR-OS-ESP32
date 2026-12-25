/*
 * purr_catrt.h - the device side of the app runtime (plan6.md): runs the manager in
 * components/coreos/src/purr_runtime.c on FreeRTOS.
 *
 * Every running app gets its own task and event queue; every manager call is serialized on one
 * manager task, so purr_runtime.c stays single-threaded and needs no locks. The manager waits for
 * an app's callback to return (with a timeout) and an app never waits for the manager: an app's
 * calls into the manager (close_self, request_focus, event emit) are posted and return at once.
 *
 * The platform (loading a signed .cat, the filesystem, the console) is handed in by commands.c,
 * which owns those statics.
 */
#ifndef PURR_CATRT_H
#define PURR_CATRT_H

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "purr_app_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the loader learned from a loaded app's package, for the permission gate (purr_catrt_power.c): who signed it and what it declares. */
typedef struct {
    uint8_t signer_role;        /* PURR_ROLE_* of the key whose signature verified it; PURR_ROLE_NONE when it came in another way (developer mode, or vouched by a repository) */
    uint8_t declares;           /* it carries a permission declaration (PURR_IMGF_APP_PERMS); older packages do not */
    uint32_t declared;          /* bit p: it may ask for permission p (0 for a declaration that does not check out) */
} purr_catrt_pkg_t;

typedef struct {
    /* Find, verify and load an app by name. On success *table is the app's v1 or v2 table and
     * *handle is an opaque value for unload. Returns 0; PURR_RT_HOST_UNTRUSTED (-2) if the image is
     * unsigned, altered, or signed by a key that may not sign apps (such an app never runs, in
     * any secure mode); any other negative value if it cannot be found. */
    int  (*load)(const char *name, const purr_app_table_t **table, void **handle);
    void (*unload)(void *handle);
    /* Saved state, kept per app name. load_state returns the length, 0 for none, < 0 on error. */
    int  (*save_state)(const char *name, const void *buf, uint32_t len);
    int  (*load_state)(const char *name, void *buf, uint32_t cap);
    /* Output of the app that has console focus (the terminal). */
    void (*console_write)(const char *buf, size_t len);
    /* Whole-file read for /etc/apps.conf: returns the length (NUL-terminated), or < 0. */
    int  (*read_file)(const char *path, char *buf, size_t cap);
    /* Whole-file write, creating parent directories; used to plant defaults and test apps. */
    int  (*write_file)(const char *path, const void *buf, size_t len);
    /* 1 if the file is there (whether or not it reads), 0 if not. Lets the runtime tell "first boot, no config yet" from "the config is there and did not read": the second must
     * never be answered by overwriting it with the default. NULL: the old behaviour (a failed read counts as missing). */
    int  (*file_exists)(const char *path);
    /* The memory of a loaded app's image, as the data view (code and variables, read and write) and the code view (the mapped executable alias of the code pages, read only),
     * for the pointer rule (purr_userptr.h). NULL: no image ranges, so the app's pointers are checked against its stack only and a catcall that takes a buffer refuses an
     * app's own globals: always set it. */
    int  (*image)(void *handle, void **data, size_t *data_len, void **code, size_t *code_len);
    /* The package of a loaded app. NULL or non-zero: taken as signed by nobody and without a declaration (never privileged; it asks for everything). */
    int  (*package)(void *handle, purr_catrt_pkg_t *out);
} purr_catrt_platform_t;

/* The pointer rule for catcalls (plan1.md D12): 1 when [p, p+len) is memory the calling app owns (its image, its task stack) with the access asked for; 1 also when the caller is
 * not an app task (the kernel calling its own table). A catcall that takes a buffer from an app asks this before it touches the buffer. purr_catrt_str_ok: a NUL-terminated string
 * of at most max bytes (the NUL included) inside the app's memory. A refusal is counted and logged once per app. */
int purr_catrt_ptr_ok(const void *p, size_t len, int write);
/* Adds a read and write range to the calling app's table (purr_catrt_ptr_ok): 0, or -1 when not an app or the table is full. */
int purr_catrt_grant(const void *p, size_t len);
int purr_catrt_str_ok(const char *s, size_t max);

/* Starts the manager task and loads /etc/apps.conf (planting a default one the first time), then
 * opens its exec-once apps. Safe to call once, after the filesystem is mounted. */
esp_err_t purr_catrt_start(const purr_catrt_platform_t *platform);

/* Tells the runtime a user has signed in. The apps listed as `exec-once` in /etc/apps.conf start now
 * (the first time this is called after boot), not at boot: they are user apps, they live in the
 * user's own folder, and nobody was there to run them for. The ones listed as `exec-boot`, the
 * system needs with nobody logged in, are already running. Safe from any task; returns at once. */
void purr_catrt_user_logged_in(void);

/* The control surface, callable from any task (the shell, a UI, an app's ctl catcall). Each is a
 * synchronous request to the manager task. Return 0 or a negative error; the reply text is in out. */
int purr_catrt_dispatch(const char *line, char *out, size_t cap);
int purr_catrt_query(const char *line, char *out, size_t cap);
int purr_catrt_key(unsigned mods, const char *key);
/* Re-reads /etc/apps.conf. The number of bad lines is returned (0 = clean) and described in err. */
int purr_catrt_reload(char *err, size_t errcap);

/* The event stream, for `purrctl events` and for a UI. A reader keeps its own cursor (start it at
 * purr_catrt_event_cursor()) and calls next() until it returns 0. Events a slow reader missed are
 * skipped, not queued without bound. */
uint32_t purr_catrt_event_cursor(void);
int purr_catrt_event_next(uint32_t *cursor, char *line, size_t cap);

/* ------------------------------------------------------------------ catcalls provided elsewhere
 * `ui` needs the display, `storage` the filesystem: each is a table another file hands the runtime, so this
 * file stays free of both. An app can ask only for what is registered (and `ui` only if its kind is ui). */
typedef void (*purr_catrt_ui_lifecycle_fn)(int slot, const char *app, int rt_event);   /* PURR_RT_EV_* */
void purr_catrt_set_ui(const void *table, purr_catrt_ui_lifecycle_fn lifecycle);
/* release(slot) runs when an app is unloaded, to close what it left open. */
void purr_catrt_set_storage(const void *table, void (*release)(int slot));

/* For those tables: who is calling (the app's slot 0..PURR_RT_MAX_APPS-1, and its name), or -1 when the
 * calling task is not an app. */
int purr_catrt_caller(char *name, size_t cap);
int purr_catrt_caller_kind(void);                  /* the calling app's PURR_APP_KIND_*, or -1 */
/* 1 when the calling task is an app's, even one that is being closed (which purr_catrt_caller no longer names). */
int purr_catrt_on_app_task(void);
/* Queues a PURR_APPEV_UI event on an app's own task. Never blocks; safe from the UI task. */
int purr_catrt_post_ui(int slot, int handle, const char *what);
/* The app's own close request (what app->close_self does), for the shell's back arrow. */
void purr_catrt_close_slot(int slot);


/* What the power and permission code needs to know about a running app (plan10.md). slot is the same number
 * purr_catrt_caller returns. Returns 0, or -1 if no app is in that slot. */
typedef struct {
    char name[32];
    int foreground;             /* has the front of the screen now */
    int privileged;             /* only a system-signed app that says so */
    int background_ok;          /* may keep running when it leaves the front (a daemon, or a rule says so) */
    int kind;                   /* PURR_APP_KIND_* */
    int declares;               /* its package says what it may ask for ... */
    uint32_t declared;          /* ... bit p = permission p (purr_perm.h) */
} purr_catrt_slot_info_t;
int purr_catrt_slot_info(int slot, purr_catrt_slot_info_t *out);
int purr_catrt_slot_of(const char *name);                      /* -1 if it is not running */

/* Apps that serve views (ABI v3, purr_app_abi.h): the shell asks a running one for data and tells it what the user did. Each call runs on the app's own task and waits for it (about 3 s at most).
 * -1 / negative when the app is not running, is below v3, does not serve that view, or does not answer. */
int purr_catrt_serves_views(const char *app);                  /* 1 for a running v3 app */
int purr_catrt_view_count(const char *app, const char *view, const char *args);
int purr_catrt_view_row(const char *app, const char *view, const char *args, int index, char *out, size_t cap);
int purr_catrt_view_action(const char *app, const char *action, const char *args, char *out, size_t cap);
/* The compiled UI description of an app for a profile ("ipod"), or its "default" when it has none of that name; NULL when it has no description at all. Valid while the app is loaded. */
/* A picture a record names (RGB565, at most cap_px pixels): 0 and the size, or negative. */
int purr_catrt_view_image(const char *app, const char *id, uint16_t *px, uint32_t cap_px, int *w, int *h);
/* A counter that moves whenever the running app says a view changed (0 for an app that is not running): a remote painter polls it. */
uint32_t purr_catrt_view_gen(const char *app);
const uint8_t *purr_catrt_ui_desc(const char *app, const char *profile, uint32_t *len);
/* The shell is told when an app's view changed (the app called env->view_changed); one listener. Called on the app's task: it must only post to the UI. */
void purr_catrt_set_view_listener(void (*fn)(const char *app, const char *view));

/* What is running, for the task manager: every resident app that is not closing. A service (a daemon with no screen) is listed with service = 1. */
typedef struct {
    int slot;
    int id;
    char name[32];
    uint8_t kind;               /* PURR_APP_KIND_* */
    uint8_t foreground;
    uint8_t frozen;             /* its task is stopped (it left the screen) */
    uint8_t service;            /* no screen: it stays in the background */
    uint32_t memory;            /* bytes of main memory (PSRAM) its code and data hold; its task stack is internal RAM on top */
} purr_catrt_task_t;
int purr_catrt_tasks(purr_catrt_task_t *out, int max);          /* how many were written */
void purr_catrt_home(void);                                     /* the app in front steps back to the start screen without closing; returns at once */
void purr_catrt_focus_slot(int slot);                           /* brings it to the front; returns at once (the switch happens on the manager's task) */
void purr_catrt_away(int slot, int on);                         /* its screen is shown on another display (purr_ui_move.c); returns at once */
/* Queues an event to an app's own task, never blocking. type is PURR_APPEV_*. */
int purr_catrt_post_event(int slot, int type, int arg, const char *name);
/* The power code registers to hear when an app stops and when it leaves the front. */
void purr_catrt_set_files(const void *table);
void purr_catrt_set_messaging(const void *table);       /* purr_catrt_msg.c */
void purr_catrt_set_contacts(const void *table);
void purr_catrt_set_devices(const void *table);
void purr_catrt_set_net(const void *table, void (*release)(int slot));     /* purr_catrt_net.c */
void purr_catrt_set_location(const void *table);                            /* purr_catrt_location.c */
void purr_catrt_set_store(const void *table);
void purr_catrt_set_power(const void *table, void (*stopped)(int slot, const char *name), void (*paused)(int slot));
/* Called when the runtime freezes an app's task (it left the screen and may not run in the background): drop its locks and alarms. */
void purr_catrt_set_power_frozen(void (*frozen)(int slot));
/* The `game` catcall (purr_catrt_game.c): its table, and a hook called with PURR_RT_EV_RESUME / PAUSE / DESTROY for an app of kind game. */
void purr_catrt_set_media(const void *table);           /* purr_catrt_media.c */
void purr_catrt_set_audio(const void *table);           /* purr_catrt_audio.c */
void purr_catrt_set_mic(const void *table);             /* purr_catrt_audio.c */
void purr_catrt_set_radio(const void *table);           /* purr_catrt_radio.c */
void purr_catrt_set_settings(const void *table);        /* purr_catrt_settings.c */
void purr_catrt_set_link(const void *table);            /* purr_catrt_link.c */
void purr_catrt_set_game(const void *table, void (*lifecycle)(int slot, int ev), void (*sync)(int want));

/* A short line for the user when the runtime closed an app to make room ("Closed Notes to free memory") or refused a service. The shell
 * polls this from its UI timer, so the runtime's own task never waits on the UI. 1 = a line was copied out. */
int purr_catrt_take_notice(char *buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* PURR_CATRT_H */
