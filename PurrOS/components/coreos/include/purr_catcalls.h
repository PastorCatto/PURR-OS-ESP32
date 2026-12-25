/*
 * purr_catcalls.h - the catcalls an app can ask for through env->catcall_get() (plan6.md,
 * AppRuntime/SPEC.md section 8, Catcalls/SPEC.md). Included by both sides: the runtime that
 * implements them, and an app's own compile.
 *
 * Each catcall is a table whose first field is its own version. An app asks for a name and a
 * minimum version and gets the table or NULL; functions an older table lacks are simply not
 * there, so an app checks the version it was handed before touching a field added later.
 * Every call is made on the calling app's own task, and everything an app creates through a
 * catcall (a timer, an open file, a subscription) is owned by that app and released when it
 * stops (AppRuntime/SPEC.md section 9).
 *
 * Catcall names, for catcall_get: "console", "app", "sched", "storage", "system", "event", "ctl", "ui", "power", "files", "devices", "store", "media", "radio".
 */
#ifndef PURR_CATCALLS_H
#define PURR_CATCALLS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ console */
typedef struct {
    uint32_t version;                                   /* 1 */
    /* Write bytes to the app's console: the terminal while it has console focus, the system log
     * (prefixed with the app's id and name) while it does not. */
    void (*write)(const char *buf, size_t len);
    void (*print)(const char *s);
    /* Read one line from the console, waiting up to timeout_ms (-1 forever). Only the app with
     * console focus receives input; any other gets 0 bytes. Returns the length, 0 if none. */
    int  (*read_line)(char *buf, size_t cap, int timeout_ms);
} purr_cc_console_t;

/* ---------------------------------------------------------------------- app */
typedef struct {
    int      id;                  /* the instance id, as in `purrctl apps` */
    char     name[32];
    uint8_t  state;               /* purr_rt_state_t */
    uint8_t  kind;                /* 0 command-line, 1 daemon, 2 ui */
    uint8_t  flags;               /* PURR_APP_F_* (purr_runtime.h) */
    uint8_t  privileged;
    uint32_t memory;              /* bytes the instance holds */
    uint32_t uptime_ms;
} purr_app_info_t;

typedef struct {
    uint32_t version;                                   /* 1 */
    int  (*info)(purr_app_info_t *out);
    /* Ask to be closed. on_destroy runs with PURR_APP_DESTROY_USER. */
    void (*close_self)(void);
    /* Ask for the foreground. The manager may refuse (a `nofocus` rule, or a daemon). */
    int  (*request_focus)(void);
    /* Post a bus event to this app's own queue (a way to defer work out of a callback). */
    int  (*post_self)(const char *name, const char *data);
    /* Version 2 (ask for it with catcall_get("app", 2)): step back to the start screen without closing, as the home key does. A background app keeps running. */
    void (*go_home)(void);
} purr_cc_app_t;

/* -------------------------------------------------------------------- sched */
typedef struct {
    uint32_t version;                                   /* 1 */
    uint32_t (*uptime_ms)(void);
    void     (*sleep_ms)(uint32_t ms);                  /* never call this inside a callback for long */
    /* A timer owned by the app; it fires as a PURR_APPEV_TIMER event with arg = the id returned.
     * repeat != 0 re-arms it. Returns the timer id (>0) or <0 if the app has no timers left. */
    int      (*timer_start)(uint32_t ms, int repeat);
    void     (*timer_cancel)(int id);
} purr_cc_sched_t;

/* ------------------------------------------------------------------ storage */
#define PURR_CC_O_READ   1
#define PURR_CC_O_WRITE  2
#define PURR_CC_O_CREATE 4
#define PURR_CC_O_TRUNC  8
#define PURR_CC_O_APPEND 16

typedef struct {
    uint32_t version;                                   /* 1 */
    /* All paths are relative to the app's own data folder; ".." and absolute paths are refused. */
    int  (*open)(const char *path, int flags);          /* a handle >= 0, or < 0 */
    int  (*read)(int h, void *buf, size_t len);
    int  (*write)(int h, const void *buf, size_t len);
    int  (*seek)(int h, long offset, int whence);
    int  (*close)(int h);
    int  (*mkdir)(const char *path);
    int  (*remove)(const char *path);
    int  (*stat)(const char *path, uint32_t *size, int *is_dir);
    /* Calls cb(name, is_dir, size, ctx) for each entry. */
    int  (*list)(const char *path,
                 void (*cb)(const char *name, int is_dir, uint32_t size, void *ctx), void *ctx);
} purr_cc_storage_t;

/* ------------------------------------------------------------------- system */
/* The time of day in the device's time zone (Settings > Date and time), broken down. */
typedef struct {
    int year;                                           /* 2026 */
    int mon;                                            /* 1 to 12 */
    int mday;                                           /* 1 to 31 */
    int hour, min, sec;
    int wday;                                           /* 0 = Sunday */
} purr_cc_tm_t;

typedef struct {
    uint32_t version;                                   /* 2 (1 had no local_time; ask for it with catcall_get("system", 2)) */
    uint32_t (*uptime_ms)(void);
    uint32_t (*free_heap)(void);
    uint32_t (*largest_free_block)(void);
    int      (*battery_percent)(void);                  /* -1 if the board has no gauge */
    int64_t  (*unix_time)(void);                        /* seconds, or 0 if the clock is unset */
    /* Version 2. Fills `out` with the local time and returns 0, or < 0 if the clock has not been set. */
    int      (*local_time)(purr_cc_tm_t *out);
} purr_cc_system_t;

/* -------------------------------------------------------------------- event */
/* The bus behind `purrctl events`. Events are `name>>data` lines. */
typedef struct {
    uint32_t version;                                   /* 1 */
    /* Publish an event. The name is namespaced for you: "custom.<yourname>.<name>". */
    int  (*emit)(const char *name, const char *data);
    /* Receive events whose full name starts with prefix, as PURR_APPEV_USER events. Up to four
     * subscriptions per app. */
    int  (*subscribe)(const char *prefix);
    void (*unsubscribe)(const char *prefix);
} purr_cc_event_t;

/* ---------------------------------------------------------------------- ctl */
/* Control of the app system itself: the dispatchers and queries of `purrctl`. Privileged apps
 * only (it is how a launcher or a task manager is written). */
typedef struct {
    uint32_t version;                                   /* 1 */
    /* Run a dispatcher line, e.g. "focus notes". The reply (or error text) goes to out.
     * Returns 0 on success, <0 on failure. */
    int  (*dispatch)(const char *line, char *out, size_t cap);
    /* Run a query, e.g. "apps -j". */
    int  (*query)(const char *line, char *out, size_t cap);
} purr_cc_ctl_t;

/* ----------------------------------------------------------------------- ui */
/* The window an app draws in. The OS owns every widget; the app holds small integer handles (> 0), never
 * pointers, and everything it makes is deleted when it stops. Colours and fonts come only from the system
 * theme (accent, light or dark, transparency), so an app looks like the rest of the OS without styling code.
 * Taps and typing come back as PURR_APPEV_UI events on the app's own task. Only an app whose kind is "ui"
 * is granted this catcall. */
#define PURR_UI_ROLE_TEXT   0     /* normal text */
#define PURR_UI_ROLE_DIM    1     /* secondary text */
#define PURR_UI_ROLE_TITLE  2     /* a heading in the accent colour */
#define PURR_UI_ROLE_ACCENT 3     /* emphasis in the accent colour */
/* Version 3 (OS 1.0.23) roles; an older OS draws them as PURR_UI_ROLE_TEXT. */
#define PURR_UI_ROLE_BIG    4     /* 40 pt digits and headings: a clock, a calculator's result */
#define PURR_UI_ROLE_MEDIUM 5     /* 28 pt */
#define PURR_UI_ROLE_MONO   6     /* an 8 x 16 monospace face, for a terminal */

/* The header's action button (win_action), by name of the symbol: */
#define PURR_UI_ACT_NONE    0
#define PURR_UI_ACT_PLUS    1
#define PURR_UI_ACT_TRASH   2
#define PURR_UI_ACT_CHECK   3

#define PURR_CC_UI_MAX_WIDGETS 48    /* per app */
#define PURR_CC_UI_MAX_TEXT    2048  /* bytes in one text area */

typedef struct {
    uint32_t version;                                   /* 1 (the table says 4 now; the version you ask for with catcall_get is the newest field you use) */
    /* The window header: a title, and one optional action button on the right (PURR_UI_ACT_*). */
    void (*win_title)(const char *title);
    void (*win_action)(int action);
    /* Who handles the back arrow: 0 (the default) closes the app; 1 sends the app a "back" event and leaves
     * it to the app (it calls app->close_self when there is nothing left to go back to). */
    void (*win_back)(int app_handles);
    /* Deletes every widget the app has made. The window stays. */
    void (*clear)(void);
    /* Each creates a widget at the end of the window's column and returns its handle, or < 0 (too many
     * widgets, out of memory, no window). */
    int  (*label)(const char *text, int role);          /* PURR_UI_ROLE_* */
    int  (*button)(const char *text);                   /* "click" */
    int  (*row)(const char *title, const char *sub);    /* a tappable list row, "click"; sub may be NULL */
    int  (*textarea)(int max_len, const char *placeholder, int fill);  /* "changed"; fill != 0 takes the
                                                            * rest of the window's height */
    int  (*spacer)(int height);
    void (*set_text)(int h, const char *text);
    /* Copies a text area's text (or a label's) into buf, always NUL-terminated; returns the length. */
    int  (*get_text)(int h, char *buf, size_t cap);
    void (*focus)(int h);                               /* the keyboard types into this text area */
    void (*remove)(int h);
    /* Version 2. A message for the status strip at the top of the screen: it takes the strip for 5 seconds (bad = 1: an error, in amber).
     * Use it for what a button did ("Copied", "Could not delete it"); an error also belongs in the page, next to the button that failed. */
    void (*status)(const char *msg, int bad);
    /* Version 3 (OS 1.0.23; ask for it with catcall_get("ui", 3), an older OS answers NULL). */
    /* A grid of buttons: `cols` across, each `row_h` pixels tall (20 to 80). Returns the grid's handle; grid_button() adds the next button to it (they fill
     * left to right and wrap) and returns the button's handle, which gets "click" like any button. The buttons can be reached with the trackball. */
    int  (*grid)(int cols, int row_h);
    int  (*grid_button)(int grid, const char *text);
    /* A one-line text field (typing, and the keyboard's Enter, arrive as "changed"; read it with get_text, fill it with set_text). */
    int  (*input_line)(int max_len, const char *placeholder);
    /* A bar from 0 to max, and a slider from min to max ("changed" while it moves). set_value / get_value work on both. */
    int  (*progress)(int value, int max);
    int  (*slider)(int min, int max, int value);
    void (*set_value)(int h, int value);
    int  (*get_value)(int h);
    /* A picture frame `height` pixels tall and as wide as the window; set_image() fills it from a JPEG, PNG or BMP under the user's files (the `files` catcall's
     * paths and its "shared-storage" permission: it answers like that catcall, PURR_FILES_*, and may ask). The picture is scaled to fit. Returns 0, or
     * PURR_UI_IMG_TOO_BIG (more than about a megapixel or 2 MB), PURR_UI_IMG_UNSUPPORTED, or a PURR_FILES_* code. */
    int  (*image)(int height);
    int  (*set_image)(int h, const char *path);
    /* Version 4 (OS 1.0.27; ask for it with catcall_get("ui", 4)). A speech bubble for a message: side 0 on the left (received), 1 on the right (sent); `text` is the message and
     * `meta` the small line under it (time and state; NULL for none). It wraps, and takes at most about three quarters of the width. Returns the handle, or < 0. */
    int  (*bubble)(const char *text, int side, const char *meta);
    /* Version 5 (OS 1.0.27; ask for it with catcall_get("ui", 5): an older system answers NULL). The look of the window's list: PURR_UI_STYLE_DEFAULT (the system theme) or PURR_UI_STYLE_LIGHT (a light list with dark text, rows divided by thin lines: how Android 2.2's
     * Messaging and Contacts look). The Android shell draws it; the other shell ignores it and follows the system's light or dark base. Call it once, before the first page. */
    void (*win_style)(int style);
    /* A row for a conversation or a person: a coloured square with the first letter of `name`, the name, a line of `snippet`, `when` (a time, may be NULL) on the right and
     * under it a small tag (may be NULL). In the Android shell a window that uses conv_row or bubble becomes a white page, as in Android 2.2. flags: PURR_UI_CONV_UNREAD tints the row, PURR_UI_CONV_FAILED marks a failed send. Taps arrive as "click" like a row. */
    int  (*conv_row)(const char *name, const char *snippet, const char *when, const char *tag, int flags);
} purr_cc_ui_t;
#define PURR_UI_STYLE_DEFAULT 0
#define PURR_UI_STYLE_LIGHT   1
#define PURR_UI_CONV_UNREAD   1
#define PURR_UI_CONV_FAILED   2
#define PURR_UI_IMG_TOO_BIG      -4
#define PURR_UI_IMG_UNSUPPORTED  -5


/* -------------------------------------------------------------------- power */
/* Keeping the device awake, and waking it on a schedule (plan10.md). Both are dangerous permissions
 * ("keep-awake", "wake-alarm", Permissions/SPEC.md): the first call asks the user, and answers PURR_POWER_ASK
 * until they decide; the app then gets PURR_APPEV_PERM (arg 1 = allowed, 0 = not, name = the permission) and
 * calls again. A background app is never asked: it is denied unless it was allowed earlier.
 *
 * A CPU lock has a lease and expires unless renewed. An alarm wakes the app every interval with PURR_APPEV_WAKE
 * (arg = the alarm index, name "alarm") and keeps the device awake for window_ms, or until the app calls done(),
 * whichever comes first. Alarms are for apps allowed to run in the background. Three windows in a row that
 * ran out switch the alarm off; PURR_APPEV_WAKE then arrives with the name "alarm-off". */
#define PURR_CC_WAKE_SCREEN  1      /* the screen stays on while the app is in front */
#define PURR_CC_WAKE_CPU     2      /* the CPU stays out of light sleep, for a lease */
#define PURR_CC_ALARM_ALIGN  1      /* the OS may move the wake up to a fifth of the interval early, to share it */

#define PURR_POWER_OK         0
#define PURR_POWER_BAD       -1     /* a bad argument, or not allowed for this kind of app */
#define PURR_POWER_DENIED    -2
#define PURR_POWER_ASK       -3     /* the user is being asked: wait for PURR_APPEV_PERM, then call again */
#define PURR_POWER_NO_ALARM  -4     /* both of the app's alarms are in use */

typedef struct {
    uint32_t version;                                   /* 1 */
    /* kind: PURR_CC_WAKE_*. lease_ms applies to the CPU lock (0 = 30 s, at most 120 s). */
    int  (*hold)(int kind, uint32_t lease_ms);
    int  (*renew)(int kind, uint32_t lease_ms);
    void (*release)(int kind);
    /* interval_ms >= 5000. window_ms 0 = 10 s, at most 30 s. Returns the alarm index (0 or 1), or < 0. */
    int  (*alarm_set)(uint32_t interval_ms, uint32_t window_ms, int flags);
    void (*alarm_cancel)(int index);
    /* Finished the work of this wake: the device may go back to sleep. */
    void (*done)(void);
    int  (*screen_is_on)(void);
} purr_cc_power_t;

/* -------------------------------------------------------------------- files */
/* Files outside the app's own folder, for a file manager. Paths are absolute, in the signed-in user's view ("/home/<user>/..."); ".." and
 * "." are refused. Two dangerous permissions (Permissions/SPEC.md), asked at first use like `power`: a call answers PURR_FILES_ASK until the
 * user decides, then the app gets PURR_APPEV_PERM and calls again.
 *   "shared-storage": read and change files under the user's home folder.
 *   "system-files":   read (never change) files anywhere else; administrators only.
 *   "sd-card":        see and change the files on the SD card (/sd); administrators only. An app's own folder there needs nothing.
 * The permission file /home/<user>/permissions.conf can be read but never changed through this. A copy is at most 64 KB in the flash, 512 KB
 * between the card and the flash, any size card to card. */
#define PURR_FILES_WRITE_MAX (512u * 1024u)
#define PURR_FILES_OK      0
#define PURR_FILES_BAD    -1    /* a bad path, a missing file, or the file system refused */
#define PURR_FILES_DENIED -2
#define PURR_FILES_ASK    -3    /* the user is being asked: wait for PURR_APPEV_PERM, then call again */

typedef struct {
    uint32_t version;                                   /* 1 */
    int  (*home)(char *buf, size_t cap);                /* "/home/<user>"; returns its length, or < 0 */
    int  (*is_admin)(void);                             /* 1 if "system-files" can ever be granted to this user */
    int  (*list)(const char *path, void (*cb)(const char *name, int is_dir, uint32_t size, void *ctx), void *ctx);
    int  (*stat)(const char *path, uint32_t *size, int *is_dir);
    /* Up to len bytes of the file starting at offset; returns the bytes read (0 at the end), or < 0. */
    int  (*read)(const char *path, uint32_t offset, void *buf, size_t len);
    int  (*mkdir)(const char *path);
    int  (*remove)(const char *path);                   /* a file or an empty folder */
    int  (*rename)(const char *from, const char *to);
    int  (*copy)(const char *from, const char *to);     /* a file, not a folder */

    /* ---- version 2 (appended) ---- Writes (replaces) a whole file of up to PURR_FILES_WRITE_MAX bytes: under the user's home with "shared-storage", or in the
     * app's own folder on the card (/sd/purr/<app>/, no permission), whose folders it makes. */
    int  (*write)(const char *path, const void *data, uint32_t len);

    /* ---- version 3 (appended) ---- The SD card, for a file manager's list of places: 1 a card is there and in use, 0 no card (or ejected), -1 this device
     * has no card slot. total and free_bytes (either may be NULL) are filled only for an administrator whose "sd-card" permission has been granted, else 0.
     * It never asks for that permission: the asking happens when the app opens the card. */
    int  (*card)(uint64_t *total_bytes, uint64_t *free_bytes);
} purr_cc_files_t;

/* -------------------------------------------------------------------- net */
/* Downloading, behind the "network" permission (asked like any other). One HTTP or HTTPS GET at a time: get() returns at once, the app gets PURR_APPEV_UI with
 * the name "net" when it ends (arg 0 it worked, 1 it did not), status() gives the size and read() copies the body and frees it. */
#define PURR_NET_OK       0
#define PURR_NET_BAD     -1
#define PURR_NET_DENIED  -2
#define PURR_NET_ASK     -3             /* the user is being asked: wait for PURR_APPEV_PERM, then call again */
#define PURR_NET_BUSY    -4
#define PURR_NET_MAX     (512u * 1024u) /* a longer body fails */

typedef struct {
    uint32_t version;                               /* 1 */
    int  (*online)(void);                           /* 1 when there is a network */
    int  (*get)(const char *url);                   /* PURR_NET_OK or a code above */
    int  (*status)(uint32_t *len);                  /* PURR_NET_OK with len, PURR_NET_BUSY still running, PURR_NET_BAD failed or nothing */
    int  (*read)(void *buf, uint32_t cap);          /* the bytes copied, or < 0 (cap must hold all of them) */
    int  (*error)(char *out, size_t cap);           /* why the last get() failed */
} purr_cc_net_t;

/* "location" (purr_cc_location_t): where the device is, from its GPS receiver. Behind the "location" permission; get() from a foreground screen
 * asks for it. Nothing is stored or sent by the system. */
#define PURR_LOC_FIX           1
#define PURR_LOC_NO_FIX        0        /* the receiver has not found the position yet */
#define PURR_LOC_BAD          -1
#define PURR_LOC_DENIED       -2
#define PURR_LOC_ASK          -3        /* the user is being asked: wait for PURR_APPEV_PERM, then call again */
#define PURR_LOC_NO_RECEIVER  -5        /* this device has none, or its driver is not loaded */

typedef struct {
    int32_t  lat_e7, lon_e7;            /* degrees x 10^7, south and west negative */
    int32_t  alt_m;                     /* above mean sea level */
    uint32_t speed_mmps;                /* over the ground */
    int32_t  course_cdeg;               /* degrees x 100, true north */
    uint16_t hdop_x10;                  /* 0 = unknown */
    uint32_t age_ms;                    /* since the receiver last updated it */
} purr_cc_fix_t;

typedef struct {
    uint32_t version;                   /* 1 */
    int (*get)(purr_cc_fix_t *out);     /* PURR_LOC_FIX with *out filled, or a code above */
} purr_cc_location_t;

/* -------------------------------------------------------------------- devices */
/* Finding and setting up hardware, keeping drivers and the system up to date, and the developer server (what the Device Manager app does).
 * One dangerous permission, "manage-devices", for administrators only: the first call asks, answers PURR_DEVICES_ASK until they decide, and the app then
 * gets PURR_APPEV_PERM and calls again.
 *
 * Work that takes time runs on its own task: start() returns at once, and when it ends the app gets PURR_APPEV_UI with the name "job" (arg 0 = it worked,
 * 1 = it did not, 2 = it worked and, for "check", a newer system is out); result() then holds a sentence for the person. One job at a time (start() says PURR_DEVICES_BUSY).
 *
 * start(what, a, b) with what =
 *   "find"            look for attached hardware (I2C), reading only
 *   "setup"           set up everything the last "find" recognised
 *   "update-drivers"  download newer versions of the installed drivers
 *   "get-drivers"     get the driver of every built-in device that has none (the SD card's, the GPS's...); they start at once
 *   "get-driver"      get one of them: a = the driver's name as list("missing") gives it in b (OS 1.0.23)
 *   "retry-driver"    put back a driver that stopped the device (list("crashed")); a = its name; it starts at the next restart (OS 1.0.23)
 *   "add"             add a device by hand: a = driver name, b = "<sda> <scl> <addr>"
 *   "read"            a reading from a running device: a = its name
 *   "remove"          remove a found device from the profile: a = its name
 *   "check"           is a newer system out? a = "official" or "dev"
 *   "update"          ask the loader to update the system: a = "official" or "dev"   (the job ends with the request set; the device restarts when told to)
 *   "reinstall"       the same, rewriting the kernel and KittenOS: a = "official" or "dev"
 *   "dev-find"        look for developer servers on the network
 *   "dev-use"         use developer server number a (from list("servers"))
 *   "dev-set"         use the developer server at the typed address a
 * list(what, i, a, acap, b, bcap): row i of "found", "profile", "board", "missing" (built-in devices with no driver; b is `needs the "<driver>" driver`), "crashed" (drivers set aside after the device stopped starting them, 1.0.23), "drivers" or "servers" (a = title, b = a line under it); 1 if there is such a row, 0 if not.
 * info(what, out, cap): "versions" (kernel and KittenOS), "devserver" (the one in use), "dev-mode" ("1" or "0"), "to-set-up" (how many found devices are not set up), "missing" (how many built-in devices have no driver).
 * restart() restarts the device (after an update or new drivers). */
#define PURR_DEVICES_OK       0
#define PURR_DEVICES_BAD     -1
#define PURR_DEVICES_DENIED  -2
#define PURR_DEVICES_ASK     -3
#define PURR_DEVICES_BUSY    -4

typedef struct {
    uint32_t version;                                   /* 2 */
    int  (*is_admin)(void);
    int  (*start)(const char *what, const char *a, const char *b);     /* version 2 adds "about" name repo_id: fetch an item's details file and check it against the signed index */
    int  (*result)(char *out, size_t cap);              /* the last job's sentence; its length */
    int  (*list)(const char *what, int i, char *a, size_t acap, char *b, size_t bcap);
    int  (*info)(const char *what, char *out, size_t cap);
    void (*restart)(void);
} purr_cc_devices_t;

/* -------------------------------------------------------------------- store */
/* Repositories, and installing, updating and removing what they offer (Repositories/SPEC.md): what the Store app and its companion may do.
 * One dangerous permission, "install-apps": the first call asks (PURR_STORE_ASK until answered, then PURR_APPEV_PERM). Adding or removing a repository
 * also needs an administrator, because it decides what the device trusts.
 *
 * Work that takes time runs on its own task: start() returns at once, and when it ends the app gets PURR_APPEV_UI with the name "job" (arg 0 = it worked,
 * 1 = it did not, 2 = it worked and has something to confirm: after "repo-add"); result() holds a sentence. One job at a time (PURR_STORE_BUSY).
 *
 * start(what, a, b) with what =
 *   "repo-add"      fetch the release file at the address a (https), check it, and hold it for confirmation: pending() then describes it
 *   "repo-confirm"  trust the repository that is pending (the person has read its name and fingerprint)
 *   "repo-remove"   forget the repository whose id is a (its apps stay installed but stop being vouched for: they ask to be reinstalled)
 *   "refresh"       fetch the signed index of repository a (or all, if a is "") and check it
 *   "install"       install item a of repository b (an app, an asset or an extra); an update is an install of the newer version
 *   "update-all"    install every update that is offered
 *   "remove"        remove item a (b = its repository id)
 *   "check"         refresh, then count the updates; if there are any, a notification says so (what a schedule calls)
 *   "bootstrap"     add the official repository and install the Store and its companion (what setup calls)
 * item(i) lists what the trusted repositories offer, from their last refresh. updates() counts the items with a newer version. */
#define PURR_STORE_OK       0
#define PURR_STORE_BAD     -1
#define PURR_STORE_DENIED  -2
#define PURR_STORE_ASK     -3
#define PURR_STORE_BUSY    -4

#define PURR_STORE_NOT_INSTALLED 0
#define PURR_STORE_INSTALLED     1
#define PURR_STORE_UPDATE        2
#define PURR_STORE_UNFIT         3      /* not installed and this device cannot run it (the requirements block); `perms` then holds the reason, e.g. "needs a screen". The struct did not grow: an older Store app still gets the same bytes and just shows Install, which the OS refuses */
#define PURR_STORE_WITHDRAWN     4      /* the installed version was withdrawn by its repository and it offers nothing newer: `desc` says so; remove it. An older Store app shows Install, which finds nothing newer. A newer version on offer is PURR_STORE_UPDATE with the warning in `desc` */

typedef struct {
    char name[32];
    char title[32];
    char version[16];
    char installed[16];                 /* the installed version, "" if none */
    char desc[80];
    char repo[40];                      /* the repository's name */
    char repo_id[20];
    char tier[12];                      /* "official", "community" or "yours" */
    char perms[48];                     /* comma separated */
    char category[16];
    uint32_t size;
    uint8_t type;                       /* 0 app, 1 asset, 2 extra */
    uint8_t target;                     /* 0 flash, 1 SD card, 2 either */
    uint8_t needs_sd;
    uint8_t state;                      /* PURR_STORE_* */
} purr_store_item_t;

typedef struct {
    uint32_t version;                                   /* 1 */
    int  (*is_admin)(void);
    int  (*start)(const char *what, const char *a, const char *b);
    int  (*result)(char *out, size_t cap);              /* the last job's sentence; its length */
    int  (*pending)(char *out, size_t cap);             /* what "repo-add" found, to show before confirming: name, maintainer, fingerprint, tier */
    int  (*repo)(int i, char *name, size_t ncap, char *info, size_t icap, char *id, size_t idcap);   /* a trusted repository: 1 if there is a row i */
    int  (*item_count)(void);
    int  (*item)(int i, purr_store_item_t *out);        /* 0 or a negative PURR_STORE_* */
    int  (*updates)(void);
    int  (*sd_present)(void);
    /* A Store setting (keys starting "store."): "store.auto_update" (1 = install updates when a check finds them), "store.check_hours" (how often to check). */
    int  (*setting)(const char *key, int fallback);
    /* ---- version 2: an item's details page. `out` gets its text, one paragraph per line: what it asks to do (in the system's words) and, once start("about", ...)
     * has fetched the details file, who made it, its licence, what changed and its source. Returns 1 when start("about", ...) would add to it, 0 when there is
     * nothing more to fetch, or a negative PURR_STORE_*. */
    int  (*details)(const char *name, const char *repo_id, char *out, size_t cap);
} purr_cc_store_t;

/* ------------------------------------------------------------------ game
 * For an app of kind `game` only (PURR_APP_KIND_GAME; plan6.md, "The game surface"). While the game is in front the shell stops drawing and the game owns the
 * screen and the buttons; the OS takes both back when the game leaves the front or stops, and holding the menu key for a second sends the game back to the
 * start screen whatever it is doing. Nothing here works while the game is not in front: lcd_write() refuses and buttons() reads 0.
 * The game paces itself (a sched timer is the simplest way: one frame per PURR_APPEV_TIMER event, each finished well inside a callback's 3 seconds). */
#define PURR_GBTN_UP     (1u << 0)
#define PURR_GBTN_DOWN   (1u << 1)
#define PURR_GBTN_LEFT   (1u << 2)
#define PURR_GBTN_RIGHT  (1u << 3)
#define PURR_GBTN_A      (1u << 4)
#define PURR_GBTN_B      (1u << 5)
#define PURR_GBTN_X      (1u << 6)
#define PURR_GBTN_Y      (1u << 7)
#define PURR_GBTN_L      (1u << 8)
#define PURR_GBTN_R      (1u << 9)
#define PURR_GBTN_START  (1u << 10)
#define PURR_GBTN_SELECT (1u << 11)
#define PURR_GBTN_OPTION (1u << 12)
#define PURR_GAME_MEMORY_MAX (5u * 1024u * 1024u)   /* the most memory() gives (purr_cc_game_t version 3) */
#define PURR_GBTN_MENU   (1u << 13)   /* held: the OS takes the game back to the start screen after a second */

typedef struct {
    uint32_t version;                                   /* 1 */
    uint16_t width, height;                             /* the panel, in the screen's current orientation */
    /* Copies a w by h rectangle of host-endian RGB565 to the panel (clipped); returns when the data is sent. 0, or < 0 if the game is not in front. */
    int      (*lcd_write)(int x, int y, int w, int h, const uint16_t *pixels);
    uint32_t (*buttons)(void);                          /* the PURR_GBTN_* bits held right now; 0 when the controls are not available */
    uint64_t (*ticks_us)(void);                         /* microseconds since boot */
    void     (*quit)(void);                             /* close this game */

    /* ---- version 2 (appended: a version 1 game never reads past quit). The full-screen surface of plan6.md, "Full-screen apps and games": instead of writing rectangles to the panel the
     * game asks for a frame buffer, draws into it with whatever engine it brings (Doom, an emulator) and presents what changed. Where it goes is the OS's business: this panel (centred,
     * or averaged down by two when the buffer is up to twice the panel), or a second display, which gets the WHOLE buffer so the game does not notice it moved. */
    uint16_t *(*surface)(int w, int h);                 /* the frame buffer, w * h RGB565 pixels in PSRAM, one per game (a second call with the same size gives the same one); NULL if it does not fit or the game is not in front */
    int      (*present)(int x, int y, int w, int h);    /* shows the rectangle (surface pixels) that changed; 0, or < 0 when the game is not in front */
    int      (*display)(void);                          /* where the picture goes now: 0 this panel, 1 a second display */

    /* ---- version 3 (appended) ---- A game's working memory: one block in PSRAM, zeroed, data only (never executable), the game's own for catcall pointers, kept until
     * the game is destroyed. A second call gives the same block if it is big enough. NULL over PURR_GAME_MEMORY_MAX, without PSRAM, or while another game holds one. */
    void     *(*memory)(uint32_t bytes);
} purr_cc_game_t;


/* ------------------------------------------------------------------ media
 * "Now playing": any app that plays sound reports what it plays here, and the system shows it (the lock screen, the shell's playing screen) and sends the buttons back
 * (plan7.md, "The Click Wheel shell"). The OS plays nothing itself. Needs the "audio" permission (Permissions/SPEC.md): the first report answers PURR_MEDIA_ASK until the
 * user decides, then the app gets PURR_APPEV_PERM and reports again. A background app is not asked; it may report if it was allowed before.
 *
 * report() tells the system the whole state; call it when the track or the state changes, and again after a seek (not every second: the system moves the position of a
 * playing track on by itself). Commands the user gave arrive as the event PURR_APPEV_USER named "media.cmd"; the app calls next_command() until it returns 0. An app that
 * says it cannot pause, skip or seek (caps) is never sent those. When the app stops or calls clear() the session goes. One session at a time: an app that is playing keeps it
 * from one that is paused (report() answers PURR_MEDIA_BUSY). */
#define PURR_MEDIA_OK        0
#define PURR_MEDIA_BAD      -1
#define PURR_MEDIA_BUSY     -2      /* another app is playing and has the session */
#define PURR_MEDIA_DENIED   -3
#define PURR_MEDIA_ASK      -4      /* the user is being asked: wait for PURR_APPEV_PERM, then report again */

#define PURR_MEDIA_STATE_STOPPED 0
#define PURR_MEDIA_STATE_PLAYING 1
#define PURR_MEDIA_STATE_PAUSED  2
#define PURR_MEDIA_CC_PAUSE (1u << 0)   /* the app can pause and resume (PLAY, PAUSE, TOGGLE) */
#define PURR_MEDIA_CC_SKIP  (1u << 1)   /* next and previous */
#define PURR_MEDIA_CC_SEEK  (1u << 2)
#define PURR_MEDIA_COMMAND_PLAY   1
#define PURR_MEDIA_COMMAND_PAUSE  2
#define PURR_MEDIA_COMMAND_TOGGLE 3
#define PURR_MEDIA_COMMAND_NEXT   4
#define PURR_MEDIA_COMMAND_PREV   5
#define PURR_MEDIA_COMMAND_SEEK   6     /* arg = the position in milliseconds */
#define PURR_MEDIA_COMMAND_STOP   7

typedef struct {
    const char *title;                  /* up to 47 characters are kept; NULL for none */
    const char *artist;
    const char *album;
    uint8_t state;                      /* PURR_MEDIA_STATE_* */
    uint16_t track, tracks;             /* "3 of 12"; 0 = unknown */
    uint32_t position_ms;               /* where it is now */
    uint32_t duration_ms;               /* 0 = unknown */
    uint32_t caps;                      /* PURR_MEDIA_CC_* */
} purr_cc_media_info_t;

typedef struct {
    uint32_t version;                                   /* 1 */
    int  (*report)(const purr_cc_media_info_t *info);   /* PURR_MEDIA_* */
    void (*clear)(void);
    int  (*next_command)(int *cmd, uint32_t *arg);      /* 1 and the command (PURR_MEDIA_COMMAND_*), or 0 */
} purr_cc_media_t;


/* ------------------------------------------------------------------ audio and mic
 * Sound out of, and in through, the board's audio codec (a driver of class "audio": the Waveshare e-paper board's ES8311 today). Two catcalls, two permissions: `audio`
 * plays sound and needs "audio"; `mic` records and needs "mic", which "audio" never implies. Both answer PURR_AUDIO_NODEVICE when the board has no such part or its driver is not
 * loaded, so an app asks count() first. Sound is 16-bit signed, little-endian, in frames: one sample per channel, interleaved when there are two. One stream at a time, whichever way
 * it goes: while one app plays or records, another is told PURR_AUDIO_BUSY. The stream ends when the app calls close, stops, or (the microphone only) leaves the front.
 *
 * audio.open(rate, channels) starts playback: rate 8000, 16000, 22050, 24000, 32000, 44100 or 48000, one or two channels (mono is played on both sides). write() takes whole frames and returns
 * how many it took (it blocks until they are queued, or the timeout); a short count means the timeout hit. The user's volume is the system's: volume() only moves the codec's own level.
 *
 * mic.open(rate, gain_db) starts recording mono at that rate (gain 0 to 42 in steps of 6; 24 is a good start). read() returns mono frames, 0 if none arrived in time. Recording needs the app
 * to be in front: open from the background answers PURR_AUDIO_BACKGROUND, and an app that leaves the front has its recording ended (the next read answers PURR_AUDIO_LOST). The shell shows a
 * microphone indicator for as long as a recording is open. On a hardened device the permission is asked at every open and never saved (Permissions/SPEC.md). Needs a fast reader: the
 * codec's buffer holds about 20 ms, so read in blocks of at least 480 frames at 24 kHz and keep up, or frames are lost. */
#define PURR_AUDIO_OK          0
#define PURR_AUDIO_BAD        -1
#define PURR_AUDIO_BUSY       -2    /* another app holds the stream */
#define PURR_AUDIO_DENIED     -3
#define PURR_AUDIO_ASK        -4    /* the user is being asked: wait for PURR_APPEV_PERM, then open again */
#define PURR_AUDIO_NODEVICE   -5
#define PURR_AUDIO_BACKGROUND -6    /* the microphone is only for an app in front */
#define PURR_AUDIO_LOST       -7    /* the stream was ended (the app left the front, or the driver went away): open again */

typedef struct {
    uint32_t version;                                                   /* 1 */
    int  (*count)(void);                                                /* 1 when the board can play sound, else 0 */
    int  (*open)(uint32_t rate_hz, int channels);                       /* PURR_AUDIO_* */
    int  (*write)(const int16_t *pcm, uint32_t frames, uint32_t timeout_ms);   /* frames queued, or PURR_AUDIO_* */
    void (*close)(void);
    int  (*volume)(int percent);                                        /* 0 to 100 sets the codec's level; -1 only asks. Returns the level, or PURR_AUDIO_* */
} purr_cc_audio_t;

typedef struct {
    uint32_t version;                                                   /* 1 */
    int  (*count)(void);                                                /* 1 when the board has a microphone, else 0 */
    int  (*open)(uint32_t rate_hz, int gain_db);                        /* PURR_AUDIO_* */
    int  (*read)(int16_t *pcm, uint32_t frames, uint32_t timeout_ms);   /* mono frames, 0 if none in time, or PURR_AUDIO_* */
    void (*close)(void);
} purr_cc_mic_t;


/* ---------------------------------------------------------------- radio */
/* The LoRa radio, whatever chip is behind it (Messaging/SPEC.md section 4). One app holds the radio at a time (a lease); the others are told BUSY. Needs the "radio" permission: it answers
 * PURR_RADIO_ASK until the user decides. The modem settings are the app's own (a mesh service computes them for its network); the OS passes them to the driver, which clamps what the chip
 * cannot do. The lease ends when the app calls release, stops, or is asked to yield by the user switching services (the app then gets PURR_APPEV_USER "radio.yield" and has a few seconds). */
#define PURR_RADIO_OK        0
#define PURR_RADIO_BAD      -1
#define PURR_RADIO_DENIED   -2
#define PURR_RADIO_ASK      -3
#define PURR_RADIO_BUSY     -4      /* another app holds the radio */
#define PURR_RADIO_NORADIO  -5      /* this device has no LoRa radio, or its driver is not loaded */
#define PURR_RADIO_LOST     -6      /* the lease was taken back: ask for it again if the app still wants the radio */
#define PURR_RADIO_TIMEOUT  -7
#define PURR_RADIO_AIR_BUSY -8      /* send: someone else kept transmitting (the radio listens first), nothing was sent: try again shortly */

typedef struct {
    uint32_t freq_hz;
    uint32_t bw_hz;
    uint8_t sf;                 /* 5 .. 12 */
    uint8_t cr;                 /* 5 .. 8: 4/5 .. 4/8 */
    int8_t tx_dbm;
    uint8_t crc_on;
    uint16_t preamble;          /* symbols */
    uint16_t sync_word;         /* the chip's register value (SX126x: 0x24B4 for a Meshtastic network) */
} purr_cc_radio_cfg_t;

typedef struct {
    int16_t rssi_dbm;
    int8_t snr_db;
    uint8_t reserved;
} purr_cc_radio_rx_t;

typedef struct {
    uint32_t version;                                                           /* 1 */
    int  (*count)(void);                                                        /* LoRa radios this device has (0 or 1 today) */
    int  (*lease)(const purr_cc_radio_cfg_t *cfg);                              /* takes the radio and applies cfg; PURR_RADIO_OK, _BUSY, ... Asking again with new settings is how to change them. */
    void (*release)(void);
    int  (*send)(const uint8_t *data, size_t len, uint32_t timeout_ms);         /* one packet; PURR_RADIO_OK once it has gone out */
    int  (*receive)(uint8_t *buf, size_t cap, purr_cc_radio_rx_t *info, uint32_t timeout_ms);   /* bytes of one packet, 0 if none arrived in time, < 0 on error */
    int  (*holder)(char *app, size_t cap);                                      /* the name of the app that holds the radio: 1 and the name, or 0 when it is free */
    /* What a network on this radio needs from the device and an app has no other way to get: a number that stays the same for this device (the last four bytes of its Wi-Fi hardware
     * address, which is how a mesh node picks its own number), and random numbers. No lease or permission needed beyond "radio". */
    uint32_t (*device_id)(void);
    uint32_t (*random32)(void);
} purr_cc_radio_t;


/* ---------------------------------------------------------------- messaging */
/* The shared message layer (Messaging/SPEC.md). Two kinds of caller use one table: a messaging SERVICE app (Meshtastic, Reticulum, MeshCore...) that carries messages, and a FRONT END
 * (the Messages app) that shows them. The OS keeps the messages, one thread per service and peer, in the user's folder (up to a limit, 1 MB by default). Every call needs the
 * "messaging" permission: it answers PURR_MSGCC_ASK until the user decides, then the app gets PURR_APPEV_PERM and calls again.
 * Events the OS posts to an app (PURR_APPEV_USER): to a service, "msg.out" (a message is waiting: fetch it with next_outgoing); to a subscribed front end, "msg.changed"
 * (arg = the thread that changed; 0 = the list of services) and "msg.open" (arg = a thread to show). */
#define PURR_MSGCC_OK        0
#define PURR_MSGCC_BAD      -1
#define PURR_MSGCC_DENIED   -2
#define PURR_MSGCC_ASK      -3
#define PURR_MSGCC_FULL     -4      /* the message limit is used up: raise it, or export and trim */
#define PURR_MSGCC_NOSERVICE -5     /* no such service, or it has gone */

#define PURR_MSGCC_IN   0
#define PURR_MSGCC_OUT  1
#define PURR_MSGCC_QUEUED    0
#define PURR_MSGCC_SENDING   1
#define PURR_MSGCC_SENT      2
#define PURR_MSGCC_DELIVERED 3
#define PURR_MSGCC_FAILED    4
#define PURR_MSGCC_RECEIVED  5

#define PURR_MSGCC_TEXT   241     /* the size of purr_cc_msg_t.text */
#define PURR_MSGCC_IMG_NONE    0
#define PURR_MSGCC_IMG_PREVIEW 1
#define PURR_MSGCC_IMG_FULL    2

typedef struct {
    int      id;                  /* this run's number for the service */
    char     key[16];             /* lower case letters and digits: what threads and contacts call it ("meshtastic") */
    char     name[24];            /* what to show */
    char     tag[8];              /* up to four letters on rows ("MTS") */
    uint16_t text_max;            /* bytes in one message */
    uint8_t  images;              /* PURR_MSGCC_IMG_* */
    uint8_t  radio;               /* 1 if it needs the radio lease */
    uint8_t  online;              /* it says it is connected */
    uint32_t image_max;           /* bytes of picture it can carry */
} purr_cc_msg_service_t;

typedef struct {
    uint32_t id;
    char     service[16];
    char     peer[40];
    char     name[24];            /* may be empty: show the peer */
    uint32_t last_time;
    uint32_t unread;
    uint8_t  last_dir, last_state;
    char     last[48];
} purr_cc_msg_thread_t;

typedef struct {
    uint32_t id;
    uint8_t  dir, state;
    uint32_t time;                /* seconds since 1970, or 0 if the clock was not set */
    char     attach[56];          /* path of a picture, or "" */
    char     text[241];
} purr_cc_msg_t;

typedef struct {
    uint32_t version;                                   /* 1 */
    /* ---- for a messaging service app */
    /* Announces the service. key: lower case letters and digits; images: PURR_MSGCC_IMG_*. Returns the service id (> 0), or < 0. */
    int  (*service_register)(const char *key, const char *name, const char *tag, int text_max, int images, uint32_t image_max, int radio);
    void (*service_online)(int online);
    /* The oldest message waiting for this service, if any: fills out (and peer); returns 1, or 0 when none. The message is now "sending". */
    int  (*next_outgoing)(purr_cc_msg_t *out, char *peer, size_t peer_cap);
    int  (*delivery)(uint32_t msg_id, int state);       /* PURR_MSGCC_SENT, _DELIVERED or _FAILED */
    /* A message arrived from `peer` (its address on this service; peer_name may be NULL). Stored, the front end is told. */
    int  (*incoming)(const char *peer, const char *peer_name, const char *text, const char *attach_path);
    /* ---- for a front end */
    int  (*services)(int i, purr_cc_msg_service_t *out);        /* 1 if there is a service number i, else 0 */
    int  (*threads)(int i, purr_cc_msg_thread_t *out);          /* newest first; 1 or 0 */
    /* Up to max messages of a thread, oldest first, ending `skip` messages before the newest. Returns how many. */
    int  (*messages)(uint32_t thread, int skip, purr_cc_msg_t *out, int max);
    /* Queues a message for a service. Returns PURR_MSGCC_OK and the message id, PURR_MSGCC_FULL, or PURR_MSGCC_NOSERVICE. peer_name may be NULL. */
    int  (*send)(const char *service, const char *peer, const char *peer_name, const char *text, const char *attach_path, uint32_t *msg_id);
    int  (*mark_read)(uint32_t thread);
    int  (*remove_thread)(uint32_t thread);
    int  (*subscribe)(void);                            /* this app is told "msg.changed" and "msg.open" */
    int  (*usage)(uint32_t *used, uint32_t *limit);
    int  (*set_limit)(uint32_t bytes);                  /* "use more device space" */
    int  (*export_all)(const char *path);               /* every message as text into one file (the SD card) */
    int  (*trim)(uint32_t target_bytes);                /* drops the oldest messages; run after an export */
    /* Asks the OS to bring Messages to the front on a thread (a Contacts app uses this). Messages asks what it was asked with take_open_request (0 = nothing). */
    int  (*open_thread)(uint32_t thread);
    uint32_t (*take_open_request)(void);
    /* The thread for (service, peer), made if there is none: so a front end can start one. Returns the thread id or < 0. */
    int  (*thread_for)(const char *service, const char *peer, const char *peer_name);
    /* ---- version 2: the people a service knows about (nodes it has heard, say), so a front end can offer them when someone starts a chat
     * Service side: peers_clear() empties the service's list; peers_set(addr, name) adds one (or renames it); up to 32. Front end side: peers() returns the i-th one of a
     * service (1 and the address and name, or 0), so "New message" can list people instead of asking for an address. A front end checks `version >= 2` first. */
    void (*peers_clear)(void);
    int  (*peers_set)(const char *addr, const char *name);
    int  (*peers)(const char *service, int i, char *addr, size_t addr_cap, char *name, size_t name_cap);
} purr_cc_messaging_t;

/* ---------------------------------------------------------------- contacts */
/* The address book (Messaging/SPEC.md): a person, with an address on each messaging service they use. Needs the "contacts" permission; answers PURR_MSGCC_ASK/DENIED like `messaging`. */
typedef struct {
    uint32_t id;
    char     name[24];
    uint8_t  fav;
    uint8_t  naddr;
    struct { char service[16]; char addr[40]; } a[4];
} purr_cc_contact_t;

typedef struct {
    uint32_t version;                                   /* 1 */
    /* The i-th contact by name (case ignored) whose name contains filter (NULL or "" = all). 1 if there is one, 0 if not, < 0 on a permission answer. */
    int      (*list)(const char *filter, int i, purr_cc_contact_t *out);
    int      (*get)(uint32_t id, purr_cc_contact_t *out);
    int      (*add)(const char *name);                  /* the new id, or < 0 */
    int      (*rename)(uint32_t id, const char *name);
    int      (*set_fav)(uint32_t id, int fav);
    int      (*set_addr)(uint32_t id, const char *service, const char *addr);
    int      (*remove_addr)(uint32_t id, const char *service);
    int      (*remove)(uint32_t id);
    uint32_t (*find)(const char *service, const char *addr);      /* the contact with this address, or 0 */
    int      (*count)(void);
} purr_cc_contacts_t;


/* ----------------------------------------------------------------- settings */
/* Asks the OS to show one page of Settings (plan6.md, 1.2): an app that needs the user to change something (the Wi-Fi network, the colours) gives the page by name and the shell shows it in the
 * UI that is running, over the app; Back from that page returns to the app. The app changes nothing itself: the user does, in the OS's own screen. No permission (nothing is changed), but
 * only the app in front may ask: a background app cannot pop a screen over the user. */
#define PURR_SETTINGS_OK       0
#define PURR_SETTINGS_BAD     -1     /* no such page */
#define PURR_SETTINGS_BACKGROUND -2  /* the caller is not in front */
typedef struct {
    uint32_t version;                                   /* 1 */
    /* page: "wifi", "network", "display", "system", "devices", "battery", "colours", "personalization", "apps", "accounts", "time", "security", "developer" or "about". "wifi:<network name>" opens the Wi-Fi page with that network chosen and its password form ready (a name of up to 32 characters). */
    int (*open)(const char *page);
} purr_cc_settings_t;

/* -------------------------------------------------------------------- link */
/* The proximity link (Modules/proximity, plan1.md "Pivot"): nearby devices, pairing, and messages on the channels of an encrypted session. What the system Settings used to hold now lives in an
 * app (Nodes). A dangerous permission like `radio` ("link", Permissions/SPEC.md): the first call answers PURR_LINK_ASK until the user decides, then the app gets PURR_APPEV_PERM and calls again.
 * The pairing question itself (the six digits both devices show) stays in the system. */
#define PURR_LINK_OK      0
#define PURR_LINK_BAD    -1
#define PURR_LINK_DENIED -2
#define PURR_LINK_ASK    -3
#define PURR_LINK_NONE   -4     /* there is no proximity driver on this device */

#define PURR_CC_LINK_ROLE_SETUP 0x20    /* the device asks to be set up (it has no account yet) */
#define PURR_CC_LINK_CH_CONTROL  0      /* the system's own (Wi-Fi handover, keep-alives): send() refuses it to apps */
#define PURR_CC_LINK_CH_TERMINAL 2      /* the shell frames of the remote shell (Modules/vdisplay/purr_rdterm.h) */
#define PURR_CC_LINK_CH_SETUP    3      /* the remote setup messages (Modules/proximity/purr_px_setup.h) */
#define PURR_CC_LINK_OPT_PAIR_WINDOW 3  /* seconds a stranger may be asked to pair (the user opened "pair a new device"); 0 closes it */

typedef struct {
    uint8_t id[8];
    char name[17];
    uint8_t roles;              /* PURR_CC_LINK_ROLE_* and the others of purr_prox.h */
    uint8_t klass;
    int8_t rssi;                /* dBm, smoothed; -127 when unknown */
    uint8_t paired;
    uint8_t close;              /* brought close, strong for a moment */
    uint8_t online;             /* heard within the last few seconds */
    uint8_t session;            /* a secure session is up */
    uint8_t via;                /* 1 radio link, 2 network */
    uint32_t ip;                /* 0 for a device heard only over the radio (a node) */
} purr_cc_link_peer_t;

typedef struct {
    uint32_t version;                                                           /* 1 */
    int  (*present)(void);                                                      /* 1 when the proximity driver is loaded */
    int  (*self)(uint8_t id[8], char name[17]);                                 /* this device's id and name */
    int  (*nearby)(purr_cc_link_peer_t *out, int max);                          /* devices heard lately, paired or not: how many (may be more than max), or < 0 */
    int  (*paired)(purr_cc_link_peer_t *out, int max);                          /* the paired devices, heard or not */
    int  (*pair)(const uint8_t id[8]);                                          /* starts pairing: the system shows the six digits; the device shows up as paired when it is done */
    int  (*forget)(const uint8_t id[8]);                                        /* 1 if it was paired */
    int  (*connect)(const uint8_t id[8]);                                       /* opens a secure session to a paired device; the peer's `session` flag says when it is up */
    int  (*send)(const uint8_t id[8], int channel, const uint8_t *data, size_t len);   /* one message on a channel of a session that is up */
    int  (*recv)(const uint8_t id[8], int *channel, uint8_t *buf, size_t cap);         /* one message (its length), 0 if none waits, < 0 on error */
    int  (*option)(int opt, int value);
} purr_cc_link_t;

#ifdef __cplusplus
}
#endif

#endif /* PURR_CATCALLS_H */
