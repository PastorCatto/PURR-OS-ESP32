/*
 * purr_libc.c - the part of the C library the Doom engine uses, because PURR apps get none: a first-fit allocator over the game's memory block, memory and string
 * functions, printf and sscanf (only what the engine asks for), and FILE over PURR's two file catcalls: the app's own folder for saves and settings (relative
 * paths), and read-only files on the SD card (paths under /sd/) for the game data. GPL-2.0-or-later, like the engine.
 */
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <sys/stat.h>

#include "purr_catcalls.h"
#include "purr_libc.h"

int errno;

typedef uint32_t __attribute__((may_alias)) word_t;

/* ---------------------------------------------------------------- memory */

#define ALIGN16(n) (((n) + 15u) & ~(size_t)15)

typedef struct {
    uint32_t size;          /* the whole block, header included, a multiple of 16 */
    uint32_t prev;          /* the size of the block before it, 0 for the first */
    uint32_t used;
    uint32_t pad;
} hdr_t;

static uint8_t *s_heap;
static uint32_t s_heap_size;

void purr_heap_init(void *block, size_t size)
{
    s_heap = NULL;
    s_heap_size = 0;
    uintptr_t a = ((uintptr_t)block + 15u) & ~(uintptr_t)15;
    size_t lost = a - (uintptr_t)block;
    if (block == NULL || size < lost + 64) {
        return;
    }
    s_heap = (uint8_t *)a;
    s_heap_size = (uint32_t)((size - lost) & ~(size_t)15);
    hdr_t *h = (hdr_t *)s_heap;
    h->size = s_heap_size;
    h->prev = 0;
    h->used = 0;
}

static hdr_t *after(hdr_t *h)
{
    uint8_t *n = (uint8_t *)h + h->size;
    return n < s_heap + s_heap_size ? (hdr_t *)n : NULL;
}

/* A free block takes in the free one after it, and the block beyond learns its new neighbour. */
static void join_next(hdr_t *h)
{
    hdr_t *n = after(h);
    if (n != NULL && !n->used) {
        h->size += n->size;
    }
    n = after(h);
    if (n != NULL) {
        n->prev = h->size;
    }
}

static void split(hdr_t *h, uint32_t need)
{
    if (h->size < need + sizeof(hdr_t) + 16) {
        return;
    }
    hdr_t *r = (hdr_t *)((uint8_t *)h + need);
    r->size = h->size - need;
    r->prev = need;
    r->used = 0;
    h->size = need;
    join_next(r);
}

static uint32_t block_for(size_t n)
{
    return (uint32_t)(ALIGN16(n ? n : 1) + sizeof(hdr_t));
}

void *malloc(size_t n)
{
    if (s_heap == NULL || n >= s_heap_size) {
        errno = ENOMEM;
        return NULL;
    }
    uint32_t need = block_for(n);
    for (hdr_t *h = (hdr_t *)s_heap; h != NULL; h = after(h)) {
        if (!h->used && h->size >= need) {
            split(h, need);
            h->used = 1;
            return h + 1;
        }
    }
    errno = ENOMEM;
    return NULL;
}

void free(void *p)
{
    if (p == NULL) {
        return;
    }
    hdr_t *h = (hdr_t *)p - 1;
    if (!h->used) {
        return;
    }
    h->used = 0;
    join_next(h);
    if (h->prev != 0) {
        hdr_t *b = (hdr_t *)((uint8_t *)h - h->prev);
        if (!b->used) {
            join_next(b);
        }
    }
}

void *calloc(size_t n, size_t size)
{
    if (size != 0 && n > s_heap_size / size) {
        errno = ENOMEM;
        return NULL;
    }
    void *p = malloc(n * size);
    if (p != NULL) {
        memset(p, 0, n * size);
    }
    return p;
}

void *realloc(void *p, size_t n)
{
    if (p == NULL) {
        return malloc(n);
    }
    if (n == 0) {
        free(p);
        return NULL;
    }
    if (n >= s_heap_size) {
        errno = ENOMEM;
        return NULL;
    }
    hdr_t *h = (hdr_t *)p - 1;
    uint32_t need = block_for(n);
    if (need <= h->size) {
        return p;
    }
    hdr_t *nx = after(h);
    if (nx != NULL && !nx->used && h->size + nx->size >= need) {
        h->size += nx->size;
        hdr_t *beyond = after(h);
        if (beyond != NULL) {
            beyond->prev = h->size;
        }
        split(h, need);
        return p;
    }
    void *q = malloc(n);
    if (q != NULL) {
        memcpy(q, p, h->size - sizeof(hdr_t));
        free(p);
    }
    return q;
}

/* ---------------------------------------------------------------- memory and strings */

void *memcpy(void *d, const void *s, size_t n)
{
    uint8_t *dp = d;
    const uint8_t *sp = s;
    if ((((uintptr_t)dp | (uintptr_t)sp) & 3u) == 0) {
        word_t *dw = (word_t *)dp;
        const word_t *sw = (const word_t *)sp;
        for (; n >= 16; n -= 16, dw += 4, sw += 4) {
            word_t a = sw[0], b = sw[1], c = sw[2], e = sw[3];
            dw[0] = a;
            dw[1] = b;
            dw[2] = c;
            dw[3] = e;
        }
        for (; n >= 4; n -= 4) {
            *dw++ = *sw++;
        }
        dp = (uint8_t *)dw;
        sp = (const uint8_t *)sw;
    }
    while (n-- > 0) {
        *dp++ = *sp++;
    }
    return d;
}

void *memmove(void *d, const void *s, size_t n)
{
    uint8_t *dp = d;
    const uint8_t *sp = s;
    if (dp <= sp || dp >= sp + n) {
        while (n-- > 0) {
            *dp++ = *sp++;
        }
    } else {
        while (n-- > 0) {
            dp[n] = sp[n];
        }
    }
    return d;
}

void *memset(void *d, int c, size_t n)
{
    uint8_t *dp = d;
    while (n > 0 && ((uintptr_t)dp & 3u) != 0) {
        *dp++ = (uint8_t)c;
        n--;
    }
    word_t w = (uint8_t)c * 0x01010101u;
    word_t *dw = (word_t *)dp;
    for (; n >= 4; n -= 4) {
        *dw++ = w;
    }
    dp = (uint8_t *)dw;
    while (n-- > 0) {
        *dp++ = (uint8_t)c;
    }
    return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *x = a, *y = b;
    for (; n > 0; n--, x++, y++) {
        if (*x != *y) {
            return *x - *y;
        }
    }
    return 0;
}

size_t strlen(const char *s)
{
    const char *p = s;
    while (*p != '\0') {
        p++;
    }
    return (size_t)(p - s);
}

char *strcpy(char *d, const char *s)
{
    char *p = d;
    while ((*p++ = *s++) != '\0') {
    }
    return d;
}

char *strncpy(char *d, const char *s, size_t n)
{
    size_t i = 0;
    for (; i < n && s[i] != '\0'; i++) {
        d[i] = s[i];
    }
    for (; i < n; i++) {
        d[i] = '\0';
    }
    return d;
}

char *strcat(char *d, const char *s)
{
    strcpy(d + strlen(d), s);
    return d;
}

char *strncat(char *d, const char *s, size_t n)
{
    char *p = d + strlen(d);
    for (; n > 0 && *s != '\0'; n--) {
        *p++ = *s++;
    }
    *p = '\0';
    return d;
}

int strcmp(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return (uint8_t)*a - (uint8_t)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n > 0; n--, a++, b++) {
        if (*a != *b || *a == '\0') {
            return (uint8_t)*a - (uint8_t)*b;
        }
    }
    return 0;
}

int strcasecmp(const char *a, const char *b)
{
    while (*a != '\0' && tolower((uint8_t)*a) == tolower((uint8_t)*b)) {
        a++;
        b++;
    }
    return tolower((uint8_t)*a) - tolower((uint8_t)*b);
}

int strncasecmp(const char *a, const char *b, size_t n)
{
    for (; n > 0; n--, a++, b++) {
        int x = tolower((uint8_t)*a), y = tolower((uint8_t)*b);
        if (x != y || x == '\0') {
            return x - y;
        }
    }
    return 0;
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c) {
            return (char *)s;
        }
        if (*s == '\0') {
            return NULL;
        }
    }
}

char *strrchr(const char *s, int c)
{
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c) {
            last = s;
        }
        if (*s == '\0') {
            return (char *)last;
        }
    }
}

char *strstr(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (n == 0) {
        return (char *)hay;
    }
    for (; *hay != '\0'; hay++) {
        if (strncmp(hay, needle, n) == 0) {
            return (char *)hay;
        }
    }
    return NULL;
}

char *strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    return p != NULL ? memcpy(p, s, n) : NULL;
}

char *strerror(int err)
{
    (void)err;
    return (char *)"error";
}

/* ---------------------------------------------------------------- characters and numbers */

int isdigit(int c) { return c >= '0' && c <= '9'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isalpha(int c) { return isupper(c) || islower(c); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int isprint(int c) { return c >= 32 && c < 127; }
int toupper(int c) { return islower(c) ? c - 'a' + 'A' : c; }
int tolower(int c) { return isupper(c) ? c - 'A' + 'a' : c; }

int abs(int v) { return v < 0 ? (int)(0u - (unsigned)v) : v; }
long labs(long v) { return v < 0 ? (long)(0ul - (unsigned long)v) : v; }
double fabs(double v) { return __builtin_fabs(v); }

static int digit_of(int c)
{
    if (isdigit(c)) {
        return c - '0';
    }
    return isalpha(c) ? tolower(c) - 'a' + 10 : 99;
}

long strtol(const char *s, char **end, int base)
{
    const char *p = s;
    while (isspace((uint8_t)*p)) {
        p++;
    }
    int neg = *p == '-';
    if (*p == '-' || *p == '+') {
        p++;
    }
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && digit_of((uint8_t)p[2]) < 16) {
        p += 2;
        base = 16;
    } else if (base == 0) {
        base = p[0] == '0' ? 8 : 10;
    }
    unsigned long v = 0;
    const char *first = p;
    while (digit_of((uint8_t)*p) < base) {
        v = v * (unsigned long)base + (unsigned long)digit_of((uint8_t)*p);
        p++;
    }
    if (end != NULL) {
        *end = (char *)(p == first ? s : p);
    }
    return (long)(neg ? 0ul - v : v);
}

int atoi(const char *s) { return (int)strtol(s, NULL, 10); }

double atof(const char *s)
{
    while (isspace((uint8_t)*s)) {
        s++;
    }
    int neg = *s == '-';
    if (*s == '-' || *s == '+') {
        s++;
    }
    double v = 0;
    while (isdigit((uint8_t)*s)) {
        v = v * 10 + (*s++ - '0');
    }
    if (*s == '.') {
        double f = 0.1;
        for (s++; isdigit((uint8_t)*s); s++, f /= 10) {
            v += (*s - '0') * f;
        }
    }
    return neg ? -v : v;
}

char *getenv(const char *name)
{
    (void)name;
    return NULL;
}

int system(const char *cmd)
{
    (void)cmd;
    return -1;
}

void exit(int code)
{
    purr_doom_exit(code);       /* returns only for 0: the engine finishes the frame and the platform closes the app */
}

void abort(void)
{
    purr_doom_exit(-1);
    for (;;) {
    }
}

/* ---------------------------------------------------------------- printf */

typedef struct {
    char *buf;
    size_t cap, len;
} out_t;

static void put(out_t *o, char c)
{
    if (o->len + 1 < o->cap) {
        o->buf[o->len] = c;
    }
    o->len++;
}

static void put_field(out_t *o, const char *s, size_t n, const char *prefix, int width, int zeros, int left, char pad)
{
    size_t np = strlen(prefix);
    size_t total = np + (size_t)zeros + n;
    size_t fill = width > 0 && (size_t)width > total ? (size_t)width - total : 0;
    if (!left && pad == ' ') {
        for (; fill > 0; fill--) {
            put(o, ' ');
        }
    }
    while (*prefix != '\0') {
        put(o, *prefix++);
    }
    if (!left && pad == '0') {
        for (; fill > 0; fill--) {
            put(o, '0');
        }
    }
    for (; zeros > 0; zeros--) {
        put(o, '0');
    }
    for (size_t i = 0; i < n; i++) {
        put(o, s[i]);
    }
    for (; fill > 0; fill--) {
        put(o, ' ');
    }
}

static size_t to_digits(char *end, unsigned long long v, unsigned base, int upper)
{
    const char *d = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char *p = end;
    do {
        *--p = d[v % base];
        v /= base;
    } while (v != 0);
    return (size_t)(end - p);
}

static void put_double(out_t *o, double v, int width, int prec, int left, char pad, const char *sign)
{
    char tmp[48];
    if (prec < 0) {
        prec = 6;
    }
    if (prec > 9) {
        prec = 9;
    }
    if (v < 0) {
        sign = "-";
        v = -v;
    }
    if (!(v < 1e18)) {
        put_field(o, "inf", 3, sign, width, 0, left, ' ');
        return;
    }
    unsigned long long scale = 1;
    for (int i = 0; i < prec; i++) {
        scale *= 10;
    }
    unsigned long long whole = (unsigned long long)v;
    unsigned long long frac = (unsigned long long)((v - (double)whole) * (double)scale + 0.5);
    if (frac >= scale) {
        whole++;
        frac -= scale;
    }
    char *end = tmp + sizeof(tmp);
    char *p = end;
    if (prec > 0) {
        for (int i = 0; i < prec; i++) {
            *--p = (char)('0' + frac % 10);
            frac /= 10;
        }
        *--p = '.';
    }
    p -= to_digits(p, whole, 10, 0);
    put_field(o, p, (size_t)(end - p), sign, width, 0, left, pad);
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap)
{
    out_t o = {buf, cap, 0};
    for (; *fmt != '\0'; fmt++) {
        if (*fmt != '%') {
            put(&o, *fmt);
            continue;
        }
        fmt++;
        int left = 0, alt = 0;
        char pad = ' ';
        const char *sign = "";
        for (;; fmt++) {
            if (*fmt == '-') {
                left = 1;
            } else if (*fmt == '0') {
                pad = '0';
            } else if (*fmt == '+') {
                sign = "+";
            } else if (*fmt == ' ') {
                sign = sign[0] ? sign : " ";
            } else if (*fmt == '#') {
                alt = 1;
            } else {
                break;
            }
        }
        int width = 0, prec = -1;
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                left = 1;
                width = -width;
            }
            fmt++;
        }
        while (isdigit((uint8_t)*fmt)) {
            width = width * 10 + (*fmt++ - '0');
        }
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') {
                prec = va_arg(ap, int);
                fmt++;
            }
            while (isdigit((uint8_t)*fmt)) {
                prec = prec * 10 + (*fmt++ - '0');
            }
        }
        int longs = 0, size = 0;
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'z') {
            longs += *fmt == 'l';
            size += *fmt == 'z';
            fmt++;
        }
        char tmp[32];
        char *end = tmp + sizeof(tmp);
        switch (*fmt) {
        case 'd':
        case 'i': {
            long long v = longs >= 2 ? va_arg(ap, long long) : longs == 1 ? va_arg(ap, long) : size ? (long long)va_arg(ap, ptrdiff_t) : va_arg(ap, int);
            const char *s = v < 0 ? "-" : sign;
            unsigned long long m = v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v;
            size_t n = prec == 0 && m == 0 ? 0 : to_digits(end, m, 10, 0);
            int zeros = prec > (int)n ? prec - (int)n : 0;
            put_field(&o, end - n, n, s, width, zeros, left, prec >= 0 ? ' ' : pad);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'o': {
            unsigned long long v = longs >= 2 ? va_arg(ap, unsigned long long) : longs == 1 ? va_arg(ap, unsigned long) :
                                   size ? (unsigned long long)va_arg(ap, size_t) : va_arg(ap, unsigned);
            unsigned base = *fmt == 'u' ? 10u : *fmt == 'o' ? 8u : 16u;
            size_t n = prec == 0 && v == 0 ? 0 : to_digits(end, v, base, *fmt == 'X');
            int zeros = prec > (int)n ? prec - (int)n : 0;
            put_field(&o, end - n, n, alt && base == 16 && v ? (*fmt == 'X' ? "0X" : "0x") : "", width, zeros, left, prec >= 0 ? ' ' : pad);
            break;
        }
        case 'p': {
            size_t n = to_digits(end, (unsigned long long)(uintptr_t)va_arg(ap, void *), 16, 0);
            put_field(&o, end - n, n, "0x", width, 0, left, ' ');
            break;
        }
        case 'c': {
            char c = (char)va_arg(ap, int);
            put_field(&o, &c, 1, "", width, 0, left, ' ');
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (s == NULL) {
                s = "(null)";
            }
            size_t n = 0;
            while ((prec < 0 || n < (size_t)prec) && s[n] != '\0') {
                n++;
            }
            put_field(&o, s, n, "", width, 0, left, ' ');
            break;
        }
        case 'f':
        case 'F':
        case 'g':
            put_double(&o, va_arg(ap, double), width, prec, left, pad, sign);
            break;
        case '%':
            put(&o, '%');
            break;
        case '\0':
            fmt--;
            break;
        default:
            put(&o, '%');
            put(&o, *fmt);
            break;
        }
    }
    if (cap > 0) {
        buf[o.len < cap ? o.len : cap - 1] = '\0';
    }
    return (int)o.len;
}

int snprintf(char *out, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    return n;
}

int sprintf(char *out, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out, (size_t)0x7fffffff, fmt, ap);
    va_end(ap);
    return n;
}

/* ---------------------------------------------------------------- sscanf (" %d", "%i", "%x", "%s" and "%c") */

int sscanf(const char *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int done = 0;
    while (*fmt != '\0') {
        if (isspace((uint8_t)*fmt)) {
            while (isspace((uint8_t)*s)) {
                s++;
            }
            fmt++;
            continue;
        }
        if (*fmt != '%') {
            if (*s != *fmt) {
                break;
            }
            s++;
            fmt++;
            continue;
        }
        fmt++;
        if (*fmt == 'c') {
            if (*s == '\0') {
                break;
            }
            *va_arg(ap, char *) = *s++;
        } else {
            while (isspace((uint8_t)*s)) {
                s++;
            }
            if (*fmt == 's') {
                char *o = va_arg(ap, char *);
                if (*s == '\0') {
                    break;
                }
                while (*s != '\0' && !isspace((uint8_t)*s)) {
                    *o++ = *s++;
                }
                *o = '\0';
            } else if (*fmt == 'd' || *fmt == 'i' || *fmt == 'x' || *fmt == 'u') {
                char *end;
                long v = strtol(s, &end, *fmt == 'x' ? 16 : *fmt == 'i' ? 0 : 10);
                if (end == s) {
                    break;
                }
                *va_arg(ap, int *) = (int)v;
                s = end;
            } else {
                break;
            }
        }
        done++;
        fmt++;
    }
    va_end(ap);
    return done;
}

/* ---------------------------------------------------------------- FILE */

#define CACHE_BYTES 32768u      /* the card is read in pieces this size: the engine asks for many small ones */

enum { F_CONSOLE, F_ERROR, F_CARD, F_STORE };

struct purr_file {
    uint8_t kind, eof, err;
    int h;                      /* the storage handle */
    uint32_t pos, size;
    uint32_t cache_off, cache_len;
    uint8_t *cache;
    char path[96];
};

static FILE s_in = {.kind = F_CONSOLE}, s_out = {.kind = F_CONSOLE}, s_err = {.kind = F_ERROR};
FILE *stdin = &s_in, *stdout = &s_out, *stderr = &s_err;

static const purr_cc_files_t *s_files;
static const purr_cc_storage_t *s_store;
static const purr_cc_console_t *s_con;
static char s_errtext[320];
static size_t s_errlen;

void purr_libc_init(const purr_cc_files_t *files, const purr_cc_storage_t *store, const purr_cc_console_t *con)
{
    s_files = files;
    s_store = store;
    s_con = con;
    s_errlen = 0;
    s_errtext[0] = '\0';
}

const char *purr_libc_errtext(void) { return s_errtext; }

static void remember_error(const char *p, size_t n)
{
    if (n >= sizeof(s_errtext) - 1) {
        p += n - (sizeof(s_errtext) - 1);
        n = sizeof(s_errtext) - 1;
        s_errlen = 0;
    }
    if (s_errlen + n > sizeof(s_errtext) - 1) {
        size_t drop = s_errlen + n - (sizeof(s_errtext) - 1);
        memmove(s_errtext, s_errtext + drop, s_errlen - drop);
        s_errlen -= drop;
    }
    memcpy(s_errtext + s_errlen, p, n);
    s_errlen += n;
    s_errtext[s_errlen] = '\0';
}

/* "./a//b" is "a/b" (the app's own folder refuses "." and empty parts); "/sd/..." stays a card path; anything else absolute or with ".." is refused. */
static int normalize(const char *in, char *out, size_t cap, int *card)
{
    *card = strncmp(in, "/sd/", 4) == 0;
    if (*card) {
        if (strlen(in) >= cap) {
            return -1;
        }
        strcpy(out, in);
        return 0;
    }
    if (in[0] == '/') {
        return -1;
    }
    size_t n = 0;
    for (const char *p = in; *p != '\0';) {
        const char *e = strchr(p, '/');
        size_t len = e != NULL ? (size_t)(e - p) : strlen(p);
        if (len == 2 && p[0] == '.' && p[1] == '.') {
            return -1;
        }
        if (len > 0 && !(len == 1 && p[0] == '.')) {
            if (n + len + 2 > cap) {
                return -1;
            }
            if (n > 0) {
                out[n++] = '/';
            }
            memcpy(out + n, p, len);
            n += len;
        }
        p += len;
        if (*p == '/') {
            p++;
        }
    }
    out[n] = '\0';
    return n > 0 ? 0 : -1;
}

FILE *fopen(const char *path, const char *mode)
{
    char rel[96];
    int card = 0;
    int writing = strchr(mode, 'w') != NULL || strchr(mode, 'a') != NULL || strchr(mode, '+') != NULL;
    errno = ENOENT;
    if (path == NULL || normalize(path, rel, sizeof(rel), &card) != 0 || (card && writing)) {
        return NULL;
    }
    FILE *f = calloc(1, sizeof(*f));
    if (f == NULL) {
        return NULL;
    }
    strcpy(f->path, rel);
    uint32_t size = 0;
    int is_dir = 0;
    if (card) {
        if (s_files == NULL || s_files->stat(rel, &size, &is_dir) != 0 || is_dir || (f->cache = malloc(CACHE_BYTES)) == NULL) {
            free(f);
            return NULL;
        }
        f->kind = F_CARD;
        f->size = size;
    } else {
        int flags = PURR_CC_O_READ;
        if (strchr(mode, 'w') != NULL) {
            flags = PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_TRUNC | (strchr(mode, '+') ? PURR_CC_O_READ : 0);
        } else if (strchr(mode, 'a') != NULL) {
            flags = PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_APPEND | (strchr(mode, '+') ? PURR_CC_O_READ : 0);
        } else if (strchr(mode, '+') != NULL) {
            flags = PURR_CC_O_READ | PURR_CC_O_WRITE;
        }
        f->h = s_store != NULL ? s_store->open(rel, flags) : -1;
        if (f->h < 0) {
            free(f);
            return NULL;
        }
        f->kind = F_STORE;
        if (!(flags & PURR_CC_O_TRUNC) && s_store->stat(rel, &size, &is_dir) == 0) {
            f->size = size;
        }
        f->pos = (flags & PURR_CC_O_APPEND) ? f->size : 0;
    }
    errno = 0;
    return f;
}

int fclose(FILE *f)
{
    if (f == NULL || f->kind == F_CONSOLE || f->kind == F_ERROR) {
        return 0;
    }
    int rc = 0;
    if (f->kind == F_STORE && s_store != NULL) {
        rc = s_store->close(f->h) == 0 ? 0 : EOF;
    }
    free(f->cache);
    free(f);
    return rc;
}

static size_t read_card(FILE *f, uint8_t *out, size_t total)
{
    size_t got = 0;
    while (got < total && f->pos < f->size) {
        if (f->pos >= f->cache_off && f->pos < f->cache_off + f->cache_len) {
            size_t n = f->cache_off + f->cache_len - f->pos;
            if (n > total - got) {
                n = total - got;
            }
            memcpy(out + got, f->cache + (f->pos - f->cache_off), n);
            got += n;
            f->pos += (uint32_t)n;
        } else if (total - got >= CACHE_BYTES) {
            int r = s_files->read(f->path, f->pos, out + got, total - got);
            if (r <= 0) {
                f->err = r < 0;
                break;
            }
            got += (size_t)r;
            f->pos += (uint32_t)r;
        } else {
            int r = s_files->read(f->path, f->pos, f->cache, CACHE_BYTES);
            if (r <= 0) {
                f->err = r < 0;
                f->cache_len = 0;
                break;
            }
            f->cache_off = f->pos;
            f->cache_len = (uint32_t)r;
        }
    }
    return got;
}

size_t fread(void *p, size_t size, size_t n, FILE *f)
{
    if (f == NULL || size == 0 || n == 0) {
        return 0;
    }
    size_t total = size * n, got = 0;
    if (f->kind == F_CARD) {
        got = read_card(f, p, total);
    } else if (f->kind == F_STORE) {
        while (got < total) {
            int r = s_store->read(f->h, (uint8_t *)p + got, total - got);
            if (r <= 0) {
                f->err = r < 0;
                break;
            }
            got += (size_t)r;
            f->pos += (uint32_t)r;
        }
    }
    if (got < total) {
        f->eof = 1;
    }
    return got / size;
}

size_t fwrite(const void *p, size_t size, size_t n, FILE *f)
{
    if (f == NULL || size == 0 || n == 0) {
        return 0;
    }
    size_t total = size * n;
    if (f->kind == F_CONSOLE || f->kind == F_ERROR) {
        if (f->kind == F_ERROR) {
            remember_error(p, total);
        }
        if (s_con != NULL) {
            s_con->write(p, total);
        }
        return n;
    }
    if (f->kind != F_STORE || s_store->write(f->h, p, total) != (int)total) {
        f->err = 1;
        return 0;
    }
    f->pos += (uint32_t)total;
    if (f->pos > f->size) {
        f->size = f->pos;
    }
    return n;
}

int fseek(FILE *f, long off, int whence)
{
    if (f == NULL || (f->kind != F_CARD && f->kind != F_STORE)) {
        return -1;
    }
    long to = whence == SEEK_SET ? off : whence == SEEK_CUR ? (long)f->pos + off : (long)f->size + off;
    if (to < 0 || (f->kind == F_STORE && s_store->seek(f->h, to, 0) != 0)) {
        return -1;
    }
    f->pos = (uint32_t)to;
    f->eof = 0;
    return 0;
}

long ftell(FILE *f) { return f != NULL && (f->kind == F_CARD || f->kind == F_STORE) ? (long)f->pos : -1; }
int feof(FILE *f) { return f != NULL && f->eof; }
int fflush(FILE *f)
{
    (void)f;
    return 0;
}

int vfprintf(FILE *f, const char *fmt, va_list ap)
{
    char small[256];
    va_list again;
    va_copy(again, ap);
    int n = vsnprintf(small, sizeof(small), fmt, ap);
    if (n < (int)sizeof(small)) {
        fwrite(small, 1, (size_t)n, f);
    } else {
        char *big = malloc((size_t)n + 1);
        if (big != NULL) {
            vsnprintf(big, (size_t)n + 1, fmt, again);
            fwrite(big, 1, (size_t)n, f);
            free(big);
        }
    }
    va_end(again);
    return n;
}

int fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(f, fmt, ap);
    va_end(ap);
    return n;
}

int printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return n;
}

int puts(const char *s)
{
    fwrite(s, 1, strlen(s), stdout);
    fwrite("\n", 1, 1, stdout);
    return 0;
}

int putchar(int c)
{
    char b = (char)c;
    fwrite(&b, 1, 1, stdout);
    return c;
}

int remove(const char *path)
{
    char rel[96];
    int card = 0;
    if (s_store == NULL || normalize(path, rel, sizeof(rel), &card) != 0 || card) {
        return -1;
    }
    return s_store->remove(rel) == 0 ? 0 : -1;
}

/* The app's folder has no rename: the file is copied and the old one removed. */
int rename(const char *from, const char *to)
{
    FILE *in = fopen(from, "rb");
    FILE *out = in != NULL ? fopen(to, "wb") : NULL;
    int rc = out != NULL ? 0 : -1;
    char chunk[512];
    while (rc == 0) {
        size_t n = fread(chunk, 1, sizeof(chunk), in);
        if (n == 0) {
            break;
        }
        rc = fwrite(chunk, 1, n, out) == n ? 0 : -1;
    }
    if (in != NULL) {
        rc |= in->err ? -1 : 0;
        fclose(in);
    }
    if (out != NULL) {
        rc |= fclose(out) != 0 ? -1 : 0;
    }
    if (rc == 0) {
        remove(from);
    }
    return rc == 0 ? 0 : -1;
}

int mkdir(const char *path, mode_t mode)
{
    (void)mode;
    char rel[96];
    int card = 0;
    if (s_store == NULL || normalize(path, rel, sizeof(rel), &card) != 0 || card) {
        return -1;
    }
    return s_store->mkdir(rel) == 0 ? 0 : -1;
}
