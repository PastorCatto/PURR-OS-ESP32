/*
 * viewdemo.c - an app of the "apps as daemons with a UI description" model (plan6.md): it draws nothing. It serves two views and an action, and carries descriptions of how a shell
 * should paint them (the toml files in ui/, compiled by purrstrap into ui_blobs.c). The same package runs on a node with no screen (it just serves) and on a T-Deck (the iPod Video shell paints it).
 * No libc.
 */
#include <stddef.h>
#include <stdint.h>

#include "purr_app_abi.h"
#include "purr_runtime.h"

extern const purr_app_uidesc_t purr_app_ui_descs[];          /* ui_blobs.c, generated */
extern const unsigned purr_app_ui_desc_count;

#define NO_OPT __attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))

static const purr_app_env_t *s_env;
static int s_notes;

NO_OPT static int same(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

/* appends text to out (cap bytes), keeping it terminated; returns the new length */
NO_OPT static int put(char *out, int n, int cap, const char *s)
{
    while (*s && n + 1 < cap) {
        out[n++] = *s++;
    }
    out[n] = '\0';
    return n;
}

static const char *const k_name[4] = {"Notes sync", "Backup", "Mesh relay", "Updates"};
static const char *const k_sub[4] = {"ok, two minutes ago", "waiting for Wi-Fi", "three nodes heard", "nothing new"};
static const char *const k_when[4] = {"09:41", "09:12", "08:55", "yesterday"};

/* the chat demo: six messages on two links, so the bubbles show both colours */
static const char *const k_ctext[6] = {"Did the Heltec come back up after the update?", "Yes, three hops now.", "Great. See you at the node tonight.", "I'll bring the spare antenna.", "Mina says the Reticulum link is up too.", "Nice, using it now."};
static const char k_cmine[6] = {0, 1, 0, 1, 0, 1};
static const char *const k_clink[6] = {"meshtastic", "meshtastic", "meshtastic", "meshtastic", "reticulum", "reticulum"};
static const char *const k_cwhen[6] = {"13:58", "13:58", "14:02", "14:02", "14:10", "14:10"};

/* "id=3&x=y" -> 3 (the number after id=), or -1 */
NO_OPT static int arg_id(const char *args)
{
    for (const char *p = args; *p; p++) {
        if ((p == args || p[-1] == '&') && p[0] == 'i' && p[1] == 'd' && p[2] == '=') {
            return p[3] >= '0' && p[3] <= '9' ? p[3] - '0' : -1;
        }
    }
    return -1;
}

static int on_create(const purr_app_env_t *env, const void *state, uint32_t len)
{
    (void)state;
    (void)len;
    s_env = env;
    return 0;
}

static void on_destroy(int reason)
{
    (void)reason;
}

static int on_view_count(const char *view, const char *args)
{
    (void)args;
    if (same(view, "items")) {
        return 4;
    }
    if (same(view, "item")) {
        return 1;
    }
    if (same(view, "chat")) {
        return 6;
    }
    return -1;
}

NO_OPT static int on_view_row(const char *view, const char *args, int index, char *out, uint32_t cap)
{
    int n = 0, i = index;
    out[0] = '\0';
    if (same(view, "chat")) {
        if (index < 0 || index > 5) {
            return -1;
        }
        n = put(out, n, (int)cap, "text=");
        n = put(out, n, (int)cap, k_ctext[index]);
        n = put(out, n, (int)cap, "\nmine=");
        n = put(out, n, (int)cap, k_cmine[index] ? "1" : "0");
        n = put(out, n, (int)cap, "\nwhen=");
        n = put(out, n, (int)cap, k_cwhen[index]);
        n = put(out, n, (int)cap, "\nlink=");
        n = put(out, n, (int)cap, k_clink[index]);
        n = put(out, n, (int)cap, "\nstate=Delivered\n");
        return n;
    }
    if (same(view, "item")) {
        i = arg_id(args) - 1;
    } else if (!same(view, "items")) {
        return -1;
    }
    if (i < 0 || i > 3) {
        return -1;
    }
    char id[2] = {(char)('1' + i), 0};
    n = put(out, n, (int)cap, "id=");
    n = put(out, n, (int)cap, id);
    n = put(out, n, (int)cap, "\nname=");
    n = put(out, n, (int)cap, k_name[i]);
    n = put(out, n, (int)cap, "\nsub=");
    n = put(out, n, (int)cap, k_sub[i]);
    n = put(out, n, (int)cap, "\nwhen=");
    n = put(out, n, (int)cap, k_when[i]);
    if (same(view, "item")) {
        n = put(out, n, (int)cap, "\nowner=this device");
    }
    n = put(out, n, (int)cap, "\n");
    return n;
}

static int on_action(const char *action, const char *args, char *out, uint32_t cap)
{
    (void)args;
    if (same(action, "note")) {
        s_notes++;
        put(out, 0, (int)cap, "noted");
        return 0;
    }
    put(out, 0, (int)cap, "unknown action");
    return -1;
}

/* A round picture in the colour of the pet: "pet1".."pet4" (a stand-in for an avatar a real app would serve). */
static int on_image(const char *id, uint16_t *px, uint32_t cap_px, int *w, int *h)
{
    static const uint16_t colour[4] = {0xF5A5, 0x5D7F, 0x9E64, 0xC38F};
    if (id[0] != 'p' || id[1] != 'e' || id[2] != 't' || id[3] < '1' || id[3] > '4' || cap_px < 24 * 24) {
        return -1;
    }
    for (int y = 0; y < 24; y++) {
        for (int x = 0; x < 24; x++) {
            int dx = 2 * x - 23, dy = 2 * y - 23;
            px[y * 24 + x] = dx * dx + dy * dy <= 22 * 22 ? colour[id[3] - '1'] : 0xFFFF;
        }
    }
    *w = 24;
    *h = 24;
    return 0;
}

static const purr_app_table3_t s_table = {
    .base = {
        .base = {.abi_version = PURR_APP_ABI_VERSION_3, .on_create = on_create, .on_destroy = on_destroy},
        .memory_needed = 8192,
        .kind = PURR_APP_KIND_DAEMON,
        .flags = PURR_APP_F_BACKGROUND_OK,
    },
    .on_view_count = on_view_count,
    .on_view_row = on_view_row,
    .on_action = on_action,
    .on_image = on_image,
    .ui_descs = purr_app_ui_descs,
    .ui_desc_count = 0,                                          /* set in the entry: the generated count is a variable, not a constant */
};

const purr_app_table_t *viewdemo_entry(void)
{
    static purr_app_table3_t t;
    t = s_table;
    t.ui_desc_count = purr_app_ui_desc_count;
    return (const purr_app_table_t *)&t;
}
