/* purr_uidesc.h - an app's UI as a description (plan6.md, "apps as daemons with a UI description"). An app that serves data (rows, records) does not draw: it ships one or more descriptions,
 * one per UI profile ("default", "ipod", "ipod-mini", ...), and the shell that runs paints the screens in its own look. The description is compiled at build time by purrstrap (scripts/uidesc.py)
 * into the small binary below and compiled into the app; this file is the reader (bounds-checked: a damaged blob is refused, never trusted) and the template expander. Plain C, no libc beyond string.h.
 *
 * Layout (little endian): header {magic 'PUID', version u16, screens u16, strings offset u32, strings size u32}, then one 30 byte record per screen:
 *   id u16, kind u8, flags u8, then thirteen string offsets (u16, 0xFFFF = none): title source row_title row_sub row_badge row_icon row_value tap actions send hint back links
 * and the string table (NUL terminated strings). A template is text with {field} marks that the shell fills from a record the app's view gave. */
#ifndef PURR_UIDESC_H
#define PURR_UIDESC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_UID_MAGIC    0x44495550u        /* "PUID" */
#define PURR_UID_VERSION  1                  /* no form screen: header 16, record 30 */
#define PURR_UID_VERSION_FORM 2              /* header 24 (+ elements offset u32, elements count u16, pad u16), record 34 (+ first element u16, element count u16), element table before the strings */
#define PURR_UID_HDR      16
#define PURR_UID_REC      30
#define PURR_UID_HDR2     24
#define PURR_UID_REC2     34
#define PURR_UID_EREC     16
#define PURR_UID_MAX_ELEMS 64
#define PURR_UID_NONE     0xFFFF
#define PURR_UID_MAX_SCREENS 32

#define PURR_UID_LIST     1                  /* rows from a view */
#define PURR_UID_DETAIL   2                  /* one record, field by field */
#define PURR_UID_COMPOSE  3                  /* a text entry and a send action */
#define PURR_UID_CHAT     4                  /* rows from a view painted as message bubbles: row_title the text, row_badge "1" for a sent one, row_sub the link (its colour), row_value the time; a shell without bubbles paints it as a list */

#define PURR_UID_FORM     5                  /* an ordered list of elements (below), the shell paints each in its own look */

#define PURR_UID_OK        0
#define PURR_UID_E_SHORT  -1
#define PURR_UID_E_MAGIC  -2
#define PURR_UID_E_VERSION -3
#define PURR_UID_E_BOUNDS -4                 /* an offset or a size that does not fit the blob */
#define PURR_UID_E_UNTERMINATED -5           /* a string that does not end inside the blob */

/* The elements of a form screen. Element record (16 bytes): kind u8, flags u8, then seven string offsets: label key value tap opts a1 a2. What the slots hold per kind:
 *   section  label
 *   info     label, key (a bound value) or value (a template)
 *   link     label, value (shown at the right), tap ("open:screen" or "action:id")
 *   toggle   label, key (bool)
 *   choice   label, key, opts "a|b|c" (the key holds the index or the text; the shell paints a pick page)
 *   slider   label, key (int), opts "min|max|step"
 *   field    label, key (text), value = hint, opts = max length ("" = none), flags bit 0 = secret
 *   button   label, tap, flags bits 1-2 = style (0 normal, 1 primary, 2 danger)
 *   progress label, key (0..100)
 *   status   label, key (a line the app updates)
 *   list     label (the heading), key = source view, value = row_title, a1 = row_sub, a2 = row_value, opts = row_badge, tap
 * A key beginning "sys." is served by the system, any other by the app. */
#define PURR_UID_EL_SECTION 1
#define PURR_UID_EL_INFO    2
#define PURR_UID_EL_LINK    3
#define PURR_UID_EL_TOGGLE  4
#define PURR_UID_EL_CHOICE  5
#define PURR_UID_EL_SLIDER  6
#define PURR_UID_EL_FIELD   7
#define PURR_UID_EL_BUTTON  8
#define PURR_UID_EL_PROGRESS 9
#define PURR_UID_EL_STATUS  10
#define PURR_UID_EL_LIST    11
#define PURR_UID_EF_SECRET 0x01
#define PURR_UID_EF_STYLE(f) (((f) >> 1) & 3)

typedef struct {
    uint8_t kind, flags;
    const char *label, *key, *value, *tap, *opts, *a1, *a2;     /* NULL when none */
} purr_uid_elem_t;

typedef struct {
    const uint8_t *b;
    uint32_t n;
    uint16_t nscreens;
    uint32_t soff, ssize;
    uint8_t rec;                             /* the record size of this version */
    uint32_t eoff;                           /* element table (0 in version 1) */
    uint16_t nelems;
} purr_uid_t;

typedef struct {
    const char *id;
    uint8_t kind, flags;
    uint16_t first_elem, nelem;              /* a form screen: its elements are first_elem .. first_elem + nelem - 1 (0, 0 for any other screen) */
    const char *title, *source, *row_title, *row_sub, *row_badge, *row_icon, *row_value, *tap, *actions, *send, *hint, *back, *links;   /* NULL when the description has none; links is "Label|tap;Label|tap": rows after the list */
} purr_uid_screen_t;

int purr_uid_open(purr_uid_t *d, const uint8_t *blob, uint32_t n);
int purr_uid_screen(const purr_uid_t *d, int i, purr_uid_screen_t *out);       /* 0, or a PURR_UID_E_* */
int purr_uid_elem(const purr_uid_t *d, const purr_uid_screen_t *s, int i, purr_uid_elem_t *out);   /* the i-th element of a form screen: 0, or a PURR_UID_E_BOUNDS-like error (<0) */
/* Piece i of an "a|b|c" list (choice options, slider "min|max|step"): the length written (0 when there is no such piece); NUL terminated, cut at cap - 1. */
size_t purr_uid_piece(const char *list, int i, char *out, size_t cap);
int purr_uid_pieces(const char *list);                                          /* how many pieces (0 for NULL or "") */
int purr_uid_find(const purr_uid_t *d, const char *id, purr_uid_screen_t *out); /* the index, or -1 */

/* A record gives its fields by name: write the value into out (cap bytes) and return 0, or return -1 for a field it does not have (it expands to nothing). */
typedef int (*purr_uid_field_fn)(void *ctx, const char *name, char *out, size_t cap);
/* Fills the {field} marks of a template; "{{" and "}}" are literal braces. Returns the length written (always NUL terminated, cut at cap - 1). A NULL template gives "". */
size_t purr_uid_expand(const char *tpl, purr_uid_field_fn get, void *ctx, char *out, size_t cap);

/* What a tap does: "open:<screen>" or "open:<screen>?<args>" (args are a template too: "id={id}"), or "action:<id>" or "action:<id>?<args>". 0 with the parts, or -1 for anything else. */
#define PURR_UID_TAP_NONE   0
#define PURR_UID_TAP_OPEN   1
#define PURR_UID_TAP_ACTION 2
int purr_uid_tap(const char *tap, char *target, size_t tcap, char *args, size_t acap);   /* the PURR_UID_TAP_* kind, or -1 */

#ifdef __cplusplus
}
#endif

#endif
