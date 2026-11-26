/* purr_rdterm.c - see purr_rdterm.h. */
#include "purr_rdterm.h"

#include <string.h>

static int printable(unsigned char c) { return c >= 0x20 && c <= 0x7E; }

static size_t clean_copy(char *dst, int cap, const uint8_t *src, int n)
{
    size_t k = 0;
    for (int i = 0; i < n && k + 1 < (size_t)cap; i++) {
        if (printable(src[i])) {
            dst[k++] = (char)src[i];
        } else if (src[i] == '\t') {
            dst[k++] = ' ';
        }
    }
    dst[k] = '\0';
    return k;
}

int purr_rdt_login_put(const char *user, const char *pass, uint8_t *out, int cap)
{
    size_t ul = strlen(user), pl = strlen(pass);
    if (ul == 0 || ul >= PURR_RDT_MAX_NAME || pl == 0 || pl > 64 || (int)(3 + ul + pl) > cap) {
        return -1;
    }
    int k = 0;
    out[k++] = PURR_RDT_LOGIN;
    out[k++] = (uint8_t)ul;
    memcpy(out + k, user, ul);
    k += (int)ul;
    out[k++] = (uint8_t)pl;
    memcpy(out + k, pass, pl);
    k += (int)pl;
    return k;
}

int purr_rdt_login_get(const uint8_t *in, int n, char *user, int ucap, char *pass, int pcap)
{
    if (n < 4 || in[0] != PURR_RDT_LOGIN) {
        return -1;
    }
    int ul = in[1];
    if (ul == 0 || ul >= PURR_RDT_MAX_NAME || 2 + ul + 1 > n) {
        return -1;
    }
    int pl = in[2 + ul];
    if (pl == 0 || pl > 64 || 3 + ul + pl > n || ul >= ucap || pl >= pcap) {
        return -1;
    }
    memcpy(user, in + 2, (size_t)ul);
    user[ul] = '\0';
    memcpy(pass, in + 3 + ul, (size_t)pl);
    pass[pl] = '\0';
    for (int i = 0; i < ul; i++) {                              /* a name is printable and has no space */
        if (!printable((unsigned char)user[i]) || user[i] == ' ') {
            return -1;
        }
    }
    return 0;
}

int purr_rdt_text_put(uint8_t kind, const char *text, uint8_t *out, int cap)
{
    size_t l = strlen(text);
    if (l > PURR_RDT_MAX_TEXT || (int)(1 + l) > cap) {
        return -1;
    }
    out[0] = kind;
    memcpy(out + 1, text, l);
    return (int)(1 + l);
}

int purr_rdt_text_get(uint8_t kind, const uint8_t *in, int n, char *text, int cap)
{
    if (n < 1 || in[0] != kind || n - 1 > PURR_RDT_MAX_TEXT || cap < 1) {
        return -1;
    }
    clean_copy(text, cap, in + 1, n - 1);
    return 0;
}

int purr_rdt_result_put(int ok, const char *text, uint8_t *out, int cap)
{
    size_t l = strlen(text);
    if (l > PURR_RDT_MAX_TEXT || (int)(2 + l) > cap) {
        return -1;
    }
    out[0] = PURR_RDT_RESULT;
    out[1] = ok ? 1 : 0;
    memcpy(out + 2, text, l);
    return (int)(2 + l);
}

int purr_rdt_result_get(const uint8_t *in, int n, int *ok, char *text, int cap)
{
    if (n < 2 || in[0] != PURR_RDT_RESULT || n - 2 > PURR_RDT_MAX_TEXT || in[1] > 1 || cap < 1) {
        return -1;
    }
    *ok = in[1];
    clean_copy(text, cap, in + 2, n - 2);
    return 0;
}

int purr_rdt_done_put(int rc, uint8_t *out, int cap)
{
    if (cap < 2) {
        return -1;
    }
    out[0] = PURR_RDT_DONE;
    out[1] = (uint8_t)(int8_t)(rc < -128 ? -128 : (rc > 127 ? 127 : rc));
    return 2;
}

int purr_rdt_done_get(const uint8_t *in, int n, int *rc)
{
    if (n != 2 || in[0] != PURR_RDT_DONE) {
        return -1;
    }
    *rc = (int8_t)in[1];
    return 0;
}

/* ---------------------------------------------------------------- the screen */

void purr_rdt_screen_init(purr_rdt_screen_t *s)
{
    memset(s, 0, sizeof(*s));
    s->count = 1;
}

static void new_row(purr_rdt_screen_t *s)
{
    if (s->count < PURR_RDT_ROWS) {
        s->count++;
    } else {
        memmove(s->rows[0], s->rows[1], (size_t)(PURR_RDT_ROWS - 1) * (PURR_RDT_COLS + 1));
    }
    s->rows[s->count - 1][0] = '\0';
    s->col = 0;
}

void purr_rdt_screen_write(purr_rdt_screen_t *s, const char *text)
{
    for (; *text; text++) {
        unsigned char c = (unsigned char)*text;
        if (c == '\n') {
            new_row(s);
            continue;
        }
        if (c == '\t') {
            c = ' ';
        }
        if (!printable(c)) {
            continue;
        }
        if (s->col >= PURR_RDT_COLS) {
            new_row(s);
        }
        char *row = s->rows[s->count - 1];
        row[s->col++] = (char)c;
        row[s->col] = '\0';
    }
}

const char *purr_rdt_screen_row(const purr_rdt_screen_t *s, int back)
{
    int i = s->count - 1 - back;
    return (back < 0 || i < 0) ? "" : s->rows[i];
}

/* ---------------------------------------------------------------- the local commands */

static size_t put(char *out, size_t cap, size_t k, const char *t)
{
    while (*t && k + 1 < cap) {
        out[k++] = *t++;
    }
    out[k] = '\0';
    return k;
}

int purr_rdt_local(const char *line, int remote_open, purr_rdt_info_fn info, void *ctx, char *out, size_t cap)
{
    if (cap == 0) {
        return PURR_RDT_L_NOT_LOCAL;
    }
    out[0] = '\0';
    while (*line == ' ') {
        line++;
    }
    int bang = *line == '!';
    if (remote_open && !bang) {
        return PURR_RDT_L_NOT_LOCAL;                          /* everything goes to the host, except what starts with ! */
    }
    if (bang) {
        line++;
    }
    char cmd[16];
    size_t k = 0;
    while (line[k] && line[k] != ' ' && k < sizeof(cmd) - 1) {
        cmd[k] = line[k];
        k++;
    }
    cmd[k] = '\0';
    const char *rest = line + k;
    while (*rest == ' ') {
        rest++;
    }
    static const char *const names[] = {"help", "clear", "version", "uptime", "mem", "wifi", "ip", "host", "connect", "disconnect", "exit"};
    int known = 0;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        known |= strcmp(cmd, names[i]) == 0;
    }
    if (!known) {
        if (!bang && cmd[0] == '\0') {
            return PURR_RDT_L_DONE;
        }
        if (bang || !remote_open) {
            put(out, cap, 0, "not a local command (type help)\n");
            return PURR_RDT_L_DONE;
        }
        return PURR_RDT_L_NOT_LOCAL;
    }
    if (*rest != '\0') {
        put(out, cap, 0, "usage: ");
        put(out, cap, strlen(out), cmd);
        put(out, cap, strlen(out), " (no arguments)\n");
        return PURR_RDT_L_DONE;
    }
    if (strcmp(cmd, "help") == 0) {
        put(out, cap, 0,
            "local: help clear version uptime mem\n"
            "       wifi ip host connect exit\n"
            "connect opens a shell on the paired\n"
            "host (account and password). While\n"
            "it is open, type !help for these.\n");
        return PURR_RDT_L_DONE;
    }
    if (strcmp(cmd, "clear") == 0) {
        return PURR_RDT_L_CLEAR;
    }
    if (strcmp(cmd, "connect") == 0) {
        return PURR_RDT_L_CONNECT;
    }
    if (strcmp(cmd, "disconnect") == 0) {
        return PURR_RDT_L_DISCONNECT;
    }
    if (strcmp(cmd, "exit") == 0) {
        return PURR_RDT_L_EXIT;
    }
    char v[64];
    if (info == NULL || info(ctx, cmd, v, sizeof(v)) != 0) {
        put(out, cap, 0, "not known\n");
        return PURR_RDT_L_DONE;
    }
    size_t o = put(out, cap, 0, v);
    put(out, cap, o, "\n");
    return PURR_RDT_L_DONE;
}
