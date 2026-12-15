/*
 * purr_keys.h - the key registry (plan1.md, "1.2 design" D5): the one place where a value that a screen shows or changes (a switch, a slider, a field, a status line) is named,
 * typed, guarded and observed. A form screen binds each element to a key (purr_uidesc.h, elements); the system serves its keys (`sys.net.wifi.enabled`, `sys.display.brightness`),
 * an app serves its own (`app.<id>.<name>`). The registry checks who may read or change each key and that a value fits its type before the provider ever sees it, tells subscribers
 * when a value changes, and refuses a name outside the namespace of whoever registers it. Plain C, no ESP-IDF, host-tested.
 *
 * Types: bool ("0" or "1"; "true" and "false" are accepted and written as 0 and 1), int (decimal, min..max, a multiple of step above min), text (at most maxlen characters, no control
 * characters), choice (the index of one of nchoices options, in decimal). A key is read and written as text, so the one interface serves a switch, a slider and a field alike.
 */
#ifndef PURR_KEYS_H
#define PURR_KEYS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_KEYS_MAX      96
#define PURR_KEYS_SUBS     16
#define PURR_KEY_NAME_MAX  48
#define PURR_KEY_VALUE_MAX 96

#define PURR_KT_BOOL   0
#define PURR_KT_INT    1
#define PURR_KT_TEXT   2
#define PURR_KT_CHOICE 3

#define PURR_KF_READONLY   0x01          /* a status the provider owns: nobody sets it */
#define PURR_KF_SECRET     0x02          /* a password or a key: only the system reads it, and subscribers are told "changed" with an empty value */
#define PURR_KF_ADMIN      0x04          /* only an administrator (or the system) changes it */
#define PURR_KF_ADMIN_READ 0x08          /* only an administrator (or the system) reads it */

#define PURR_KEY_OK         0
#define PURR_KEY_E_NOKEY   -1
#define PURR_KEY_E_DENIED  -2
#define PURR_KEY_E_BADVAL  -3
#define PURR_KEY_E_READONLY -4
#define PURR_KEY_E_FULL    -5
#define PURR_KEY_E_BADNAME -6
#define PURR_KEY_E_DUP     -7
#define PURR_KEY_E_IO      -8

typedef int (*purr_key_get_fn)(void *ctx, char *out, size_t cap);       /* writes the value as text; 0, or nonzero for "cannot read now" */
typedef int (*purr_key_set_fn)(void *ctx, const char *value);           /* applies a value the registry has validated; 0, or nonzero for "could not" */

typedef struct {
    const char *name;                    /* "sys.<...>" or "app.<id>.<...>": lower case letters, digits, '.', '_' and '-' */
    uint8_t type, flags;
    int8_t perm;                         /* PURR_PERM_* an app must hold to use the key, -1 for none (purr_perm.h) */
    int32_t min, max, step;              /* int keys: step 0 counts as 1 */
    uint8_t nchoices;                    /* choice keys */
    uint8_t maxlen;                      /* text keys: 0 counts as 63 */
    purr_key_get_fn get;
    purr_key_set_fn set;                 /* NULL on a read-only key */
    void *ctx;
} purr_key_def_t;

/* Who is asking. The system (the shell, a provider acting for the user) sets is_system; an app has its id and what the permission table says it may do. */
typedef struct {
    int is_system;
    int is_admin;                        /* the signed-in user is an administrator */
    const char *app_id;                  /* NULL for the system */
    int (*perm_ok)(void *ctx, int perm); /* may this app use this permission now (1 yes, 0 no); NULL: no app holds any */
    void *ctx;
} purr_key_caller_t;

typedef void (*purr_key_sub_fn)(void *ctx, const char *name, const char *value);

typedef struct {
    purr_key_def_t keys[PURR_KEYS_MAX];
    char names[PURR_KEYS_MAX][PURR_KEY_NAME_MAX];
    char owner[PURR_KEYS_MAX][24];       /* the app id that registered the key, "" for the system */
    int count;
    struct { char prefix[PURR_KEY_NAME_MAX]; purr_key_sub_fn fn; void *ctx; int used; } subs[PURR_KEYS_SUBS];
} purr_keys_t;

void purr_keys_init(purr_keys_t *r);

/* Registers a key. owner_app is the app id registering it (its names must start "app.<id>."), or NULL for the system ("sys."). A bool needs no extra fields; an int needs min < max; a choice
 * needs nchoices >= 2. The definition is copied; its name too. */
int purr_keys_register(purr_keys_t *r, const purr_key_def_t *def, const char *owner_app);
/* Removes every key an app registered (when it stops). */
void purr_keys_unregister_app(purr_keys_t *r, const char *app_id);

int purr_keys_get(purr_keys_t *r, const purr_key_caller_t *who, const char *name, char *out, size_t cap);
int purr_keys_set(purr_keys_t *r, const purr_key_caller_t *who, const char *name, const char *value);
/* Would purr_keys_set accept this caller for this key (it exists, the caller may touch it, it is not read-only, an admin-only key has an admin)? The value is not looked at. A shell
 * dims a row when this is 0. */
int purr_keys_can_set(const purr_keys_t *r, const purr_key_caller_t *who, const char *name);
/* The key's definition (for a shell that paints it: the type, range, choices), or NULL. Readable by anyone; it holds no value. */
const purr_key_def_t *purr_keys_find(const purr_keys_t *r, const char *name);

/* Tells whoever subscribed to this name that it changed. A provider calls this when its own value changes (a scan finished, the link dropped); a successful purr_keys_set calls it too. */
void purr_keys_changed(purr_keys_t *r, const char *name);
/* prefix "" matches every key; "sys.net." matches the ones under it. Returns 0, or PURR_KEY_E_FULL. */
int purr_keys_subscribe(purr_keys_t *r, const char *prefix, purr_key_sub_fn fn, void *ctx);
void purr_keys_unsubscribe(purr_keys_t *r, purr_key_sub_fn fn, void *ctx);

/* Whether `value` fits the key's type, and the form it is stored in ("1" for "true"). 0 or PURR_KEY_E_BADVAL. */
int purr_keys_normalize(const purr_key_def_t *def, const char *value, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
