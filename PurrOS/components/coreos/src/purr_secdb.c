/* The security database (purr_secdb.h). Nothing is copied out of the text: each question walks the lines, so a database costs its own
 * bytes and no more. */
#include "purr_secdb.h"

#include <stdio.h>
#include <string.h>

#include "purr_abi.h"
#include "purr_util.h"

typedef struct {
    const char *p, *end;
} span_t;

/* The next line, without its end. 0 when there are no more. */
static int next_line(span_t *s, span_t *line)
{
    if (s->p >= s->end) {
        return 0;
    }
    const char *nl = memchr(s->p, '\n', (size_t)(s->end - s->p));
    line->p = s->p;
    line->end = nl != NULL ? nl : s->end;
    s->p = nl != NULL ? nl + 1 : s->end;
    while (line->end > line->p && (line->end[-1] == '\r' || line->end[-1] == ' ' || line->end[-1] == '\t')) {
        line->end--;
    }
    while (line->p < line->end && (*line->p == ' ' || *line->p == '\t')) {
        line->p++;
    }
    return 1;
}

/* The next word of a line. 0 when there are none. */
static int next_word(span_t *line, span_t *w)
{
    while (line->p < line->end && (*line->p == ' ' || *line->p == '\t')) {
        line->p++;
    }
    if (line->p >= line->end) {
        return 0;
    }
    w->p = line->p;
    while (line->p < line->end && *line->p != ' ' && *line->p != '\t') {
        line->p++;
    }
    w->end = line->p;
    return 1;
}

static int word_is(span_t w, const char *s)
{
    size_t n = strlen(s);
    return (size_t)(w.end - w.p) == n && memcmp(w.p, s, n) == 0;
}

/* The rest of the line, from its first word. */
static span_t rest_of(span_t line)
{
    while (line.p < line.end && (*line.p == ' ' || *line.p == '\t')) {
        line.p++;
    }
    return line;
}

static int copy_word(span_t w, char *out, size_t cap)
{
    size_t n = (size_t)(w.end - w.p);
    if (n == 0 || n >= cap) {
        return 0;
    }
    memcpy(out, w.p, n);
    out[n] = '\0';
    return 1;
}

static int number(span_t w, uint32_t min, uint32_t max, uint32_t *out)
{
    uint64_t v = 0;
    if (w.p >= w.end || w.end - w.p > 10) {
        return 0;
    }
    for (const char *c = w.p; c < w.end; c++) {
        if (*c < '0' || *c > '9') {
            return 0;
        }
        v = v * 10 + (uint64_t)(*c - '0');
    }
    if (v < min || v > max) {
        return 0;
    }
    *out = (uint32_t)v;
    return 1;
}

static int date(span_t w, char out[PURR_SECDB_DATE_LEN])
{
    if (!copy_word(w, out, PURR_SECDB_DATE_LEN) || strlen(out) != 10) {
        return 0;
    }
    for (int i = 0; i < 10; i++) {
        if (i == 4 || i == 7 ? out[i] != '-' : out[i] < '0' || out[i] > '9') {
            return 0;
        }
    }
    int month = (out[5] - '0') * 10 + (out[6] - '0'), day = (out[8] - '0') * 10 + (out[9] - '0');
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

static int hex_nibble(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static int sha_word(span_t w, uint8_t out[32])
{
    if (w.end - w.p != 64) {
        return 0;
    }
    for (int i = 0; i < 32; i++) {
        int hi = hex_nibble(w.p[2 * i]), lo = hex_nibble(w.p[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return 0;
        }
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return 1;
}

/* One block or blockhash line, the directive already taken off. 0 when it is not well formed. */
typedef struct {
    char app[32];               /* "" for a hash line */
    char version[12];
    uint8_t sha256[32];
    span_t reason;
} block_t;

static int read_block(span_t line, int by_hash, block_t *b)
{
    span_t w;
    memset(b, 0, sizeof(*b));
    if (by_hash) {
        if (!next_word(&line, &w) || !sha_word(w, b->sha256)) {
            return 0;
        }
    } else {
        if (!next_word(&line, &w) || !copy_word(w, b->app, sizeof(b->app)) || !purr_name_is_safe(b->app, sizeof(b->app))) {
            return 0;
        }
        uint32_t packed;
        if (!next_word(&line, &w) || !copy_word(w, b->version, sizeof(b->version))) {
            return 0;
        }
        if (strcmp(b->version, "*") != 0 && purr_version_parse(b->version, sizeof(b->version), &packed) != 0) {
            return 0;
        }
    }
    b->reason = rest_of(line);
    return b->reason.end > b->reason.p;             /* every block says why: the person is shown it */
}

static int bad(char *why, size_t cap, const char *what, int line)
{
    if (why != NULL && cap > 0) {
        snprintf(why, cap, "line %d: %s", line, what);
    }
    return -1;
}

int purr_secdb_parse(purr_secdb_t *db, const char *text, size_t len, char *why, size_t cap)
{
    memset(db, 0, sizeof(*db));
    if (text == NULL || len == 0 || len > PURR_SECDB_MAX_BYTES) {
        return bad(why, cap, "empty or too big", 0);
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (!(c == '\n' || c == '\r' || c == '\t' || (c >= 0x20 && c < 0x7F))) {
            return bad(why, cap, "not plain text", 0);
        }
    }
    span_t s = {text, text + len}, line, w;
    int n = 0, seen_magic = 0, seen_serial = 0, seen_issued = 0;
    while (next_line(&s, &line)) {
        n++;
        if (line.end - line.p > PURR_SECDB_MAX_LINE) {
            return bad(why, cap, "too long", n);
        }
        if (line.p == line.end || *line.p == '#') {
            continue;
        }
        if (!next_word(&line, &w)) {
            continue;
        }
        if (!seen_magic) {
            span_t v;
            if (!word_is(w, "purrsecdb") || !next_word(&line, &v) || !word_is(v, "1")) {
                return bad(why, cap, "not a security database this build reads", n);
            }
            seen_magic = 1;
        } else if (word_is(w, "serial")) {
            span_t v;
            if (seen_serial++ || !next_word(&line, &v) || !number(v, 1, UINT32_MAX, &db->serial)) {
                return bad(why, cap, "bad serial", n);
            }
        } else if (word_is(w, "issued")) {
            span_t v;
            if (seen_issued++ || !next_word(&line, &v) || !date(v, db->issued)) {
                return bad(why, cap, "bad date", n);
            }
        } else if (word_is(w, "block") || word_is(w, "blockhash")) {
            block_t b;
            if (!read_block(line, word_is(w, "blockhash"), &b)) {
                return bad(why, cap, "bad block", n);
            }
            db->blocks++;
            db->hashes += word_is(w, "blockhash");
        } else if (word_is(w, "limit")) {
            span_t which, v;
            if (!next_word(&line, &which) || !next_word(&line, &v)) {
                return bad(why, cap, "bad limit", n);
            }
            if (word_is(which, "flood") && !number(v, 50, 2000, &db->flood)) {
                return bad(why, cap, "bad limit", n);
            }
            if (word_is(which, "denied") && !number(v, 2, 20, &db->denied)) {
                return bad(why, cap, "bad limit", n);
            }
        }
    }
    if (!seen_magic || !seen_serial || !seen_issued) {
        return bad(why, cap, "no header, serial or date", n);
    }
    db->text = text;
    db->len = len;
    return 0;
}

static int same_name(const char *a, const char *b)
{
    for (;; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) {
            return 0;
        }
        if (x == '\0') {
            return 1;
        }
    }
}

static int same_version(const char *listed, const char *version)
{
    uint32_t a, b;
    if (strcmp(listed, "*") == 0) {
        return 1;
    }
    if (version == NULL) {
        return 0;
    }
    if (purr_version_parse(listed, strlen(listed), &a) == 0 && purr_version_parse(version, strlen(version), &b) == 0) {
        return a == b;
    }
    return strcmp(listed, version) == 0;
}

int purr_secdb_blocks(const purr_secdb_t *db, const char *app, const char *version, const uint8_t *payload_sha256, char *reason, size_t cap)
{
    if (db == NULL || db->text == NULL) {
        return 0;
    }
    span_t s = {db->text, db->text + db->len}, line, w;
    while (next_line(&s, &line)) {
        if (!next_word(&line, &w) || !(word_is(w, "block") || word_is(w, "blockhash"))) {
            continue;
        }
        int by_hash = word_is(w, "blockhash");
        block_t b;
        if (!read_block(line, by_hash, &b)) {
            continue;
        }
        int hit = by_hash ? payload_sha256 != NULL && memcmp(b.sha256, payload_sha256, 32) == 0
                          : app != NULL && same_name(b.app, app) && same_version(b.version, version);
        if (hit) {
            if (reason != NULL && cap > 0) {
                size_t n = (size_t)(b.reason.end - b.reason.p);
                if (n >= cap) {
                    n = cap - 1;
                }
                memcpy(reason, b.reason.p, n);
                reason[n] = '\0';
            }
            return 1;
        }
    }
    return 0;
}

int purr_secdb_blocks_image(const purr_secdb_t *db, const void *image, size_t len, char *reason, size_t cap)
{
    purr_image_header_t h;
    if (db == NULL || image == NULL || len < sizeof(h)) {
        return 0;
    }
    memcpy(&h, image, sizeof(h));
    if (h.magic != PURR_IMAGE_MAGIC || (uint64_t)h.payload_offset + h.payload_size > len) {
        return 0;
    }
    char app[sizeof(h.name) + 1], version[sizeof(h.version) + 1];
    memcpy(app, h.name, sizeof(h.name));
    app[sizeof(h.name)] = '\0';
    memcpy(version, h.version, sizeof(h.version));
    version[sizeof(h.version)] = '\0';
    uint8_t digest[32];
    if (db->hashes > 0) {
        purr_sha256((const uint8_t *)image + h.payload_offset, h.payload_size, digest);
    }
    return purr_secdb_blocks(db, app, version, db->hashes > 0 ? digest : NULL, reason, cap);
}

const purr_secdb_t *purr_secdb_choose(const purr_secdb_t *builtin, const purr_secdb_t *update, uint32_t floor)
{
    if (update != NULL && update->text != NULL && (builtin == NULL || update->serial > builtin->serial) && update->serial >= floor) {
        return update;
    }
    return builtin;
}
