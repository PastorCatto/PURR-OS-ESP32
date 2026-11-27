/*
 * contacts.c - Contacts as a daemon (plan6.md, "apps as daemons with a UI description"). It draws nothing: it serves the address book (the people, one person with their addresses) and does what the
 * shell tells it (add, rename, favourite, set an address, remove, start a conversation). How it looks is in the toml files of ui/. The old version that drew its own windows is
 * legacy/contacts_v2.c. No libc.
 */
#include <stddef.h>
#include <stdint.h>

#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "purr_runtime.h"

extern const purr_app_uidesc_t purr_app_ui_descs[];          /* ui_blobs.c, generated */
extern const unsigned purr_app_ui_desc_count;

#define NO_OPT __attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))
#define MAX_LIST 40

static const purr_app_env_t *s_env;
static const purr_cc_contacts_t *ct;
static const purr_cc_messaging_t *mq;
static int s_ct_ok;

NO_OPT static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
NO_OPT static int same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

NO_OPT static void put(char *dst, const char *src, int cap)
{
    int i = 0;
    while (src && src[i] && i < cap - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

NO_OPT static void append(char *dst, const char *src, int cap) { int n = slen(dst); put(dst + n, src, cap - n); }

NO_OPT static void append_num(char *dst, uint32_t v, int cap)
{
    char tmp[11], out[11];
    int n = 0, k = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v && n < 10);
    while (n > 0) {
        out[k++] = tmp[--n];
    }
    out[k] = '\0';
    append(dst, out, cap);
}

NO_OPT static void arg_get(const char *args, const char *name, char *out, int cap)
{
    int nl = slen(name);
    out[0] = '\0';
    for (const char *p = args; *p;) {
        int k = 0;
        while (k < nl && p[k] == name[k]) {
            k++;
        }
        if (k == nl && p[nl] == '=') {
            int i = 0;
            for (const char *v = p + nl + 1; *v && *v != '&' && i < cap - 1; v++) {
                out[i++] = *v;
            }
            out[i] = '\0';
            return;
        }
        while (*p && *p != '&') {
            p++;
        }
        if (*p == '&') {
            p++;
        }
    }
}

NO_OPT static uint32_t arg_num(const char *args, const char *name)
{
    char v[12];
    uint32_t n = 0;
    arg_get(args, name, v, sizeof(v));
    for (int i = 0; v[i] >= '0' && v[i] <= '9'; i++) {
        n = n * 10 + (uint32_t)(v[i] - '0');
    }
    return n;
}

NO_OPT static void line(char *out, int cap, const char *key, const char *val)
{
    append(out, key, cap);
    append(out, "=", cap);
    append(out, val, cap);
    append(out, "\n", cap);
}

/* the services' names for the lines of a card: the key if it is not one the service gave a name to */
NO_OPT static void svc_name(const char *key, char *out, int cap)
{
    purr_cc_msg_service_t sv;
    put(out, key, cap);
    for (int i = 0; mq != NULL && i < 4 && mq->services(i, &sv) == 1; i++) {
        if (same(sv.key, key)) {
            put(out, sv.name[0] ? sv.name : sv.key, cap);
            return;
        }
    }
}

/* ---------------------------------------------------------------- views */

NO_OPT static int people_count(const char *args)
{
    char f[24];
    purr_cc_contact_t c;
    int n = 0;
    arg_get(args, "filter", f, sizeof(f));
    while (n < MAX_LIST && ct->list(f, n, &c) == 1) {
        n++;
    }
    return n;
}

NO_OPT static int people_row(const char *args, int index, char *out, uint32_t cap)
{
    char f[24], num[12], sub[64];
    purr_cc_contact_t c;
    arg_get(args, "filter", f, sizeof(f));
    if (ct->list(f, index, &c) != 1) {
        return -1;
    }
    out[0] = '\0';
    num[0] = '\0';
    append_num(num, c.id, sizeof(num));
    line(out, (int)cap, "id", num);
    line(out, (int)cap, "name", c.name);
    sub[0] = '\0';
    for (int k = 0; k < c.naddr; k++) {
        if (k) append(sub, ", ", sizeof(sub));
        char sn[24];
        svc_name(c.a[k].service, sn, sizeof(sn));
        append(sub, sn, sizeof(sub));
    }
    line(out, (int)cap, "sub", sub[0] ? sub : "No messaging address");
    line(out, (int)cap, "fav", c.fav ? "1" : "0");
    return slen(out);
}

/* one person: the name, whether a favourite, one line per address (the service's name on the left) */
NO_OPT static int person_row(const char *args, char *out, uint32_t cap)
{
    purr_cc_contact_t c;
    uint32_t id = arg_num(args, "id");
    if (id == 0 || ct->get(id, &c) != 1) {
        return -1;
    }
    out[0] = '\0';
    line(out, (int)cap, "name", c.name);
    line(out, (int)cap, "favourite", c.fav ? "yes" : "no");
    for (int k = 0; k < c.naddr; k++) {
        char sn[24];
        svc_name(c.a[k].service, sn, sizeof(sn));
        line(out, (int)cap, sn, c.a[k].addr);
    }
    return slen(out);
}

static int on_view_count(const char *view, const char *args)
{
    if (ct == NULL) {
        return -1;
    }
    if (!s_ct_ok) {                                              /* the shell has brought this app to the front: the first moment the permission may be asked */
        s_ct_ok = ct->count() >= 0;
        if (!s_ct_ok) {
            return 0;
        }
    }
    if (same(view, "people")) return people_count(args);
    if (same(view, "person")) return 1;
    return -1;
}

static int on_view_row(const char *view, const char *args, int index, char *out, uint32_t cap)
{
    if (ct == NULL) {
        return -1;
    }
    if (same(view, "people")) return people_row(args, index, out, cap);
    if (same(view, "person")) return person_row(args, out, cap);
    return -1;
}

/* ---------------------------------------------------------------- actions */

NO_OPT static void changed(void)
{
    if (s_env != NULL && s_env->view_changed != NULL) {
        s_env->view_changed("people");
        s_env->view_changed("person");
    }
}

/* set_addr: the service comes from the action's name ("addr_meshtastic"), the address from text; an empty text removes it */
NO_OPT static int set_addr(const char *service, const char *args, char *out, uint32_t cap)
{
    char text[40];
    uint32_t id = arg_num(args, "id");
    arg_get(args, "text", text, sizeof(text));
    int rc = text[0] ? ct->set_addr(id, service, text) : ct->remove_addr(id, service);
    put(out, rc < 0 ? "Could not save that" : (text[0] ? "Saved" : "Removed"), (int)cap);
    changed();
    return rc < 0 ? -1 : 0;
}

NO_OPT static int on_action(const char *action, const char *args, char *out, uint32_t cap)
{
    char text[40];
    uint32_t id = arg_num(args, "id");
    out[0] = '\0';
    if (ct == NULL) {
        put(out, "Contacts is not ready", (int)cap);
        return -1;
    }
    arg_get(args, "text", text, sizeof(text));
    if (same(action, "add")) {
        if (text[0] == '\0') {
            put(out, "A name is needed", (int)cap);
            return -1;
        }
        int rc = ct->add(text);
        put(out, rc < 0 ? "Could not add" : "Added", (int)cap);
        changed();
        return rc < 0 ? -1 : 0;
    }
    if (same(action, "rename")) {
        int rc = text[0] ? ct->rename(id, text) : -1;
        put(out, rc < 0 ? "Could not rename" : "Renamed", (int)cap);
        changed();
        return rc < 0 ? -1 : 0;
    }
    if (same(action, "fav")) {
        purr_cc_contact_t c;
        if (ct->get(id, &c) != 1) {
            return -1;
        }
        ct->set_fav(id, !c.fav);
        put(out, c.fav ? "Not a favourite" : "Favourite", (int)cap);
        changed();
        return 0;
    }
    if (same(action, "remove")) {
        int rc = ct->remove(id);
        put(out, rc < 0 ? "Could not delete" : "Deleted", (int)cap);
        changed();
        return rc < 0 ? -1 : 0;
    }
    if (same(action, "message")) {                              /* a conversation with the first address, brought to the front in Messages */
        purr_cc_contact_t c;
        if (mq == NULL || ct->get(id, &c) != 1 || c.naddr == 0) {
            put(out, "No messaging address yet", (int)cap);
            return -1;
        }
        int th = mq->thread_for(c.a[0].service, c.a[0].addr, c.name);
        if (th > 0) {
            mq->open_thread((uint32_t)th);
            put(out, "Opening Messages", (int)cap);
            return 0;
        }
        put(out, "Could not open that conversation", (int)cap);
        return -1;
    }
    if (same(action, "addr_meshtastic")) return set_addr("meshtastic", args, out, cap);
    if (same(action, "addr_reticulum")) return set_addr("reticulum", args, out, cap);
    if (same(action, "addr_meshcore")) return set_addr("meshcore", args, out, cap);
    if (same(action, "addr_echo")) return set_addr("echo", args, out, cap);
    put(out, "Unknown action", (int)cap);
    return -1;
}

static int on_image(const char *id, uint16_t *px, uint32_t cap_px, int *w, int *h)
{
    (void)id;
    (void)px;
    (void)cap_px;
    (void)w;
    (void)h;
    return -1;
}

/* ---------------------------------------------------------------- lifecycle */

static int on_create(const purr_app_env_t *env, const void *state, uint32_t len)
{
    (void)state;
    (void)len;
    s_env = env;
    if (env == NULL || env->catcall_get == NULL) {
        return -1;
    }
    ct = (const purr_cc_contacts_t *)env->catcall_get("contacts", 1);
    mq = (const purr_cc_messaging_t *)env->catcall_get("messaging", 1);
    if (ct != NULL) {
        s_ct_ok = ct->count() >= 0;                               /* in the background the permission cannot be asked yet: the first view call does it */
    }
    return 0;
}

static void on_event(const purr_app_event_t *ev)
{
    if (ct != NULL && ev->type == PURR_APPEV_PERM) {
        s_ct_ok = ev->arg == 1 && ct->count() >= 0;
        changed();
    }
}

static void on_destroy(int reason)
{
    (void)reason;
}

static const purr_app_table3_t s_table = {
    .base = {
        .base = {.abi_version = PURR_APP_ABI_VERSION_3, .on_create = on_create, .on_destroy = on_destroy},
        .on_event = on_event,
        .memory_needed = 16384,
        .kind = PURR_APP_KIND_DAEMON,
        .flags = PURR_APP_F_BACKGROUND_OK,
    },
    .on_view_count = on_view_count,
    .on_view_row = on_view_row,
    .on_action = on_action,
    .on_image = on_image,
};

__attribute__((used))
const purr_app_table_t *contacts_entry(void)
{
    static purr_app_table3_t t;
    t = s_table;
    t.ui_descs = purr_app_ui_descs;
    t.ui_desc_count = purr_app_ui_desc_count;
    return (const purr_app_table_t *)&t;
}
