/* purr_keys.c - see purr_keys.h. */
#include "purr_keys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void purr_keys_init(purr_keys_t *r)
{
    memset(r, 0, sizeof(*r));
}

static int name_ok(const char *n)
{
    size_t len = strnlen(n, PURR_KEY_NAME_MAX);
    if (len == 0 || len >= PURR_KEY_NAME_MAX) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) {
            return 0;
        }
    }
    return n[0] != '.' && n[len - 1] != '.' && strstr(n, "..") == NULL;
}

static int app_id_ok(const char *id)
{
    size_t len = id != NULL ? strnlen(id, 24) : 0;
    if (len == 0 || len >= 24) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return 0;
        }
    }
    return 1;
}

static int find_index(const purr_keys_t *r, const char *name)
{
    for (int i = 0; i < r->count; i++) {
        if (strcmp(r->names[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

int purr_keys_register(purr_keys_t *r, const purr_key_def_t *def, const char *owner_app)
{
    if (def == NULL || def->name == NULL || !name_ok(def->name) || def->get == NULL) {
        return PURR_KEY_E_BADNAME;
    }
    char prefix[40];
    if (owner_app == NULL) {
        snprintf(prefix, sizeof(prefix), "sys.");
    } else {
        if (!app_id_ok(owner_app)) {
            return PURR_KEY_E_BADNAME;
        }
        snprintf(prefix, sizeof(prefix), "app.%s.", owner_app);
    }
    if (strncmp(def->name, prefix, strlen(prefix)) != 0 || strlen(def->name) == strlen(prefix)) {
        return PURR_KEY_E_BADNAME;                       /* outside the namespace of whoever registers it */
    }
    switch (def->type) {
    case PURR_KT_BOOL:
    case PURR_KT_TEXT:
        break;
    case PURR_KT_INT:
        if (def->min >= def->max) {
            return PURR_KEY_E_BADVAL;
        }
        break;
    case PURR_KT_CHOICE:
        if (def->nchoices < 2) {
            return PURR_KEY_E_BADVAL;
        }
        break;
    default:
        return PURR_KEY_E_BADVAL;
    }
    if (!(def->flags & PURR_KF_READONLY) && def->set == NULL) {
        return PURR_KEY_E_BADVAL;                        /* a key that can be set needs something to set it with */
    }
    if (find_index(r, def->name) >= 0) {
        return PURR_KEY_E_DUP;
    }
    if (r->count >= PURR_KEYS_MAX) {
        return PURR_KEY_E_FULL;
    }
    int i = r->count++;
    r->keys[i] = *def;
    snprintf(r->names[i], sizeof(r->names[i]), "%s", def->name);
    r->keys[i].name = r->names[i];
    snprintf(r->owner[i], sizeof(r->owner[i]), "%s", owner_app != NULL ? owner_app : "");
    return PURR_KEY_OK;
}

void purr_keys_unregister_app(purr_keys_t *r, const char *app_id)
{
    if (app_id == NULL || app_id[0] == '\0') {
        return;
    }
    for (int i = 0; i < r->count;) {
        if (strcmp(r->owner[i], app_id) == 0) {
            int last = r->count - 1;
            if (i != last) {
                r->keys[i] = r->keys[last];
                memcpy(r->names[i], r->names[last], sizeof(r->names[i]));
                memcpy(r->owner[i], r->owner[last], sizeof(r->owner[i]));
                r->keys[i].name = r->names[i];
            }
            r->count--;
        } else {
            i++;
        }
    }
}

const purr_key_def_t *purr_keys_find(const purr_keys_t *r, const char *name)
{
    int i = name != NULL ? find_index(r, name) : -1;
    return i >= 0 ? &r->keys[i] : NULL;
}

/* May this caller use the key at all (read or write)? An app reaches only its own keys and the system's keys that its permissions allow. */
static int may_touch(const purr_keys_t *r, int i, const purr_key_caller_t *who)
{
    if (who == NULL) {
        return 0;
    }
    if (who->is_system) {
        return 1;
    }
    if (who->app_id == NULL) {
        return 0;
    }
    if (r->owner[i][0] != '\0') {
        return strcmp(r->owner[i], who->app_id) == 0;           /* an app's keys belong to that app */
    }
    if (r->keys[i].perm < 0) {
        return 0;                                               /* a system key no permission opens is the system's alone */
    }
    return who->perm_ok != NULL && who->perm_ok(who->ctx, r->keys[i].perm) == 1;
}

int purr_keys_can_set(const purr_keys_t *r, const purr_key_caller_t *who, const char *name)
{
    int i = name != NULL ? find_index(r, name) : -1;
    if (i < 0 || !may_touch(r, i, who) || (r->keys[i].flags & PURR_KF_READONLY)) {
        return 0;
    }
    return !(r->keys[i].flags & PURR_KF_ADMIN) || who->is_system || who->is_admin;
}

int purr_keys_get(purr_keys_t *r, const purr_key_caller_t *who, const char *name, char *out, size_t cap)
{
    int i = name != NULL ? find_index(r, name) : -1;
    if (i < 0) {
        return PURR_KEY_E_NOKEY;
    }
    const purr_key_def_t *d = &r->keys[i];
    if (!may_touch(r, i, who)) {
        return PURR_KEY_E_DENIED;
    }
    if (((d->flags & PURR_KF_SECRET) && !who->is_system) || ((d->flags & PURR_KF_ADMIN_READ) && !who->is_system && !who->is_admin)) {
        return PURR_KEY_E_DENIED;
    }
    if (cap == 0) {
        return PURR_KEY_E_IO;
    }
    out[0] = '\0';
    return d->get(d->ctx, out, cap) == 0 ? PURR_KEY_OK : PURR_KEY_E_IO;
}

static int parse_int(const char *s, long *v)
{
    char *end;
    if (s[0] == '\0') {
        return -1;
    }
    *v = strtol(s, &end, 10);
    return *end == '\0' ? 0 : -1;
}

int purr_keys_normalize(const purr_key_def_t *d, const char *value, char *out, size_t cap)
{
    if (value == NULL || cap < 2) {
        return PURR_KEY_E_BADVAL;
    }
    long v;
    switch (d->type) {
    case PURR_KT_BOOL:
        if (strcmp(value, "1") == 0 || strcmp(value, "true") == 0) {
            snprintf(out, cap, "1");
        } else if (strcmp(value, "0") == 0 || strcmp(value, "false") == 0) {
            snprintf(out, cap, "0");
        } else {
            return PURR_KEY_E_BADVAL;
        }
        return PURR_KEY_OK;
    case PURR_KT_INT: {
        long step = d->step > 0 ? d->step : 1;
        if (parse_int(value, &v) != 0 || v < d->min || v > d->max || (v - d->min) % step != 0) {
            return PURR_KEY_E_BADVAL;
        }
        snprintf(out, cap, "%ld", v);
        return PURR_KEY_OK;
    }
    case PURR_KT_CHOICE:
        if (parse_int(value, &v) != 0 || v < 0 || v >= d->nchoices) {
            return PURR_KEY_E_BADVAL;
        }
        snprintf(out, cap, "%ld", v);
        return PURR_KEY_OK;
    case PURR_KT_TEXT: {
        size_t max = d->maxlen != 0 ? d->maxlen : 63;
        size_t n = strnlen(value, PURR_KEY_VALUE_MAX);
        if (n > max || n >= cap || n >= PURR_KEY_VALUE_MAX) {
            return PURR_KEY_E_BADVAL;
        }
        for (size_t k = 0; k < n; k++) {
            if ((unsigned char)value[k] < 0x20 || value[k] == 0x7F) {
                return PURR_KEY_E_BADVAL;
            }
        }
        memcpy(out, value, n + 1);
        return PURR_KEY_OK;
    }
    }
    return PURR_KEY_E_BADVAL;
}

int purr_keys_set(purr_keys_t *r, const purr_key_caller_t *who, const char *name, const char *value)
{
    int i = name != NULL ? find_index(r, name) : -1;
    if (i < 0) {
        return PURR_KEY_E_NOKEY;
    }
    const purr_key_def_t *d = &r->keys[i];
    if (!may_touch(r, i, who)) {
        return PURR_KEY_E_DENIED;
    }
    if (d->flags & PURR_KF_READONLY) {
        return PURR_KEY_E_READONLY;
    }
    if ((d->flags & PURR_KF_ADMIN) && !who->is_system && !who->is_admin) {
        return PURR_KEY_E_DENIED;
    }
    char norm[PURR_KEY_VALUE_MAX];
    int rc = purr_keys_normalize(d, value, norm, sizeof(norm));
    if (rc != PURR_KEY_OK) {
        return rc;
    }
    if (d->set(d->ctx, norm) != 0) {
        return PURR_KEY_E_IO;
    }
    purr_keys_changed(r, name);
    return PURR_KEY_OK;
}

void purr_keys_changed(purr_keys_t *r, const char *name)
{
    int i = name != NULL ? find_index(r, name) : -1;
    if (i < 0) {
        return;
    }
    char value[PURR_KEY_VALUE_MAX];
    value[0] = '\0';
    if (!(r->keys[i].flags & PURR_KF_SECRET)) {
        if (r->keys[i].get(r->keys[i].ctx, value, sizeof(value)) != 0) {
            value[0] = '\0';
        }
    }
    for (int s = 0; s < PURR_KEYS_SUBS; s++) {
        if (r->subs[s].used && strncmp(name, r->subs[s].prefix, strlen(r->subs[s].prefix)) == 0) {
            r->subs[s].fn(r->subs[s].ctx, name, value);
        }
    }
}

int purr_keys_subscribe(purr_keys_t *r, const char *prefix, purr_key_sub_fn fn, void *ctx)
{
    if (fn == NULL || prefix == NULL || strlen(prefix) >= PURR_KEY_NAME_MAX) {
        return PURR_KEY_E_BADNAME;
    }
    for (int s = 0; s < PURR_KEYS_SUBS; s++) {
        if (!r->subs[s].used) {
            snprintf(r->subs[s].prefix, sizeof(r->subs[s].prefix), "%s", prefix);
            r->subs[s].fn = fn;
            r->subs[s].ctx = ctx;
            r->subs[s].used = 1;
            return PURR_KEY_OK;
        }
    }
    return PURR_KEY_E_FULL;
}

void purr_keys_unsubscribe(purr_keys_t *r, purr_key_sub_fn fn, void *ctx)
{
    for (int s = 0; s < PURR_KEYS_SUBS; s++) {
        if (r->subs[s].used && r->subs[s].fn == fn && r->subs[s].ctx == ctx) {
            r->subs[s].used = 0;
        }
    }
}
