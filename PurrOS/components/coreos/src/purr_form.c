/* purr_form.c - see purr_form.h. */
#include "purr_form.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The full key name of an element's key: "sys.*" as written, anything else is the app's own. */
static int full_key(const purr_form_t *f, const char *key, char *out, size_t cap)
{
    if (key == NULL) {
        return -1;
    }
    int n = strncmp(key, "sys.", 4) == 0 ? snprintf(out, cap, "%s", key) : snprintf(out, cap, "app.%s.%s", f->app_id, key);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

static void copy(char *dst, size_t cap, const char *src)
{
    snprintf(dst, cap, "%s", src != NULL ? src : "");
}

int purr_form_open(purr_form_t *f, const purr_uid_t *d, const char *screen_id, purr_keys_t *keys, const purr_key_caller_t *who, const char *app_id)
{
    memset(f, 0, sizeof(*f));
    if (purr_uid_find(d, screen_id, &f->screen) < 0 || f->screen.kind != PURR_UID_FORM) {
        return -1;
    }
    f->d = d;
    f->keys = keys;
    f->who = *who;
    copy(f->app_id, sizeof(f->app_id), app_id);
    return 0;
}

static int read_value(const purr_form_t *f, const char *key, char *out, size_t cap)
{
    char name[PURR_KEY_NAME_MAX];
    out[0] = '\0';
    if (full_key(f, key, name, sizeof(name)) != 0) {
        return -1;
    }
    return purr_keys_get(f->keys, &f->who, name, out, cap);
}

/* May the caller change this key? (Not whether a value is valid: the registry decides that.) */
static int writable(const purr_form_t *f, const char *key)
{
    char name[PURR_KEY_NAME_MAX];
    return full_key(f, key, name, sizeof(name)) == 0 && purr_keys_can_set(f->keys, &f->who, name);
}

int purr_form_rows(const purr_form_t *f, purr_form_row_t *rows, int max)
{
    int n = 0;
    for (int i = 0; i < f->screen.nelem && n < max && n < PURR_FORM_MAX_ROWS; i++) {
        purr_uid_elem_t e;
        if (purr_uid_elem(f->d, &f->screen, i, &e) != 0) {
            continue;
        }
        purr_form_row_t *r = &rows[n++];
        memset(r, 0, sizeof(*r));
        r->kind = e.kind;
        r->element = (int16_t)i;
        r->enabled = 1;
        copy(r->label, sizeof(r->label), e.label);
        char v[PURR_KEY_VALUE_MAX];
        v[0] = '\0';
        const purr_key_def_t *def = NULL;
        if (e.key != NULL && e.kind != PURR_UID_EL_LIST) {
            char name[PURR_KEY_NAME_MAX];
            if (full_key(f, e.key, name, sizeof(name)) == 0) {
                def = purr_keys_find(f->keys, name);
            }
            read_value(f, e.key, v, sizeof(v));
        }
        switch (e.kind) {
        case PURR_UID_EL_SECTION:
            break;
        case PURR_UID_EL_INFO:
        case PURR_UID_EL_STATUS:
            copy(r->value, sizeof(r->value), e.key != NULL ? v : e.value);
            break;
        case PURR_UID_EL_LINK:
            r->focusable = 1;
            r->chevron = 1;
            copy(r->value, sizeof(r->value), e.key != NULL ? v : e.value);
            break;
        case PURR_UID_EL_TOGGLE:
            r->focusable = 1;
            r->on = strcmp(v, "1") == 0;
            r->enabled = writable(f, e.key);
            break;
        case PURR_UID_EL_CHOICE: {
            r->focusable = 1;
            r->chevron = 1;
            r->enabled = writable(f, e.key);
            int idx = atoi(v);
            purr_uid_piece(e.opts, idx, r->value, sizeof(r->value));
            r->pos = idx;
            break;
        }
        case PURR_UID_EL_SLIDER: {
            r->focusable = 1;
            r->enabled = writable(f, e.key);
            r->pos = atoi(v);
            r->min = def != NULL ? def->min : 0;
            r->max = def != NULL ? def->max : 100;
            snprintf(r->value, sizeof(r->value), "%d", (int)r->pos);
            break;
        }
        case PURR_UID_EL_FIELD:
            r->focusable = 1;
            r->chevron = 1;
            r->enabled = writable(f, e.key);
            r->secret = (e.flags & PURR_UID_EF_SECRET) != 0;
            if (v[0] == '\0') {
                r->empty = 1;
                copy(r->value, sizeof(r->value), e.value);               /* the hint */
            } else if (r->secret) {
                size_t k = strlen(v) < sizeof(r->value) - 1 ? strlen(v) : sizeof(r->value) - 1;
                memset(r->value, '*', k);
                r->value[k] = '\0';
            } else {
                copy(r->value, sizeof(r->value), v);
            }
            break;
        case PURR_UID_EL_BUTTON:
            r->focusable = 1;
            r->style = PURR_UID_EF_STYLE(e.flags);
            break;
        case PURR_UID_EL_PROGRESS:
            r->pos = atoi(v);
            r->min = 0;
            r->max = 100;
            break;
        case PURR_UID_EL_LIST:
            copy(r->value, sizeof(r->value), e.key);                     /* the source view: the shell expands the rows */
            break;
        }
    }
    return n;
}

int purr_form_activate(purr_form_t *f, int element, purr_form_act_t *out)
{
    purr_uid_elem_t e;
    memset(out, 0, sizeof(*out));
    if (purr_uid_elem(f->d, &f->screen, element, &e) != 0) {
        return PURR_FORM_NONE;
    }
    switch (e.kind) {
    case PURR_UID_EL_TOGGLE: {
        if (!writable(f, e.key)) {
            return out->type = PURR_FORM_DENIED;
        }
        char v[PURR_KEY_VALUE_MAX];
        read_value(f, e.key, v, sizeof(v));
        return out->type = purr_form_adjust(f, element, strcmp(v, "1") == 0 ? -1 : 1);
    }
    case PURR_UID_EL_CHOICE:
    case PURR_UID_EL_FIELD:
        if (!writable(f, e.key)) {
            return out->type = PURR_FORM_DENIED;
        }
        full_key(f, e.key, out->key, sizeof(out->key));
        if (e.kind == PURR_UID_EL_CHOICE) {
            char v[PURR_KEY_VALUE_MAX];
            read_value(f, e.key, v, sizeof(v));
            out->nchoices = purr_uid_pieces(e.opts);
            out->current = atoi(v);
            return out->type = PURR_FORM_PICK;
        }
        return out->type = PURR_FORM_EDIT;
    case PURR_UID_EL_LINK:
    case PURR_UID_EL_BUTTON: {
        int k = purr_uid_tap(e.tap, out->target, sizeof(out->target), out->args, sizeof(out->args));
        return out->type = k == PURR_UID_TAP_OPEN ? PURR_FORM_OPEN : k == PURR_UID_TAP_ACTION ? PURR_FORM_ACTION : PURR_FORM_NONE;
    }
    default:
        return PURR_FORM_NONE;
    }
}

static int set_key(purr_form_t *f, const char *key, const char *value)
{
    char name[PURR_KEY_NAME_MAX];
    if (full_key(f, key, name, sizeof(name)) != 0) {
        return PURR_FORM_DENIED;
    }
    return purr_keys_set(f->keys, &f->who, name, value) == PURR_KEY_OK ? PURR_FORM_CHANGED : PURR_FORM_DENIED;
}

int purr_form_adjust(purr_form_t *f, int element, int dir)
{
    purr_uid_elem_t e;
    if (purr_uid_elem(f->d, &f->screen, element, &e) != 0 || (dir != -1 && dir != 1)) {
        return PURR_FORM_NONE;
    }
    char v[PURR_KEY_VALUE_MAX];
    if (e.kind == PURR_UID_EL_TOGGLE) {
        return set_key(f, e.key, dir > 0 ? "1" : "0");
    }
    if (e.kind == PURR_UID_EL_SLIDER) {
        char lo[12], hi[12], st[12];
        purr_uid_piece(e.opts, 0, lo, sizeof(lo));
        purr_uid_piece(e.opts, 1, hi, sizeof(hi));
        purr_uid_piece(e.opts, 2, st, sizeof(st));
        long min = atol(lo), max = atol(hi), step = atol(st) > 0 ? atol(st) : 1;
        read_value(f, e.key, v, sizeof(v));
        long x = atol(v) + dir * step;
        x = x < min ? min : x > max ? max : x;
        snprintf(v, sizeof(v), "%ld", x);
        return set_key(f, e.key, v);
    }
    return PURR_FORM_NONE;
}

size_t purr_form_option(const purr_form_t *f, int element, int i, char *out, size_t cap)
{
    purr_uid_elem_t e;
    if (cap > 0) {
        out[0] = '\0';
    }
    if (purr_uid_elem(f->d, &f->screen, element, &e) != 0 || e.kind != PURR_UID_EL_CHOICE) {
        return 0;
    }
    return purr_uid_piece(e.opts, i, out, cap);
}

int purr_form_pick(purr_form_t *f, int element, int index)
{
    purr_uid_elem_t e;
    char v[12];
    if (purr_uid_elem(f->d, &f->screen, element, &e) != 0 || e.kind != PURR_UID_EL_CHOICE) {
        return PURR_FORM_NONE;
    }
    snprintf(v, sizeof(v), "%d", index);
    return set_key(f, e.key, v);
}

int purr_form_commit(purr_form_t *f, int element, const char *text)
{
    purr_uid_elem_t e;
    if (purr_uid_elem(f->d, &f->screen, element, &e) != 0 || e.kind != PURR_UID_EL_FIELD) {
        return PURR_FORM_NONE;
    }
    return set_key(f, e.key, text);
}
