/* purr_studio_app.c - see purr_studio_app.h. */
#include "purr_studio_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

#define PING_MS  20000u
#define QUIET_MS 90000u

/* A part as the helper calls it, as the screens name it, and as a title does. */
static const char *const k_part[PURR_ST_PARTS] = {"kernel", "loader", "kittenos", "drivers", "bootmenu", "bootloader"};
static const char *const k_name[PURR_ST_PARTS] = {"Kernel", "Broken Kitty", "KittenOS", "Drivers and system modules", "Boot menu", "Bootloader"};
static const char *const k_short[PURR_ST_PARTS] = {"Kernel", "Broken Kitty", "KittenOS", "Drivers", "Boot menu", "Bootloader"};

const char *purr_st_part_name(int part) { return part >= 0 && part < PURR_ST_PARTS ? k_name[part] : "?"; }

const char *purr_st_board_name(const char *id)
{
    static const char *const names[][2] = {{"tdeck_plus", "T-Deck Plus"}, {"tdeck", "T-Deck"}, {"heltec_v3", "Heltec WiFi LoRa 32 V3"},
                                          {"waveshare154", "Waveshare 1.54 e-paper"}, {"cyd_24c", "CYD 2.4"}, {"playtime", "Playtime"}, {"studio", "PURR Studio"}};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(id, names[i][0]) == 0) {
            return names[i][1];
        }
    }
    return id;
}

const char *purr_st_line(const purr_st_view_t *v, int i) { return v->lines[(v->first + i) % PURR_ST_LINES]; }

const purr_st_key_t *purr_st_app_key(const purr_st_app_t *a, const char *role)
{
    for (int i = 0; i < a->view.n_keys; i++) {
        if (a->view.keys[i].id >= 0 && strcmp(a->view.keys[i].role, role) == 0) {
            return &a->view.keys[i];
        }
    }
    return NULL;
}

int purr_st_app_busy(const purr_st_app_t *a)
{
    return a->flow.phase >= PURR_ST_BUILDING && a->flow.phase <= PURR_ST_PULLING;
}

static void touch(purr_st_app_t *a) { a->view.rev++; }

static void say_error(purr_st_app_t *a, const char *text)
{
    snprintf(a->view.error, sizeof(a->view.error), "%s", text);
    touch(a);
}

/* ---------------------------------------------------------------- output lines */

/* A build line as shown: "[86/116] Building C object a/b/purr_appmgr.c.obj" -> "[86/116] purr_appmgr.c"; control sequences dropped. */
static void add_line(purr_st_app_t *a, const char *s)
{
    purr_st_view_t *v = &a->view;
    char clean[256];
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0' && n < sizeof(clean) - 1; p++) {
        if (*p == 0x1b) {                       /* an ANSI sequence: ESC [ ... letter */
            while (p[1] != '\0' && !((p[1] >= 'A' && p[1] <= 'Z') || (p[1] >= 'a' && p[1] <= 'z'))) {
                p++;
            }
            if (p[1] != '\0') {
                p++;
            }
            continue;
        }
        if (*p >= 0x20 || *p == '\t') {
            clean[n++] = *p == '\t' ? ' ' : (char)*p;
        }
    }
    clean[n] = '\0';

    int done = 0, total = 0, skip = 0;
    char shown[PURR_ST_LINE];
    if (clean[0] == '[' && sscanf(clean, "[%d/%d] %n", &done, &total, &skip) == 2 && total > 0 && done >= 0 && done <= total) {
        v->prog_done = done;
        v->prog_total = total;
        const char *rest = clean + skip;
        const char *obj = strstr(rest, " object ");
        if (strncmp(rest, "Building ", 9) == 0 && obj != NULL) {
            const char *path = obj + 8, *base = strrchr(path, '/');
            base = base != NULL ? base + 1 : path;
            size_t len = strlen(base);
            if (len > 4 && strcmp(base + len - 4, ".obj") == 0) {
                len -= 4;
            }
            snprintf(shown, sizeof(shown), "[%d/%d] %.*s", done, total, (int)len, base);
        } else {
            snprintf(shown, sizeof(shown), "%.*s", (int)sizeof(shown) - 1, clean);
        }
    } else {
        snprintf(shown, sizeof(shown), "%.*s", (int)sizeof(shown) - 1, clean);
    }
    int at;
    if (v->count < PURR_ST_LINES) {
        at = (v->first + v->count++) % PURR_ST_LINES;
    } else {
        at = v->first;
        v->first = (v->first + 1) % PURR_ST_LINES;
    }
    snprintf(v->lines[at], PURR_ST_LINE, "%s", shown);
}

static void clear_lines(purr_st_app_t *a)
{
    a->view.first = a->view.count = 0;
    a->view.prog_done = a->view.prog_total = 0;
}

/* ---------------------------------------------------------------- requests */

/* The request's number, or -1. args is a JSON object's text; it may hold a passphrase, and no copy of it stays here. */
static int request(purr_st_app_t *a, const char *action, const char *args)
{
    char buf[1100];
    int id = ++a->next_id;
    int n = snprintf(buf, sizeof(buf), "{\"id\":%d,\"action\":\"%s\",\"args\":%s}", id, action, args);
    int r = n > 0 && (size_t)n < sizeof(buf) ? purr_st_wire_send(&a->wire, PURR_ST_REQUEST, buf, (size_t)n) : -1;
    purr_st_wipe(buf, sizeof(buf));
    return r == 0 ? id : -1;
}

int purr_st_app_status(purr_st_app_t *a)
{
    if (!a->view.ready) {
        return -1;
    }
    a->status_req = request(a, "status", "{}");
    return a->status_req > 0 ? 0 : -1;
}

static void wipe_pass(purr_st_app_t *a)
{
    purr_st_wipe(a->flow.pass, sizeof(a->flow.pass));
    purr_st_wipe(a->flow.dev_pass, sizeof(a->flow.dev_pass));
}

static void finish(purr_st_app_t *a, int phase, const char *outcome)
{
    a->flow.phase = phase;
    a->flow.req = a->flow.job = 0;
    wipe_pass(a);
    if (outcome != NULL) {
        snprintf(a->flow.outcome, sizeof(a->flow.outcome), "%s", outcome);
    }
    touch(a);
}

static void fail(purr_st_app_t *a, const char *why)
{
    say_error(a, why);
    finish(a, PURR_ST_DONE_FAILED, why);
}

/* The next part to work on from `from`, or -1. */
static int next_part(unsigned parts, int from)
{
    for (int i = from; i < PURR_ST_PARTS; i++) {
        if (parts & (1u << i)) {
            return i;
        }
    }
    return -1;
}

static void step(purr_st_app_t *a, const char *action, const char *args, int phase)
{
    a->flow.job = 0;
    a->flow.phase = phase;
    a->flow.req = request(a, action, args);
    if (a->flow.req <= 0) {
        fail(a, "Could not send the request to the computer.");
    }
    touch(a);
}

/* Asks for the current part's build. A part that signs what it carries takes the developer key's passphrase along. */
static void build_part(purr_st_app_t *a)
{
    purr_st_flow_t *f = &a->flow;
    int part = f->part, signs = (PURR_ST_DEV_PARTS >> part) & 1;
    char args[900], board[40], ver[32], key[40], pass[700];
    if (purr_st_json_str(board, sizeof(board), f->board) < 0 || purr_st_json_str(ver, sizeof(ver), f->version) < 0) {
        fail(a, "That board's name is not right.");
        return;
    }
    int n = -1;
    if (!signs) {
        n = snprintf(args, sizeof(args), "{\"board\":%s,\"part\":\"%s\",\"version\":%s}", board, k_part[part], ver);
    } else if (purr_st_json_str(key, sizeof(key), f->dev_key) > 0 && purr_st_json_str(pass, sizeof(pass), f->dev_pass) > 0) {
        n = snprintf(args, sizeof(args), "{\"board\":%s,\"part\":\"%s\",\"version\":%s,\"key\":%s,\"password\":%s}", board, k_part[part], ver, key, pass);
    }
    if (n > 0 && (size_t)n < sizeof(args)) {
        step(a, "system.build", args, PURR_ST_BUILDING);
    } else {
        fail(a, "That passphrase is too long.");
    }
    purr_st_wipe(args, sizeof(args));
    purr_st_wipe(pass, sizeof(pass));
    if (signs && next_part(f->parts & PURR_ST_DEV_PARTS, part + 1) < 0) {
        purr_st_wipe(f->dev_pass, sizeof(f->dev_pass));
    }
}

/* A request that signs: the passphrase is escaped into a local buffer and wiped; after the last one, the kept copy is wiped too. */
static void sign_step(purr_st_app_t *a, const char *action, int artifact, const char *version, int last, int phase)
{
    char args[900], key[40], pass[700], ver[32];
    int ok = purr_st_json_str(key, sizeof(key), a->flow.key) > 0 && purr_st_json_str(pass, sizeof(pass), a->flow.pass) > 0 &&
             (version == NULL || purr_st_json_str(ver, sizeof(ver), version) > 0);
    int n = -1;
    if (ok && version != NULL) {
        n = snprintf(args, sizeof(args), "{\"artifact\":%d,\"version\":%s,\"key\":%s,\"password\":%s}", artifact, ver, key, pass);
    } else if (ok) {
        n = snprintf(args, sizeof(args), "{\"artifact\":%d,\"key\":%s,\"password\":%s}", artifact, key, pass);
    }
    if (n > 0 && (size_t)n < sizeof(args)) {
        step(a, action, args, phase);
    } else {
        fail(a, "That passphrase is too long.");
    }
    purr_st_wipe(args, sizeof(args));
    purr_st_wipe(pass, sizeof(pass));
    if (last) {
        wipe_pass(a);
    }
}

/* The drivers were signed as they were built, so their publishing sends no key; the other parts are signed here with the boot key. */
static void publish_part(purr_st_app_t *a)
{
    purr_st_flow_t *f = &a->flow;
    if (f->part != PURR_ST_DRIVERS) {
        sign_step(a, "system.publish", f->artifact[f->part], f->version, next_part(f->parts & PURR_ST_BOOT_PARTS, f->part + 1) < 0, PURR_ST_PUBLISHING);
        return;
    }
    char args[96], ver[32];
    if (purr_st_json_str(ver, sizeof(ver), f->version) < 0) {
        fail(a, "A version is like 1.3.0.");
        return;
    }
    snprintf(args, sizeof(args), "{\"artifact\":%d,\"version\":%s}", f->artifact[f->part], ver);
    step(a, "system.publish", args, PURR_ST_PUBLISHING);
}

/* What a finished system flow says: which keys signed, and what is left to do by hand. */
static void system_done(const purr_st_flow_t *f, char *out, size_t cap)
{
    int boot = (f->parts & PURR_ST_BOOT_PARTS) != 0, dev = (f->parts & PURR_ST_DEV_PARTS) != 0, loader = (f->parts >> PURR_ST_BOOTLOADER) & 1;
    const char *flash = loader ? " Flash the bootloader over USB." : "";
    if (boot && dev) {
        snprintf(out, cap, "Published to the dev server, signed with boot key id %d and developer key id %d.%s", f->key_id, f->dev_key_id, flash);
    } else if (boot || dev) {
        snprintf(out, cap, "Signed with key id %d and published to the dev server.%s", boot ? f->key_id : f->dev_key_id, flash);
    } else {
        snprintf(out, cap, "Built. It is not published: flash the bootloader over USB.");
    }
}

/* A job of this flow ended well: what comes next. */
static void advance(purr_st_app_t *a, const cJSON *art)
{
    purr_st_flow_t *f = &a->flow;
    const cJSON *num = cJSON_GetObjectItemCaseSensitive(art, "artifact");
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(art, "size");
    int artifact = cJSON_IsNumber(num) ? num->valueint : 0;

    if (f->kind == PURR_ST_FLOW_PULL) {
        int nothing = 0;
        for (int i = 0; i < a->view.count; i++) {
            nothing |= strstr(purr_st_line(&a->view, i), "Already up to date") != NULL;
        }
        snprintf(a->view.pulled, sizeof(a->view.pulled), "Checked just now: %s", nothing ? "nothing new" : "updated");
        finish(a, PURR_ST_DONE_OK, a->view.pulled);
        purr_st_app_status(a);
        return;
    }
    if (f->phase != PURR_ST_PUBLISHING && artifact <= 0) {
        fail(a, "The computer built nothing it could name.");
        return;
    }
    char done[128];
    if (f->kind == PURR_ST_FLOW_SYSTEM) {
        unsigned published = f->parts & ~(1u << PURR_ST_BOOTLOADER);
        int next;
        if (f->phase == PURR_ST_BUILDING) {
            f->artifact[f->part] = artifact;
            f->size[f->part] = cJSON_IsNumber(size) ? (long)size->valuedouble : 0;
            next = next_part(f->parts, f->part + 1);
            if (next >= 0) {
                f->part = next;
                build_part(a);
                return;
            }
            next = next_part(published, 0);
        } else {
            next = next_part(published, f->part + 1);
        }
        if (next >= 0) {
            f->part = next;
            publish_part(a);
            return;
        }
        system_done(f, done, sizeof(done));
    } else {                                    /* an app: build, sign, publish */
        if (f->phase == PURR_ST_BUILDING) {
            f->size[0] = cJSON_IsNumber(size) ? (long)size->valuedouble : 0;
            sign_step(a, "app.sign", artifact, NULL, 1, PURR_ST_SIGNING);
            return;
        }
        if (f->phase == PURR_ST_SIGNING) {
            char args[64];
            snprintf(args, sizeof(args), "{\"artifact\":%d}", artifact);
            step(a, "app.publish", args, PURR_ST_PUBLISHING);
            return;
        }
        snprintf(done, sizeof(done), "Signed with key id %d and published to the dev server.", f->key_id);
    }
    finish(a, PURR_ST_DONE_OK, done);
    purr_st_app_status(a);
}

static int may_start(purr_st_app_t *a)
{
    if (!a->view.ready) {
        say_error(a, "The computer is not connected.");
        return 0;
    }
    if (purr_st_app_busy(a)) {
        say_error(a, "Something is still running.");
        return 0;
    }
    return 1;
}

/* The trusted key of a role, when there is one and a passphrase for it was given; else NULL, with the reason in view.error. */
static const purr_st_key_t *key_for(purr_st_app_t *a, const char *role, const char *pass)
{
    const purr_st_key_t *k = purr_st_app_key(a, role);
    char why[96];
    if (k == NULL) {
        snprintf(why, sizeof(why), "No trusted %s key in the computer's keys folder.", role);
        say_error(a, why);
        return NULL;
    }
    size_t len = pass != NULL ? strlen(pass) : 0;
    if (len == 0 || len >= PURR_ST_PASS) {
        snprintf(why, sizeof(why), "Type the passphrase of the %s key.", role);
        say_error(a, why);
        return NULL;
    }
    return k;
}

/* Keeps a key that key_for accepted, with its passphrase, for the signatures to come. */
static void keep_key(const purr_st_key_t *k, const char *pass, char name[24], int *id, char keep[PURR_ST_PASS])
{
    snprintf(name, 24, "%s", k->name);
    *id = k->id;
    snprintf(keep, PURR_ST_PASS, "%s", pass);
}

static void flow_start(purr_st_app_t *a, int kind)
{
    memset(&a->flow, 0, sizeof(a->flow));
    a->flow.kind = kind;
    a->view.error[0] = '\0';
    clear_lines(a);
}

static int version_ok(const char *v)
{
    int dots = 0, digits = 0;
    for (; *v != '\0'; v++) {
        if (*v >= '0' && *v <= '9') {
            if (++digits > 3) {
                return 0;
            }
        } else if (*v == '.' && digits > 0) {
            dots++;
            digits = 0;
        } else {
            return 0;
        }
    }
    return dots == 2 && digits > 0;
}

int purr_st_app_build_system(purr_st_app_t *a, const char *board, unsigned parts, const char *version, const char *pass, const char *dev_pass)
{
    if (parts == 0 || parts >= (1u << PURR_ST_PARTS)) {
        say_error(a, "Choose at least one part.");
        return -1;
    }
    if (!version_ok(version)) {
        say_error(a, "A version is like 1.3.0.");
        return -1;
    }
    if (!may_start(a)) {
        return -1;
    }
    const purr_st_key_t *boot = NULL, *dev = NULL;
    if ((parts & PURR_ST_BOOT_PARTS) != 0 && (boot = key_for(a, "boot", pass)) == NULL) {
        return -1;
    }
    if ((parts & PURR_ST_DEV_PARTS) != 0 && (dev = key_for(a, "developer", dev_pass)) == NULL) {
        return -1;
    }
    flow_start(a, PURR_ST_FLOW_SYSTEM);
    purr_st_flow_t *f = &a->flow;
    if (boot != NULL) {
        keep_key(boot, pass, f->key, &f->key_id, f->pass);
    }
    if (dev != NULL) {
        keep_key(dev, dev_pass, f->dev_key, &f->dev_key_id, f->dev_pass);
    }
    snprintf(f->board, sizeof(f->board), "%s", board);
    snprintf(f->version, sizeof(f->version), "%s", version);
    f->parts = parts;
    f->part = next_part(parts, 0);
    char what[96] = "";
    int count = 0;
    for (int i = next_part(parts, 0); i >= 0; i = next_part(parts, i + 1), count++) {
        size_t at = strlen(what);
        snprintf(what + at, sizeof(what) - at, "%s%s", at == 0 ? "" : (next_part(parts, i + 1) >= 0 ? ", " : " and "), k_short[i]);
    }
    char title[200];
    snprintf(title, sizeof(title), "%s for %s, %s", what, purr_st_board_name(board), version);
    if (strlen(title) >= sizeof(f->title)) {                        /* more names than the title holds */
        snprintf(title, sizeof(title), "%d parts for %s, %s", count, purr_st_board_name(board), version);
    }
    snprintf(f->title, sizeof(f->title), "%.*s", (int)sizeof(f->title) - 1, title);
    build_part(a);
    return f->phase == PURR_ST_BUILDING ? 0 : -1;
}

int purr_st_app_build_app(purr_st_app_t *a, const char *app, const char *pass)
{
    char name[40], args[64];
    if (purr_st_json_str(name, sizeof(name), app) < 0) {
        say_error(a, "That app's name is not right.");
        return -1;
    }
    if (!may_start(a)) {
        return -1;
    }
    const purr_st_key_t *dev = key_for(a, "developer", pass);
    if (dev == NULL) {
        return -1;
    }
    flow_start(a, PURR_ST_FLOW_APP);
    keep_key(dev, pass, a->flow.key, &a->flow.key_id, a->flow.pass);
    snprintf(a->flow.app, sizeof(a->flow.app), "%s", app);
    snprintf(a->flow.title, sizeof(a->flow.title), "%s", app);
    snprintf(args, sizeof(args), "{\"app\":%s}", name);
    step(a, "app.build", args, PURR_ST_BUILDING);
    return a->flow.phase == PURR_ST_BUILDING ? 0 : -1;
}

int purr_st_app_pull(purr_st_app_t *a)
{
    if (!may_start(a)) {
        return -1;
    }
    flow_start(a, PURR_ST_FLOW_PULL);
    snprintf(a->flow.title, sizeof(a->flow.title), "Pull the latest source");
    snprintf(a->view.pulled, sizeof(a->view.pulled), "Checking...");
    step(a, "source.pull", "{}", PURR_ST_PULLING);
    return a->flow.phase == PURR_ST_PULLING ? 0 : -1;
}

int purr_st_app_cancel(purr_st_app_t *a)
{
    if (!purr_st_app_busy(a)) {
        return -1;
    }
    int job = a->flow.job, req = a->flow.req;
    finish(a, PURR_ST_DONE_CANCELLED, "Cancelled.");
    if (job > 0) {
        char args[32];
        snprintf(args, sizeof(args), "{\"job\":%d}", job);
        request(a, "job.cancel", args);
    } else {
        a->flow.req = req;                      /* the job's number is still on its way: it is stopped when it comes */
    }
    return 0;
}

/* ---------------------------------------------------------------- what the helper says */

static void take_str(const cJSON *o, const char *name, char *out, size_t cap)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    snprintf(out, cap, "%s", cJSON_IsString(v) ? v->valuestring : "");
}

static int take_int(const cJSON *o, const char *name, int missing)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    return cJSON_IsNumber(v) ? v->valueint : missing;
}

static void take_list(const cJSON *arr, char (*out)[24], int max, int *n)
{
    *n = 0;
    const cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (*n < max && cJSON_IsString(item) && item->valuestring[0] != '\0') {
            snprintf(out[(*n)++], 24, "%s", item->valuestring);
        }
    }
}

static void take_status(purr_st_app_t *a, const cJSON *data)
{
    purr_st_view_t *v = &a->view;
    const cJSON *repo = cJSON_GetObjectItemCaseSensitive(data, "repo");
    take_str(repo, "branch", v->branch, sizeof(v->branch));
    take_str(repo, "commit", v->commit, sizeof(v->commit));
    v->changed = take_int(repo, "changed", 0);
    v->ahead = take_int(repo, "ahead", -1);
    v->behind = take_int(repo, "behind", -1);
    take_list(cJSON_GetObjectItemCaseSensitive(data, "boards"), v->boards, PURR_ST_BOARDS, &v->n_boards);
    take_list(cJSON_GetObjectItemCaseSensitive(data, "apps"), v->apps, PURR_ST_APPS, &v->n_apps);
    take_str(data, "keys_dir", v->keys_dir, sizeof(v->keys_dir));
    v->n_keys = 0;
    const cJSON *k;
    cJSON_ArrayForEach(k, cJSON_GetObjectItemCaseSensitive(data, "keys")) {
        if (v->n_keys < PURR_ST_KEYS) {
            purr_st_key_t *out = &v->keys[v->n_keys];
            take_str(k, "name", out->name, sizeof(out->name));
            take_str(k, "role", out->role, sizeof(out->role));
            out->id = take_int(k, "id", -1);
            v->n_keys += out->name[0] != '\0';
        }
    }
    v->have_status = 1;
    touch(a);
}

static void take_reply(purr_st_app_t *a, const cJSON *o)
{
    int id = take_int(o, "id", -1);
    int ok = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "ok"));
    char why[160];
    take_str(o, "error", why, sizeof(why));
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(o, "data");
    if (id == a->status_req && id > 0) {
        a->status_req = 0;
        if (ok) {
            take_status(a, data);
        } else {
            say_error(a, why[0] != '\0' ? why : "The computer could not say what it has.");
        }
        return;
    }
    if (id > 0 && id == a->flow.req) {
        a->flow.req = 0;
        if (a->flow.phase == PURR_ST_DONE_CANCELLED) {          /* cancelled while the request was on its way */
            if (ok) {
                char args[32];
                snprintf(args, sizeof(args), "{\"job\":%d}", take_int(data, "job", 0));
                request(a, "job.cancel", args);
            }
            return;
        }
        if (!ok) {
            fail(a, why[0] != '\0' ? why : "The computer refused it.");
            return;
        }
        a->flow.job = take_int(data, "job", 0);
        touch(a);
        return;
    }
    if (!ok && why[0] != '\0') {
        say_error(a, why);
    }
}

static void take_output(purr_st_app_t *a, const cJSON *o)
{
    int job = take_int(o, "job", 0);
    if (a->flow.job > 0 && job != a->flow.job) {
        return;
    }
    int skipped = take_int(o, "skipped", 0);
    if (skipped > 0) {
        char note[48];
        snprintf(note, sizeof(note), "... %d lines left out ...", skipped);
        add_line(a, note);
    }
    const cJSON *line;
    cJSON_ArrayForEach(line, cJSON_GetObjectItemCaseSensitive(o, "lines")) {
        if (cJSON_IsString(line)) {
            add_line(a, line->valuestring);
        }
    }
    touch(a);
}

static void take_done(purr_st_app_t *a, const cJSON *o)
{
    int job = take_int(o, "job", 0);
    if (job <= 0 || job != a->flow.job || !purr_st_app_busy(a)) {
        return;
    }
    char state[16];
    take_str(o, "state", state, sizeof(state));
    a->flow.job = 0;
    if (strcmp(state, "done") == 0) {
        advance(a, cJSON_GetObjectItemCaseSensitive(o, "artifact"));
        return;
    }
    if (a->flow.kind == PURR_ST_FLOW_PULL) {
        snprintf(a->view.pulled, sizeof(a->view.pulled), "The pull did not work");
    }
    if (strcmp(state, "cancelled") == 0) {
        finish(a, PURR_ST_DONE_CANCELLED, "Cancelled.");
    } else {
        finish(a, PURR_ST_DONE_FAILED, a->flow.phase == PURR_ST_BUILDING    ? "The build failed. The lines below say why."
                                       : a->flow.phase == PURR_ST_PULLING  ? "The pull did not work. The lines below say why."
                                                                           : "Signing or publishing failed. The lines below say why.");
    }
    purr_st_app_status(a);
}

static int got(void *ctx, int type, char *json, size_t n)
{
    purr_st_app_t *a = ctx;
    if (type == PURR_ST_PONG) {
        return 0;
    }
    if (type == PURR_ST_PING) {
        return purr_st_wire_send(&a->wire, PURR_ST_PONG, "", 0);
    }
    cJSON *o = n > 0 ? cJSON_ParseWithLength(json, n) : NULL;
    if (!cJSON_IsObject(o)) {
        cJSON_Delete(o);
        return -1;
    }
    int r = 0;
    if (type == PURR_ST_WELCOME) {
        if (take_int(o, "proto", 0) != 1) {
            say_error(a, "The computer's helper speaks another version: update the source there.");
            r = -1;
        } else {
            a->view.ready = 1;
            take_str(o, "host", a->view.host, sizeof(a->view.host));
            take_str(o, "name", a->view.computer, sizeof(a->view.computer));
            a->view.error[0] = '\0';
            touch(a);
            r = purr_st_app_status(a);
        }
    } else if (type == PURR_ST_REPLY) {
        take_reply(a, o);
    } else if (type == PURR_ST_OUTPUT) {
        take_output(a, o);
    } else if (type == PURR_ST_DONE) {
        take_done(a, o);
    } else {
        r = -1;                                 /* nothing else comes from the helper */
    }
    cJSON_Delete(o);
    return r;
}

/* ---------------------------------------------------------------- the stream */

void purr_st_app_init(purr_st_app_t *a, const purr_st_io_t *io, uint8_t *in, size_t in_cap)
{
    memset(a, 0, sizeof(*a));
    purr_st_wire_init(&a->wire, io, in, in_cap, got, a);
    a->view.ahead = a->view.behind = -1;
}

int purr_st_app_connected(purr_st_app_t *a, uint32_t now_ms)
{
    purr_st_wire_reset(&a->wire);
    a->view.ready = 0;
    a->status_req = 0;
    a->pinged_ms = a->heard_ms = now_ms;
    touch(a);
    static const char hello[] = "{\"proto\":1}";
    return purr_st_wire_send(&a->wire, PURR_ST_HELLO, hello, sizeof(hello) - 1);
}

void purr_st_app_dropped(purr_st_app_t *a, const char *why)
{
    a->view.ready = 0;
    a->view.have_status = 0;
    a->status_req = 0;
    if (purr_st_app_busy(a)) {
        finish(a, PURR_ST_DONE_FAILED, "The connection to the computer was lost. A job already running goes on there.");
    }
    wipe_pass(a);
    purr_st_wire_reset(&a->wire);
    if (why != NULL) {
        say_error(a, why);
    }
    touch(a);
}

int purr_st_app_feed(purr_st_app_t *a, const uint8_t *data, size_t n, uint32_t now_ms)
{
    a->heard_ms = now_ms;
    return purr_st_wire_feed(&a->wire, data, n);
}

int purr_st_app_tick(purr_st_app_t *a, uint32_t now_ms)
{
    if (now_ms - a->heard_ms > QUIET_MS) {
        return -1;
    }
    if (now_ms - a->pinged_ms >= PING_MS) {
        a->pinged_ms = now_ms;
        return purr_st_wire_send(&a->wire, PURR_ST_PING, "", 0);
    }
    return 0;
}
