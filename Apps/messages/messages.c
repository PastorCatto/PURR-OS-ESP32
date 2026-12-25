/*
 * messages.c - Messages as a daemon (plan6.md, "apps as daemons with a UI description"). It draws nothing: it serves the views the shell asks for (threads, one thread's messages, one message, the
 * people a service knows) and does what the shell tells it (send, mark read). How it looks is in the toml files of ui/, one description per UI profile, painted by whichever shell runs. On a node with no screen
 * it is just the store of messages; on a T-Deck the iPod Video shell paints it. The old version that drew its own windows (emoji, pictures, storage) is Apps/messages/legacy/messages_v2.c: those pages
 * come back as descriptions when the description language can say them. No libc.
 */
#include <stddef.h>
#include <stdint.h>

#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "purr_runtime.h"

extern const purr_app_uidesc_t purr_app_ui_descs[];          /* ui_blobs.c, generated */
extern const unsigned purr_app_ui_desc_count;

#define NO_OPT __attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))
#define MAX_THREADS 24
#define SHOWN 16
#define MAX_PEOPLE 24

static const purr_app_env_t *s_env;
static const purr_cc_messaging_t *mq;
static const purr_cc_system_t *sys2;
static purr_cc_msg_t s_msgs[SHOWN];
static int s_sub_ok;                                          /* subscribe() was allowed: until then the messaging permission is still to be asked (only a foreground app may ask) */

/* ---------------------------------------------------------------- tiny helpers */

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

NO_OPT static void append(char *dst, const char *src, int cap)
{
    int n = slen(dst);
    put(dst + n, src, cap - n);
}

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

/* "name=value&name=value": the value of name, "" if it is not there */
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

/* HH:MM of a message time in the user's local time (the offset is worked out from now). "" if the clock was not set. */
NO_OPT static void fmt_time(uint32_t t, char *out, int cap)
{
    out[0] = '\0';
    if (t == 0 || sys2 == NULL || sys2->unix_time == NULL) {
        return;
    }
    purr_cc_tm_t lt;
    int64_t now = sys2->unix_time();
    if (now <= 0 || sys2->local_time == NULL || sys2->local_time(&lt) < 0) {
        return;
    }
    int32_t off = (lt.hour * 3600 + lt.min * 60 + lt.sec) - (int32_t)(now % 86400);
    int32_t sec = (int32_t)((int64_t)t % 86400) + off;
    sec = ((sec % 86400) + 86400) % 86400;
    uint32_t h = (uint32_t)(sec / 3600), m = (uint32_t)((sec % 3600) / 60);
    if (h < 10) append(out, "0", cap);
    append_num(out, h, cap);
    append(out, ":", cap);
    if (m < 10) append(out, "0", cap);
    append_num(out, m, cap);
}

NO_OPT static const char *state_text(int dir, int state)
{
    if (dir == PURR_MSGCC_IN) return "Received";
    return state == PURR_MSGCC_QUEUED ? "Sending" : state == PURR_MSGCC_SENDING ? "Sending" : state == PURR_MSGCC_SENT ? "Sent"
         : state == PURR_MSGCC_DELIVERED ? "Delivered" : "Not sent";
}

NO_OPT static int find_thread(uint32_t id, purr_cc_msg_thread_t *out)
{
    for (int i = 0; i < MAX_THREADS && mq->threads(i, out) == 1; i++) {
        if (out->id == id) {
            return 1;
        }
    }
    return 0;
}

NO_OPT static void line(char *out, int cap, const char *key, const char *val)
{
    append(out, key, cap);
    append(out, "=", cap);
    append(out, val, cap);
    append(out, "\n", cap);
}

/* ---------------------------------------------------------------- views */

NO_OPT static int view_threads_count(void)
{
    purr_cc_msg_thread_t t;
    int n = 0;
    while (n < MAX_THREADS && mq->threads(n, &t) == 1) {
        n++;
    }
    return n;
}

NO_OPT static int view_threads_row(int index, char *out, uint32_t cap)
{
    purr_cc_msg_thread_t t;
    if (mq->threads(index, &t) != 1) {
        return -1;
    }
    char num[12], when[8], last[64];
    out[0] = '\0';
    num[0] = '\0';
    append_num(num, t.id, sizeof(num));
    line(out, (int)cap, "id", num);
    line(out, (int)cap, "name", t.peer[0] == '#' || !t.name[0] ? t.peer : t.name);     /* a channel keeps its # */
    line(out, (int)cap, "svc", t.service);
    last[0] = '\0';
    if (t.last_dir == PURR_MSGCC_OUT) {
        append(last, "You: ", sizeof(last));
    }
    append(last, t.last, sizeof(last));
    line(out, (int)cap, "last", last);
    num[0] = '\0';
    if (t.unread) {
        append_num(num, t.unread, sizeof(num));
    }
    line(out, (int)cap, "unread", num);
    fmt_time(t.last_time, when, sizeof(when));
    line(out, (int)cap, "when", when);
    line(out, (int)cap, "avatar", "");
    return slen(out);
}

/* The newest SHOWN messages of a thread, oldest first. Asking for them is opening the thread, so it is marked read here. */
NO_OPT static int view_messages_count(const char *args)
{
    uint32_t th = arg_num(args, "thread");
    if (th == 0) {
        return -1;
    }
    int n = mq->messages(th, 0, s_msgs, SHOWN);
    mq->mark_read(th);
    return n < 0 ? 0 : n;
}

NO_OPT static int view_messages_row(const char *args, int index, char *out, uint32_t cap)
{
    uint32_t th = arg_num(args, "thread");
    int n = th ? mq->messages(th, 0, s_msgs, SHOWN) : -1;
    if (n <= 0 || index < 0 || index >= n) {
        return -1;
    }
    const purr_cc_msg_t *m = &s_msgs[index];
    purr_cc_msg_thread_t t;
    char num[12], when[8];
    out[0] = '\0';
    num[0] = '\0';
    append_num(num, m->id, sizeof(num));
    line(out, (int)cap, "id", num);
    int have = find_thread(th, &t);
    line(out, (int)cap, "from", m->dir == PURR_MSGCC_OUT ? "Me" : (have && (t.name[0] || t.peer[0]) ? (t.name[0] ? t.name : t.peer) : "Them"));
    line(out, (int)cap, "link", have ? t.service : "");
    line(out, (int)cap, "text", m->text);
    fmt_time(m->time, when, sizeof(when));
    line(out, (int)cap, "when", when);
    line(out, (int)cap, "mine", m->dir == PURR_MSGCC_OUT ? "1" : "0");
    line(out, (int)cap, "state", state_text(m->dir, m->state));
    return slen(out);
}

/* one message in full: the text can be longer than a row */
NO_OPT static int view_message_row(const char *args, char *out, uint32_t cap)
{
    uint32_t th = arg_num(args, "thread"), id = arg_num(args, "id");
    int n = th ? mq->messages(th, 0, s_msgs, SHOWN) : -1;
    for (int i = 0; i < n; i++) {
        if (s_msgs[i].id == id) {
            char when[8];
            out[0] = '\0';
            line(out, (int)cap, "from", s_msgs[i].dir == PURR_MSGCC_OUT ? "Me" : "Them");
            line(out, (int)cap, "text", s_msgs[i].text);
            fmt_time(s_msgs[i].time, when, sizeof(when));
            line(out, (int)cap, "when", when);
            line(out, (int)cap, "status", state_text(s_msgs[i].dir, s_msgs[i].state));
            return slen(out);
        }
    }
    return -1;
}

/* the i-th person across the services: so "New message" can list people instead of asking for an address */
NO_OPT static int people_at(int index, char *svc, char *addr, char *name, char *svcname)
{
    purr_cc_msg_service_t sv;
    int k = 0;
    for (int s = 0; s < 4 && mq->services(s, &sv) == 1; s++) {
        char a[40], n[24];
        for (int j = 0; j < MAX_PEOPLE && mq->peers(sv.key, j, a, sizeof(a), n, sizeof(n)) == 1; j++) {
            if (k == index) {
                put(svc, sv.key, 16);
                put(addr, a, 40);
                put(name, n[0] ? n : a, 24);
                put(svcname, sv.name, 24);
                return 1;
            }
            k++;
        }
    }
    return 0;
}

NO_OPT static int view_people_count(void)
{
    char s[16], a[40], n[24], sn[24];
    int k = 0;
    while (k < 4 * MAX_PEOPLE && people_at(k, s, a, n, sn)) {
        k++;
    }
    return k;
}

NO_OPT static int view_people_row(int index, char *out, uint32_t cap)
{
    char s[16], a[40], n[24], sn[24];
    if (!people_at(index, s, a, n, sn)) {
        return -1;
    }
    out[0] = '\0';
    line(out, (int)cap, "svc", s);
    line(out, (int)cap, "addr", a);
    line(out, (int)cap, "name", n);
    line(out, (int)cap, "svcname", sn);
    return slen(out);
}

/* The networks a message can go by, for the list behind the pill: the three PURR knows (installed or not), then any other service that has registered. */
#define KNOWN_NETS 3
NO_OPT static const char *known_key(int i) { return i == 0 ? "meshtastic" : i == 1 ? "meshcore" : "reticulum"; }
NO_OPT static const char *known_name(int i) { return i == 0 ? "Meshtastic" : i == 1 ? "MeshCore" : "Reticulum"; }

NO_OPT static int net_at(int index, purr_cc_msg_service_t *sv, int *registered)
{
    int other = index - KNOWN_NETS;
    for (int s = 0; s < 8 && mq->services(s, sv) == 1; s++) {
        int known = 0;
        for (int k = 0; k < KNOWN_NETS; k++) {
            known |= same(sv->key, known_key(k));
        }
        if (index < KNOWN_NETS ? same(sv->key, known_key(index)) : !known && other-- == 0) {
            *registered = 1;
            return 1;
        }
    }
    *registered = 0;
    return index < KNOWN_NETS;
}

NO_OPT static int view_networks_count(void)
{
    purr_cc_msg_service_t sv;
    int reg, n = KNOWN_NETS;
    while (n < 8 && net_at(n, &sv, &reg)) {
        n++;
    }
    return n;
}

NO_OPT static int view_networks_row(int index, char *out, uint32_t cap)
{
    purr_cc_msg_service_t sv;
    int reg;
    if (index < 0 || !net_at(index, &sv, &reg)) {
        return -1;
    }
    char num[12];
    num[0] = out[0] = '\0';
    line(out, (int)cap, "key", index < KNOWN_NETS ? known_key(index) : sv.key);
    line(out, (int)cap, "name", index < KNOWN_NETS ? known_name(index) : sv.name);
    line(out, (int)cap, "state", !reg ? "missing" : sv.online ? "online" : "offline");
    if (reg) {
        append_num(num, sv.text_max, sizeof(num));
        line(out, (int)cap, "max", num);
    }
    return slen(out);
}

static int on_view_count(const char *view, const char *args)
{
    if (mq == NULL) {
        return -1;
    }
    if (!s_sub_ok) {                                              /* the shell has brought this app to the front to ask: this is the first moment it may */
        s_sub_ok = mq->subscribe() >= 0;
        if (!s_sub_ok) {
            return 0;                                             /* the question is on the screen: nothing to show until it is answered */
        }
    }
    if (same(view, "threads")) return view_threads_count();
    if (same(view, "messages")) return view_messages_count(args);
    if (same(view, "message")) return 1;
    if (same(view, "people")) return view_people_count();
    if (same(view, "networks")) return view_networks_count();
    return -1;
}

static int on_view_row(const char *view, const char *args, int index, char *out, uint32_t cap)
{
    if (mq == NULL) {
        return -1;
    }
    if (same(view, "threads")) return view_threads_row(index, out, cap);
    if (same(view, "messages")) return view_messages_row(args, index, out, cap);
    if (same(view, "message")) return view_message_row(args, out, cap);
    if (same(view, "people")) return view_people_row(index, out, cap);
    if (same(view, "networks")) return view_networks_row(index, out, cap);
    return -1;
}

/* ---------------------------------------------------------------- actions */

NO_OPT static int on_action(const char *action, const char *args, char *out, uint32_t cap)
{
    out[0] = '\0';
    if (mq == NULL) {
        put(out, "Messages is not ready", (int)cap);
        return -1;
    }
    if (same(action, "mark_read")) {
        return mq->mark_read(arg_num(args, "thread")) < 0 ? -1 : 0;
    }
    if (same(action, "send")) {
        char text[PURR_MSGCC_TEXT], svc[16], peer[40], name[24];
        arg_get(args, "text", text, sizeof(text));
        svc[0] = peer[0] = name[0] = '\0';
        uint32_t th = arg_num(args, "thread");
        if (th) {
            purr_cc_msg_thread_t t;
            if (!find_thread(th, &t)) {
                put(out, "That conversation is gone", (int)cap);
                return -1;
            }
            put(svc, t.service, sizeof(svc));
            put(peer, t.peer, sizeof(peer));
            put(name, t.name, sizeof(name));
        } else {
            arg_get(args, "svc", svc, sizeof(svc));
            arg_get(args, "peer", peer, sizeof(peer));
            arg_get(args, "name", name, sizeof(name));
        }
        if (text[0] == '\0' || svc[0] == '\0' || peer[0] == '\0') {
            put(out, "Nothing to send", (int)cap);
            return -1;
        }
        uint32_t id = 0;
        int rc = mq->send(svc, peer, name, text, NULL, &id);
        if (rc == PURR_MSGCC_OK) {
            put(out, "Sent", (int)cap);
            if (s_env != NULL && s_env->view_changed != NULL) {
                s_env->view_changed("threads");
                s_env->view_changed("messages");
            }
            return 0;
        }
        put(out, rc == PURR_MSGCC_FULL ? "Message space is full" : rc == PURR_MSGCC_NOSERVICE ? "That service is not running" : "Could not send", (int)cap);
        return -1;
    }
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

NO_OPT static void changed(void)
{
    if (s_env != NULL && s_env->view_changed != NULL) {
        s_env->view_changed("threads");
        s_env->view_changed("messages");
    }
}

static int on_create(const purr_app_env_t *env, const void *state, uint32_t len)
{
    (void)state;
    (void)len;
    s_env = env;
    if (env == NULL || env->catcall_get == NULL) {
        return -1;
    }
    mq = (const purr_cc_messaging_t *)env->catcall_get("messaging", 1);
    sys2 = (const purr_cc_system_t *)env->catcall_get("system", 2);
    if (mq != NULL) {
        s_sub_ok = mq->subscribe() >= 0;                          /* told "msg.changed"; when this app is not in front yet the permission question waits for the first view call */
    }
    return 0;
}

static void on_event(const purr_app_event_t *ev)
{
    if (mq == NULL) {
        return;
    }
    if (ev->type == PURR_APPEV_PERM) {
        if (ev->arg == 1) {
            s_sub_ok = mq->subscribe() >= 0;
        }
        changed();                                                /* an answer came: what the screens show may have changed */
    } else if (ev->type == PURR_APPEV_USER && ev->name != NULL && same(ev->name, "msg.changed")) {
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
        .memory_needed = 20480,
        .kind = PURR_APP_KIND_DAEMON,
        .flags = PURR_APP_F_BACKGROUND_OK,
    },
    .on_view_count = on_view_count,
    .on_view_row = on_view_row,
    .on_action = on_action,
    .on_image = on_image,
};

__attribute__((used))
const purr_app_table_t *messages_entry(void)
{
    static purr_app_table3_t t;
    t = s_table;
    t.ui_descs = purr_app_ui_descs;
    t.ui_desc_count = purr_app_ui_desc_count;
    return (const purr_app_table_t *)&t;
}
