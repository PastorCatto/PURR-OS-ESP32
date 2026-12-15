/*
 * purr_form.h - the form model (plan1.md D5, plan6.md): what a shell paints for a `form` screen, and what a tap, a key or a slide on a row does, with no drawing in it. It turns the
 * elements of a description (purr_uidesc.h) and the values behind their keys (purr_keys.h) into a flat list of rows; a shell maps each row kind to its own widget (the iPod shell to
 * grouped rows with a switch at the right, another shell to its own look) and sends the user's input back here. All the rules (which row can take focus, what a tap does, how far a slider
 * moves, what a secret shows) are in one place, written once, and host-tested. Plain C, no ESP-IDF, no LVGL.
 *
 * A key without the "sys." prefix is the app's own: an element of app `notes` that names `title` is the key `app.notes.title`.
 */
#ifndef PURR_FORM_H
#define PURR_FORM_H

#include <stddef.h>
#include <stdint.h>

#include "purr_keys.h"
#include "purr_uidesc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_FORM_MAX_ROWS 64
#define PURR_FORM_TEXT     48

typedef struct {
    uint8_t kind;                        /* PURR_UID_EL_* of the element this row comes from */
    uint8_t focusable;                   /* a section header, an info line, a status line and a list placeholder are not */
    uint8_t on;                          /* toggle: the switch is on */
    uint8_t style;                       /* button: 0 normal, 1 primary, 2 danger */
    uint8_t secret;                      /* field: the value is hidden */
    uint8_t chevron;                     /* the row opens something (link, choice, field) */
    uint8_t enabled;                     /* 0 when the key is read-only or the caller may not change it (shown dimmed, does nothing) */
    int16_t element;                     /* index in the screen's elements */
    int32_t pos, min, max;               /* slider and progress: the position and the range (progress is 0 to 100) */
    char label[PURR_FORM_TEXT];
    char value[PURR_FORM_TEXT];          /* what shows at the right (or the hint of an empty field, which `empty` marks) */
    uint8_t empty;                       /* field: the value is empty, `value` holds the hint */
} purr_form_row_t;

typedef struct {
    const purr_uid_t *d;
    purr_uid_screen_t screen;
    purr_keys_t *keys;
    purr_key_caller_t who;
    char app_id[24];                     /* the app whose keys a name without "sys." means */
} purr_form_t;

/* Opens the form of screen `screen_id`. 0, or -1 when there is no such screen or it is not a form. */
int purr_form_open(purr_form_t *f, const purr_uid_t *d, const char *screen_id, purr_keys_t *keys, const purr_key_caller_t *who, const char *app_id);
/* Fills rows (at most max) from the elements and the current values; returns how many. A key that cannot be read leaves its row with an empty value. */
int purr_form_rows(const purr_form_t *f, purr_form_row_t *rows, int max);

/* What the shell does next after an input. */
#define PURR_FORM_NONE    0              /* nothing */
#define PURR_FORM_CHANGED 1              /* a value changed: build the rows again */
#define PURR_FORM_OPEN    2              /* open the screen `target` with `args` */
#define PURR_FORM_ACTION  3              /* run the app action `target` with `args` */
#define PURR_FORM_PICK    4              /* show the options of choice `key` (purr_form_option) and call purr_form_pick with the one chosen */
#define PURR_FORM_EDIT    5              /* open the text page for field `key`; call purr_form_commit with the text */
#define PURR_FORM_DENIED  6              /* the key refused (read-only, not allowed, not valid): say so */

typedef struct {
    int type;
    char target[32], args[48];           /* PURR_FORM_OPEN, PURR_FORM_ACTION */
    char key[PURR_KEY_NAME_MAX];         /* PURR_FORM_PICK, PURR_FORM_EDIT: the full key name */
    int nchoices;                        /* PURR_FORM_PICK */
    int current;                         /* PURR_FORM_PICK: the index now chosen */
} purr_form_act_t;

/* The user chose the row of element `element` (Enter, a tap). */
int purr_form_activate(purr_form_t *f, int element, purr_form_act_t *out);
/* Left (-1) or right (+1) on a slider moves it one step; on a toggle it sets off or on; elsewhere nothing. */
int purr_form_adjust(purr_form_t *f, int element, int dir);
/* The text of option i of the choice element (empty when there is none). */
size_t purr_form_option(const purr_form_t *f, int element, int i, char *out, size_t cap);
int purr_form_pick(purr_form_t *f, int element, int index);
int purr_form_commit(purr_form_t *f, int element, const char *text);

#ifdef __cplusplus
}
#endif

#endif
