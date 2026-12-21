/*
 * purr_menu.h - the boot menu's logic (bootloader/SPEC.md section 9).
 *
 * Pure state, no drawing and no input hardware: the boot package feeds it the
 * bootable partitions, the time and the keys, and draws what it says. That keeps
 * it testable on a PC.
 *
 * Rules:
 *  - One entry per bootable partition, in table order. The preferred one (the one
 *    otadata points at) is selected first.
 *  - With something to boot, an idle timer runs. If it reaches zero with nobody pressing a key, the DEFAULT entry (the one selected first) is booted,
 *    whatever has been highlighted since. Any key restarts the timer.
 *  - With nothing to boot, the menu waits PURR_MENU_EMPTY_DELAY_MS, then offers
 *    "Broken Kitty" (the recovery loader) as its only entry and starts it by itself after PURR_MENU_EMPTY_AUTO_MS: when everything else is broken it is
 *    the only thing left to start, and it asks before it changes anything.
 */
#ifndef PURR_MENU_H
#define PURR_MENU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_MENU_MAX_ENTRIES      8
#define PURR_MENU_LABEL_LEN        20
#define PURR_MENU_TIMEOUT_MS       20000u
#define PURR_MENU_EMPTY_DELAY_MS   2000u
#define PURR_MENU_EMPTY_AUTO_MS    5000u   /* with nothing to boot, Broken Kitty starts itself this long after it appears */

typedef enum {
    PURR_MENU_ACT_NONE = 0,       /* nothing chosen yet */
    PURR_MENU_ACT_BOOT,           /* boot entry `index`, a partition from the input list */
    PURR_MENU_ACT_INTERNET_RECOVERY,
    PURR_MENU_ACT_RESTART         /* the problem screen's "Restart" */
} purr_menu_action_t;

/* Named purr_menu_key_t, not purr_key_t: purr_keybag.h already uses purr_key_t for a signing
 * key record, an unrelated type. The two never collided before because nothing had ever
 * included both headers in the same translation unit -- found for real, 2026-09-30, the first
 * time an attempt was made to build CoreOS's real source (verification and the boot menu both)
 * as one relocatable file (PurrOS/SPEC.md section 6). */
typedef enum {
    PURR_KEY_NONE = 0,
    PURR_KEY_UP,
    PURR_KEY_DOWN,
    PURR_KEY_ENTER
} purr_menu_key_t;

/*
 * The T-Deck keyboard has no arrow keys, so menus use WASD: w up, s down, enter or d
 * to choose. Only for navigation. A text field (the Wi-Fi password, say) takes the
 * raw character and must not go through this.
 */
purr_menu_key_t purr_key_from_char(char c);

typedef struct {
    char label[PURR_MENU_LABEL_LEN];   /* the partition's name */
    uint8_t bootable;                  /* nonzero if it holds something that can start */
} purr_menu_part_t;

typedef struct {
    purr_menu_action_t action;
    int index;                         /* for ACT_BOOT: index into the input list */
} purr_menu_result_t;

typedef struct {
    struct {
        char label[PURR_MENU_LABEL_LEN];
        int part;                      /* index in the input list, or -1 for recovery */
    } entries[PURR_MENU_MAX_ENTRIES];
    int count;
    int selected;
    int default_sel;                   /* the entry selected first: what an idle menu starts */
    uint32_t elapsed_ms;               /* idle time: a key sets it back to 0 */
    uint32_t timeout_ms;               /* how long idle before the default starts (PURR_MENU_TIMEOUT_MS unless the caller sets another) */
    uint8_t counting;                  /* a countdown to auto-boot is running */
    uint8_t no_boot_options;           /* the input had nothing bootable */
} purr_menu_t;

/* preferred: index in `parts` to select first, or -1 for the first bootable. */
void purr_menu_init(purr_menu_t *m, const purr_menu_part_t *parts, int nparts, int preferred);

/* Advance by dt_ms and apply one key. Returns the choice once there is one. */
purr_menu_result_t purr_menu_step(purr_menu_t *m, uint32_t dt_ms, purr_menu_key_t key);

/* Adds a "Restart" entry at the end (only if there is room). Its choice is PURR_MENU_ACT_RESTART. */
void purr_menu_add_restart(purr_menu_t *m);

/* Adds a "Broken Kitty" (the recovery loader) entry at the end, after Restart if there is one (only if there is room, and not twice, and not when the one entry is already the loader).
 * Its choice is PURR_MENU_ACT_INTERNET_RECOVERY, which the bootloader answers by starting the loader slot. It is never the default, so the idle timer never starts it. */
void purr_menu_add_loader(purr_menu_t *m);

/* What to draw: false until the recovery entry has appeared. */
int purr_menu_visible(const purr_menu_t *m);

/* Seconds left on the countdown (rounded up), or -1 if none is running. */
int purr_menu_seconds_left(const purr_menu_t *m);

#ifdef __cplusplus
}
#endif

#endif /* PURR_MENU_H */
