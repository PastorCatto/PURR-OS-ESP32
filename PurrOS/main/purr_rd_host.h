/*
 * purr_rd_host.h - the remote display host (RemoteDisplay/SPEC.md): serves this device's screen to a PURR OS Mini (or any client that speaks the protocol) and takes its touches.
 *
 * Shell-independent: the LVGL flush callback (purr_lvgl.c) tells this file every rectangle that was redrawn, so whatever shell is running is what the client sees.
 * OFF unless the setting `remote.display` is on. Only paired devices may connect, over an encrypted stream (spec section 4); the plain stream is for the test client in a virtual machine.
 */
#ifndef PURR_RD_HOST_H
#define PURR_RD_HOST_H

#include <stddef.h>
#include <stdint.h>

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/* From the LVGL flush callback (UI task), for every rectangle sent to the panel (panel coordinates, host-endian RGB565, w * h pixels packed): copies it for a connected client; costs
 * one flag test when there is none. */
void purr_rd_host_flush(int x, int y, int w, int h, const uint16_t *px);

/* A key typed on the connected remote screen (the keypad's read callback, UI task, when the keyboard itself has nothing): 1 with either *c (a character, as the keyboard gives it)
 * or *lv_key (a navigation key, LV_KEY_*) filled in; 0 when there is none. */
int purr_rd_host_key(char *c, uint32_t *lv_key);

/* The setting `remote.display`: on a real device off until it is turned on (Settings, System, "Remote display"), on by default inside a VM. */
int purr_rd_host_enabled(void);
int purr_rd_shell_enabled(void);                     /* remote.shell: may a paired device open a shell here (the network's and the link's) */
void purr_rd_host_set_enabled(int on);

/* The second screen connected now (not a remote administrator's): 1, or 2 when it takes descriptions rather than pixels (no game can show
 * there), with its name and size; 0 when there is none. */
int purr_rd_host_screen(char *name, size_t cap, int *w, int *h);
/* "Show on ..." for a game: it draws on the second screen once, though remote.game is off; its buttons stay here. */
void purr_rd_host_show_game(void);

/* Registers the setting and starts the service task (its stack in PSRAM). Safe to call once, after the display is up. */
void purr_rd_host_start(void);

/* For the few things only the person at the device may approve (a new pairing, installing a sent app, weakening security): 1 when the input being handled came from a connected
 * screen, having said so on the device. Call from that LVGL event's callback, with the event. */
struct lv_event_t;
#if CONFIG_PURR_BOARD_COLOR_LCD && !CONFIG_PURR_PROFILE_RECOVERY
int purr_rd_refused_remote(struct lv_event_t *e);
/* For what reaches the system later than the tap (an app asking it to trust something): the screen's input readers note every press, this says whether the latest one came from
 * a connected screen. A viewer cannot make it look local. */
void purr_rd_note_press(int remote);
int purr_rd_latest_press_was_remote(void);
#else
static inline int purr_rd_refused_remote(struct lv_event_t *e) { (void)e; return 0; }
static inline void purr_rd_note_press(int remote) { (void)remote; }
static inline int purr_rd_latest_press_was_remote(void) { return 0; }
#endif

#ifdef __cplusplus
}
#endif

#endif
