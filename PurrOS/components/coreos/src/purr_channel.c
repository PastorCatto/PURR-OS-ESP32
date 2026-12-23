/* See purr_channel.h. */
#include "purr_channel.h"

#include <stdio.h>
#include <string.h>

static const char *const k_names[PURR_CHANNEL_COUNT] = {"stable", "beta", "edge"};
static const char *const k_labels[PURR_CHANNEL_COUNT] = {"Stable", "Beta", "Edge"};

const char *purr_channel_name(int channel)
{
    return channel >= 0 && channel < PURR_CHANNEL_COUNT ? k_names[channel] : NULL;
}

const char *purr_channel_label(int channel)
{
    return channel >= 0 && channel < PURR_CHANNEL_COUNT ? k_labels[channel] : NULL;
}

int purr_channel_allowed(int channel, int dev_mode)
{
    if (channel == PURR_CHANNEL_STABLE) {
        return 1;
    }
    return (channel == PURR_CHANNEL_BETA || channel == PURR_CHANNEL_EDGE) && dev_mode;
}

int purr_channel_active(int saved, int fallback, int dev_mode)
{
    if (purr_channel_name(saved) != NULL) {
        return purr_channel_allowed(saved, dev_mode) ? saved : PURR_CHANNEL_STABLE;
    }
    return purr_channel_allowed(fallback, dev_mode) ? fallback : PURR_CHANNEL_STABLE;
}

int purr_channel_url(const char *base, int channel, const char *file, char *out, size_t cap)
{
    const char *name = purr_channel_name(channel);
    if (name == NULL || base == NULL || base[0] == '\0' || out == NULL || cap == 0) {
        return -1;
    }
    int n = snprintf(out, cap, "%s/%s/recovery/%s", base, name, file);
    if (n < 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return -1;
    }
    return 0;
}

/* One line, without its newline: taken when it is "version|allowed address". */
static int take_line(const char *s, size_t n, const char *const *prefixes, int n_prefixes, purr_legacy_t *out)
{
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        n--;
    }
    if (n == 0 || s[0] == '#') {
        return 0;
    }
    const char *bar = memchr(s, '|', n);
    if (bar == NULL) {
        return 0;
    }
    size_t vl = (size_t)(bar - s), ul = n - vl - 1;
    const char *url = bar + 1;
    if (vl == 0 || vl >= sizeof(out->version) || ul == 0 || ul >= sizeof(out->url)) {
        return 0;
    }
    for (size_t i = 0; i < vl; i++) {
        if (!((s[i] >= '0' && s[i] <= '9') || s[i] == '.' || s[i] == '-' || (s[i] >= 'a' && s[i] <= 'z'))) {
            return 0;
        }
    }
    for (size_t i = 0; i < ul; i++) {
        if (url[i] <= ' ' || url[i] > '~') {
            return 0;
        }
    }
    int allowed = 0;
    for (int p = 0; p < n_prefixes && !allowed; p++) {
        size_t pl = strlen(prefixes[p]);
        allowed = pl > 0 && ul > pl && memcmp(url, prefixes[p], pl) == 0;
    }
    if (!allowed) {
        return 0;
    }
    memcpy(out->version, s, vl);
    out->version[vl] = '\0';
    memcpy(out->url, url, ul);
    out->url[ul] = '\0';
    return 1;
}

int purr_legacy_parse(const char *text, size_t len, const char *const *prefixes, int n_prefixes, purr_legacy_t *out, int max)
{
    if (text == NULL || out == NULL) {
        return 0;
    }
    int n = 0;
    size_t start = 0;
    for (size_t i = 0; i <= len && n < max; i++) {
        if (i == len || text[i] == '\n') {
            if (take_line(text + start, i - start, prefixes, n_prefixes, &out[n])) {
                n++;
            }
            start = i + 1;
        }
    }
    return n;
}

int purr_pick_check(uint32_t installed, uint32_t target, uint32_t floor, int enforce, int hardened)
{
    if (floor != 0 && target < floor) {
        if (hardened) {
            return PURR_PICK_HARDENED;
        }
        return enforce ? PURR_PICK_WEAKEN : PURR_PICK_OLDER;
    }
    if (target == 0 || (installed != 0 && target < installed)) {
        return PURR_PICK_OLDER;
    }
    return PURR_PICK_OK;
}
