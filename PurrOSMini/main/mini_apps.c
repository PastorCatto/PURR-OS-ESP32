/* mini_apps.c - see mini_apps.h. A list screen is the Mini's menu (title, sub and value or badge as the line under it), a detail screen is its text view, a compose screen is its keyboard.
 * The description says what each screen is and where a tap goes; this file only paints and navigates (purr_uidesc.h), the same description the T-Deck paints with its own look. */
#include "mini_apps.h"

#include <stdio.h>
#include <string.h>

#include "mini_ui.h"
#include "purr_rdclient.h"
#include "purr_rdview.h"
#include "purr_uidesc.h"

#define AP_BLOB 4096
#define AP_ROWS 7
#define AP_REC 200
#define AP_DEPTH 6

static uint8_t s_blob[AP_BLOB];
static size_t s_blob_len;
static char s_app[24];
static char s_rec[AP_ROWS][AP_REC];
static char s_names[AP_ROWS][40], s_subs[AP_ROWS][72];
static const char *s_np[AP_ROWS], *s_sp[AP_ROWS];
static char s_tap[AP_ROWS][64];                          /* what each entry does: a link's tap, or the row's tap with its fields filled in */
static char s_stk_screen[AP_DEPTH][24], s_stk_args[AP_DEPTH][96];
static char s_text[900];

static void pause_ms(int ms)                              /* a message stays on the screen a moment, or until a tap */
{
    int x, y;
    mini_ui_tap(&x, &y, ms);
}

static int line_get(const char *text, char sep, const char *name, char *out, size_t cap)
{
    size_t nl = strlen(name);
    for (const char *p = text; *p;) {
        if (strncmp(p, name, nl) == 0 && p[nl] == '=') {
            size_t k = strcspn(p + nl + 1, sep == '\n' ? "\n" : "&");
            snprintf(out, cap, "%.*s", (int)(k < cap - 1 ? k : cap - 1), p + nl + 1);
            return 0;
        }
        const char *nx = strchr(p, sep);
        if (nx == NULL) {
            break;
        }
        p = nx + 1;
    }
    return -1;
}

typedef struct {
    const char *rec;                                     /* the record of the row being filled in, or NULL */
    const char *args;                                    /* what the screen was opened with */
} ctx_t;

static int field(void *c, const char *name, char *out, size_t cap)
{
    const ctx_t *x = c;
    if (x->rec != NULL && line_get(x->rec, '\n', name, out, cap) == 0) {
        return 0;
    }
    return line_get(x->args, '&', name, out, cap);
}

static int screen_of(purr_uid_t *d, purr_uid_screen_t *s, const char *name)
{
    return purr_uid_open(d, s_blob, (uint32_t)s_blob_len) == PURR_UID_OK && purr_uid_find(d, name, s) >= 0 ? 0 : -1;
}

/* Runs an action on the server; shows its answer for a moment. -1 if the link was lost. */
static int do_action(purr_rdc_t *c, const char *action, const char *args)
{
    char out[48] = "";
    int rc = purr_rdv_action(c, s_app, action, args, out, sizeof(out));
    if (rc <= -1000) {
        return -1;
    }
    mini_ui_status(s_app, out[0] ? out : (rc == 0 ? "done" : "the app did not do it"), "");
    pause_ms(900);
    return 0;
}

/* One screen until the person leaves it or goes elsewhere. Returns 0 to go back, 1 to go to (*next_screen, *next_args), 2 for "stay and draw again", -1 if the link was lost. */
static int show(purr_rdc_t *c, const char *screen, const char *args, char *next_screen, char *next_args)
{
    purr_uid_t d;
    purr_uid_screen_t s;
    if (screen_of(&d, &s, screen) != 0) {
        mini_ui_status(s_app, "This app has no screen to show", "");
        pause_ms(1500);
        return 0;
    }
    ctx_t none = {NULL, args};
    char title[40];
    purr_uid_expand(s.title, field, &none, title, sizeof(title));

    if (s.kind == PURR_UID_COMPOSE) {
        char text[96] = "";
        if (!mini_ui_text(title, s.hint != NULL ? s.hint : "", text, sizeof(text), false) || text[0] == '\0' || s.send == NULL) {
            return 0;
        }
        for (char *p = text; *p; p++) {
            if (*p == '&' || *p == '=') {
                *p = ' ';                                 /* the arguments are name=value&name=value: a typed & or = must not change them */
            }
        }
        char a[160];
        snprintf(a, sizeof(a), "%s%stext=%s", args, args[0] ? "&" : "", text);
        if (do_action(c, s.send, a) != 0) {
            return -1;
        }
        return 0;                                         /* a sent message goes back to the thread */
    }

    char view[24];
    snprintf(view, sizeof(view), "%.*s", (int)strcspn(s.source != NULL ? s.source : "", "?"), s.source != NULL ? s.source : "");
    int n = purr_rdv_count(c, s_app, view, args);
    if (n <= -1000) {
        return -1;
    }
    int rows = 0;
    for (int i = 0; i < n && rows < AP_ROWS; i++) {
        int rr = purr_rdv_row(c, s_app, view, args, i, s_rec[rows], AP_REC);
        if (rr == 0) {
            rows++;
        } else if (rr <= -1000) {
            return -1;
        }
    }

    if (s.kind == PURR_UID_DETAIL) {                      /* a record, field by field, as text */
        s_text[0] = '\0';
        size_t tn = 0;
        for (int i = 0; i < rows; i++) {
            for (const char *p = s_rec[i]; *p && tn < sizeof(s_text) - 2;) {
                const char *nl = strchr(p, '\n');
                size_t ll = nl != NULL ? (size_t)(nl - p) : strlen(p);
                const char *eq = memchr(p, '=', ll);
                if (eq != NULL && !(eq - p == 2 && strncmp(p, "id", 2) == 0)) {
                    tn += (size_t)snprintf(s_text + tn, sizeof(s_text) - tn, "%.*s: %.*s\n", (int)(eq - p), p, (int)(ll - (size_t)(eq - p) - 1), eq + 1);
                }
                if (nl == NULL) {
                    break;
                }
                p = nl + 1;
            }
        }
        mini_ui_view(title, s_text[0] ? s_text : "Nothing here.");
        return 0;
    }

    int k = 0;                                            /* the links first (New message, Write), then the rows */
    if (s.links != NULL) {
        const char *p = s.links;
        while (*p && k < AP_ROWS - 1) {
            const char *semi = strchr(p, ';');
            size_t ll = semi != NULL ? (size_t)(semi - p) : strlen(p);
            const char *bar = memchr(p, '|', ll);
            if (bar != NULL) {
                snprintf(s_names[k], sizeof(s_names[k]), "%.*s", (int)(bar - p), p);
                s_subs[k][0] = '\0';
                snprintf(s_tap[k], sizeof(s_tap[k]), "%.*s", (int)(ll - (size_t)(bar - p) - 1), bar + 1);
                k++;
            }
            if (semi == NULL) {
                break;
            }
            p = semi + 1;
        }
    }
    for (int i = 0; i < rows && k < AP_ROWS; i++, k++) {
        ctx_t rc = {s_rec[i], args};
        char value[24], badge[12];                        /* the Mini shows the title and one value (the badge, else the value): there is no room for the sub line */
        purr_uid_expand(s.row_title, field, &rc, s_names[k], sizeof(s_names[k]));
        purr_uid_expand(s.row_value, field, &rc, value, sizeof(value));
        purr_uid_expand(s.row_badge, field, &rc, badge, sizeof(badge));
        snprintf(s_subs[k], sizeof(s_subs[k]), "%.23s", badge[0] && strcmp(badge, "0") != 0 ? badge : value);
        purr_uid_expand(s.tap, field, &rc, s_tap[k], sizeof(s_tap[k]));
    }
    if (k == 0) {
        strcpy(s_names[0], "Nothing here yet");
        s_subs[0][0] = '\0';
        s_tap[0][0] = '\0';
        k = 1;
    }
    for (int i = 0; i < k; i++) {
        s_np[i] = s_names[i];
        s_sp[i] = s_subs[i];
    }
    int pick = mini_ui_list(title, s_np, s_sp, k);
    if (pick < 0) {
        return 0;
    }
    char target[24], targs[96], expanded[96];
    int kind = purr_uid_tap(s_tap[pick], target, sizeof(target), targs, sizeof(targs));
    if (kind == PURR_UID_TAP_OPEN) {
        purr_uid_expand(targs, field, &none, expanded, sizeof(expanded));
        snprintf(next_screen, 24, "%s", target);
        snprintf(next_args, 96, "%s", expanded);
        return 1;
    }
    if (kind == PURR_UID_TAP_ACTION) {
        purr_uid_expand(targs, field, &none, expanded, sizeof(expanded));
        if (do_action(c, target, expanded) != 0) {
            return -1;
        }
    }
    return 2;
}

static int open_app(purr_rdc_t *c, const char *name, int start)
{
    size_t n = 0;
    if (start) {                                          /* installed there but not running: the host starts it, and says whether it serves views */
        mini_ui_status(name, "Starting it on the server...", "");
        int orc = purr_rdv_open(c, name);
        if (orc <= -1000) {
            return -1;
        }
        if (orc != 0) {
            mini_ui_status(name, orc == -3 ? "It draws its own screen:" : "It could not be started", orc == -3 ? "open it on the server" : "on the server");
            pause_ms(2200);
            return 0;
        }
    }
    snprintf(s_app, sizeof(s_app), "%s", name);
    mini_ui_status(name, "Asking the server for its screens...", "");
    int rc = purr_rdv_desc(c, name, "ipod-mini", s_blob, sizeof(s_blob), &n);
    if (rc <= -1000) {
        return -1;
    }
    if (rc != 0 || n == 0) {
        mini_ui_status(name, "It did not send a screen", "to paint");
        pause_ms(1800);
        return 0;
    }
    s_blob_len = n;
    int depth = 0;
    snprintf(s_stk_screen[0], sizeof(s_stk_screen[0]), "home");
    s_stk_args[0][0] = '\0';
    while (depth >= 0) {
        char ns[24], na[96];
        int r = show(c, s_stk_screen[depth], s_stk_args[depth], ns, na);
        if (r < 0) {
            return -1;
        }
        if (r == 1 && depth + 1 < AP_DEPTH) {
            depth++;
            snprintf(s_stk_screen[depth], sizeof(s_stk_screen[depth]), "%s", ns);
            snprintf(s_stk_args[depth], sizeof(s_stk_args[depth]), "%s", na);
        } else if (r == 0) {
            depth--;
        }                                                 /* 2: the same screen again, with fresh rows */
    }
    return 0;
}

int mini_apps_run(mini_shell_io_t *io)
{
    purr_rdc_t c;
    mini_link_rdc_init(io, &c);
    purr_rdv_hello(&c, "ipod-mini");
    static char list[300];
    static char names[AP_ROWS][24];
    static uint8_t inst[AP_ROWS];
    static const char *np[AP_ROWS], *sp[AP_ROWS];
    for (;;) {
        list[0] = '\0';
        int rc = purr_rdv_apps(&c, list, sizeof(list));
        if (rc <= -1000) {
            return -1;
        }
        int n = 0;
        for (char *p = list; *p && n < AP_ROWS;) {
            char *nl = strchr(p, '\n');
            size_t l = nl != NULL ? (size_t)(nl - p) : strlen(p);
            int q = l > 0 && p[0] == '?';                  /* "?name": installed on the server, not running */
            if (l > (size_t)q && l - (size_t)q < sizeof(names[0])) {
                inst[n] = (uint8_t)q;
                snprintf(names[n], sizeof(names[n]), "%.*s", (int)(l - (size_t)q), p + q);
                np[n] = names[n];
                sp[n] = "";
                n++;
            }
            if (nl == NULL) {
                break;
            }
            p = nl + 1;
        }
        if (n == 0) {
            return 1;
        }
        int pick = mini_ui_menu("Apps", np, sp, n);
        if (pick < 0) {
            return 0;
        }
        if (open_app(&c, names[pick], inst[pick]) != 0) {
            return -1;
        }
    }
}
