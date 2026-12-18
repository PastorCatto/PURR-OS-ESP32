/* SPDX-License-Identifier: Apache-2.0
 * The 4.4-style (Holo) shell is licensed under the Apache License, Version 2.0, the licence the Android Open Source Project uses, in respect of its pictures (Android 4.4.4).
 * The licence text is in UI/holo-assets/NOTICE; the rest of PURR OS is under the GNU GPL version 3 (LICENSE). See THIRD_PARTY.md. */
/*
 * purr_holo_priv.h - what the pieces of the 4.4-style (Holo) shell share (plan1.md D20).
 *
 *   purr_holo.c        build, status bar, navigation bar, banner and busy, orientation, brightness, the settings keys, the shell contract
 *   purr_holo_home.c   the app list, the home screen (search bar, five icons across, hotseat), the app drawer, the options menu
 *   purr_holo_shade.c  the notification shade with quick settings
 *   purr_holo_lock.c   the lock screen and the sign-in screen
 *
 * UI service task only, unless a function says otherwise.
 */
#ifndef PURR_HOLO_PRIV_H
#define PURR_HOLO_PRIV_H

#include "lvgl.h"

#include "purr_ui_core.h"

#define HL_STATUS_H W10M_STATUS_H           /* 25 dp, set by the shell (purr_theme_set_status_h) */
#define HL_KEYS_H   W10M_NAV_H              /* 48 dp at the bottom, 0 when the bar is at the side */
#define HL_KEYS_W   W10M_NAV_W              /* 42 dp at the side */

/* ---- purr_holo.c */
lv_obj_t *hl_strip(void);                          /* the status strip, for the shade's pull-down */
void hl_status_notes(int count);                   /* how many notifications the strip shows an icon for */
void hl_go_home(void);
void hl_recents(void);                              /* the Recents key: the running apps as cards */
void hl_chrome_update(void);
int hl_transparent(void);                               /* the PURR tweaks switch: see-through bars, shade and drawer (off by default) */
lv_obj_t *hl_battery_tile_meter(lv_obj_t *parent);  /* a battery meter for the shade's Battery tile (22 x 32 dp); the shell keeps it drawn */
int hl_battery_level(int *plugged);                 /* percent, or -1 when unknown; plugged = charging */                        /* the bars' translucency follows what is on screen */                             /* the Home key: everything open steps back to the home screen */
void hl_back(void);                                /* the Back key */
void hl_keys_visible(int on);                      /* the key strip (Menu, Home, Back) on or off: the lock screen takes the whole screen */
void hl_menu_key(void);                            /* the Menu key */
int hl_signed_in(void);
void hl_signed_in_set(void);

/* ---- purr_holo_home.c */
void hl_home_build(lv_obj_t *screen);
void hl_home_layout(void);
void hl_home_reload(void);                         /* the installed apps or the pins changed: rebuild what shows them */
void hl_home_reset(void);                          /* close the menu and the drawer, show page 0 */
int hl_home_back(void);                            /* the Back key's share: closes the menu or the drawer; 1 if one was open */
void hl_menu_toggle(void);
int hl_menu_is_open(void);
void hl_menu_close(void);
int hl_drawer_is_open(void);
void hl_drawer_toggle(void);
void hl_open_app(const char *name, int system);    /* system: 0 an installed app, 1 Settings, 2 the Developer Portal */
void hl_wallpaper_apply(void);                     /* the gradient, or the chosen picture when it is in the asset pack */
void hl_rotate_next(void);

/* ---- purr_holo_shade.c */
void hl_shade_build(void);
void hl_shade_layout(void);
void hl_shade_toggle(void);
void hl_shade_close(void);
int hl_shade_is_open(void);
void hl_shade_add(const char *title, const char *text);
int hl_shade_count(void);
/* One notification row in the shade's look, made inside `parent` (the lock screen uses it). */
lv_obj_t *hl_note_row(lv_obj_t *parent, const char *title, const char *text);
/* The picture for an app by name ("fr_<name>", an alias, or the generic one): the small icon an app window shows in its header. */
/* The i-th notification, newest first: its title and text. 0, or -1 if there is none. */
int hl_shade_peek(int i, char *title, size_t tcap, char *text, size_t xcap);
/* Redraws the notification list on the lock screen (called when the notifications change, and when the lock screen shows). */
void hl_lock_notes_refresh(void);

/* ---- purr_holo_lock.c */
void hl_lock_build(void);
void hl_lock_layout(void);
void hl_lock_show(void);
void hl_lock_unlock(void);
int hl_lock_is_on(void);
void hl_signin_build(void);
void hl_signin_layout(void);
void hl_signin_back(void);                         /* Back at the sign-in: from the password to the account list */
void hl_signin_hidden_check(void);                 /* a session already exists: hide the sign-in screen */

#endif /* PURR_HOLO_PRIV_H */
