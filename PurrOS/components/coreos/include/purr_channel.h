/*
 * purr_channel.h - the update channels, the list of legacy releases, and what installing a given version needs (plan1.md D26; the
 * owner's decisions of 2026-12-22: the OTA folder serves the channels, GitHub releases become blank images).
 *
 * stable is for every device. beta and edge need developer mode, so a hardened device never has them. Legacy releases are older ones,
 * named in a short list; installing one is a downgrade, which the version floor and the hardened lock decide.
 */
#ifndef PURR_CHANNEL_H
#define PURR_CHANNEL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_CHANNEL_STABLE 0
#define PURR_CHANNEL_BETA   1
#define PURR_CHANNEL_EDGE   2
#define PURR_CHANNEL_COUNT  3

const char *purr_channel_name(int channel);       /* the folder's name, "stable"; NULL for anything else */
const char *purr_channel_label(int channel);      /* "Stable"; NULL for anything else */
int purr_channel_allowed(int channel, int dev_mode);
/* The channel in force: `saved` when it is one and allowed, else `fallback` when allowed (a beta build starts on beta), else stable. */
int purr_channel_active(int saved, int fallback, int dev_mode);
/* <base>/<channel>/recovery/<file>. 0, or -1 (unknown channel, empty base, or it does not fit). */
int purr_channel_url(const char *base, int channel, const char *file, char *out, size_t cap);

#define PURR_LEGACY_MAX 4
typedef struct {
    char version[12];
    char url[160];                                /* that release's recovery.manifest */
} purr_legacy_t;

/* Lines "version|address"; '#' starts a comment line. A line is taken only when its address starts with one of the prefixes and both
 * parts fit. Returns how many were taken (at most max). */
int purr_legacy_parse(const char *text, size_t len, const char *const *prefixes, int n_prefixes, purr_legacy_t *out, int max);

#define PURR_PICK_OK       0      /* the same version or newer */
#define PURR_PICK_OLDER    1      /* older, but nothing refuses it: ask first */
#define PURR_PICK_WEAKEN   2      /* below the floor on an enforcing device: developer mode first, then it starts with a warning */
#define PURR_PICK_HARDENED (-2)   /* below the floor on a hardened device: refused */

/* What installing `target` over `installed` needs. Versions are packed (purr_version_parse), 0 = unknown; floor = the system's floor. */
int purr_pick_check(uint32_t installed, uint32_t target, uint32_t floor, int enforce, int hardened);

#ifdef __cplusplus
}
#endif

#endif /* PURR_CHANNEL_H */
