/* mini_ui.h - the few screens PURR OS Mini has of its own: a status screen, the Wi-Fi list and the password keyboard. Drawn with mini_gfx, driven by touch. */
#ifndef MINI_UI_H
#define MINI_UI_H

#include <stdbool.h>

#include "mini_wifi.h"

/* The boot screen: an original paw print in the accent colour, the name, and a progress bar. The first call (or any call with progress 0) draws all of it; later calls only move the
 * bar. hint is a small line at the bottom (NULL for none). progress is 0..100. */
void mini_ui_boot(int progress, const char *hint);

/* A title bar and one or two lines of text; colour is the second line's. */
void mini_ui_status(const char *title, const char *line1, const char *line2);
/* The Wi-Fi list: scans, shows the networks, and returns the chosen one in *out (true), or false if the user asks to keep the current setup (never today). */
bool mini_ui_pick_network(mini_ap_t *out);
/* The keyboard: types a password for ssid into pass (cap bytes). false if the user goes back. */
bool mini_ui_password(const char *ssid, char *pass, int cap);
/* The same keyboard for any text (a name, a user name, a password): title in the bar, a prompt over the box; secret shows stars. false if the person goes back. */
bool mini_ui_text(const char *title, const char *prompt, char *out, int cap, bool secret);
/* The same keyboard with a row of soft keys under it (the Terminal's): Up and Down walk hist[0..nhist-1] (the lines typed before, oldest first), and / - . | ~ > type themselves. */
bool mini_ui_text_soft(const char *title, const char *prompt, char *out, int cap, const char *const *hist, int nhist);
/* Waits for a touch: returns when a finger goes down and comes up, with the last point; or false after timeout_ms (0 waits forever). */
bool mini_ui_tap(int *x, int *y, int timeout_ms);

/* The main menu (plan1.md, "Mini main menu"): a status bar (Wi-Fi bars, the title, the paired host), an optional one-line strip, and the iPod list. Apps is greyed until a host is paired.
 * Returns the row tapped (a greyed row is refused with a short flash and the menu stays). */
#define MINI_HOME_NONE -1               /* something took over the screen: draw the menu again */
#define MINI_HOME_VGPU 0
#define MINI_HOME_PHOTOS 1
#define MINI_HOME_MUSIC 2
#define MINI_HOME_VIDEO 3
#define MINI_HOME_SETTINGS 4
#define MINI_HOME_DESKTOP 5            /* reboots into the desktop (MiniWin) */
#define MINI_HOME_SERVER 6             /* Server Tools: only shown while a host is paired */
typedef struct {
    const char *strip;              /* one line under the bar ("Reconnecting to PURR-3F2A..."), NULL for none */
    const char *host;               /* the paired host's name for the bar and the rows, NULL if none is paired */
    const char *wifi;               /* the network's name, NULL when not connected */
    bool host_online;               /* the paired host is in range now */
} mini_home_t;
int mini_ui_home(const mini_home_t *info);

/* Settings: Forget paired devices, Touch calibration, About. Returns MINI_SET_*, or MINI_SET_BACK. */
#define MINI_SET_WIFI 0
#define MINI_SET_FORGET 1
#define MINI_SET_CAL 2
#define MINI_SET_TOUCHTEST 3
#define MINI_SET_ABOUT 4
#define MINI_SET_ACCENT 5
#define MINI_SET_LOCK 6
#define MINI_SET_BACK -1
/* The VirtualGPU's three modes (an extra screen between the home and the link). */
#define MINI_GPU_MIRROR 0
#define MINI_GPU_EXTEND 1
#define MINI_GPU_GPU 2
#define MINI_GPU_BACK -1
int mini_ui_vgpu(const char *host);
void mini_ui_touch_test(void);
/* A list of up to seven items (a name and a line under it), a Back button: the index tapped, or -1 for Back. */
int mini_ui_menu(const char *title, const char *const *names, const char *const *subs, int n);
/* The same list with a value at the right of each row (a time, a count; "" for none): what an app's list screen is painted with. */
int mini_ui_list(const char *title, const char *const *names, const char *const *values, int n);
/* Text on the screen, wrapped and scrollable (Up, Down, Back): the output of a server command. */
void mini_ui_view(const char *title, const char *text);
int mini_ui_settings(bool have_paired);
/* The accent colour page: 1 and the colour (0xRRGGBB) if one was picked (it is applied at once), 0 on Back. main.c keeps it. */
int mini_ui_accent(uint32_t *rgb);
/* The lock screen: shows it and returns only when check(password) says yes (a wrong one waits longer each time). */
void mini_ui_lock(int (*check)(const char *password));

/* While the main menu, the host list or Settings wait for a tap, this is asked about every 200 ms; if it returns 1 it has taken over the screen (the pairing question), and the menu is drawn again. */
void mini_ui_set_interrupt(int (*fn)(void));

/* The searching screen: a status and a Cancel button. mini_ui_cancel_hit says whether a touch at x, y is on it. */
void mini_ui_search(const char *line1, const char *line2);
bool mini_ui_cancel_hit(int x, int y);

/* Hosts in range: a list of names (a paired one is marked), tap one. Returns its index, -1 for Cancel, -2 if nothing was tapped within wait_ms (the caller redraws with fresh names). */
int mini_ui_hosts(const char *title, const char names[][20], const unsigned char *paired, int n, int wait_ms);
/* The pairing question: the six digits and Pair / Cancel. Returns 1, 0, or -1 if nothing was tapped within wait_ms. */
int mini_ui_code(const char *name, int code, int wait_ms);

/* The Mini PDA desktop: icons for Remote setup (0), Wi-Fi (1), Settings (2) and Terminal (3); the taskbar's Menu button returns 4 and its Windows button 5 (the MiniWin desktop); -1 when something took over the screen (draw again). */
int mini_ui_desktop(void);
/* Devices asking for setup, like the host list. Returns the row tapped, -1 for Cancel, -2 for no tap in wait_ms. */
int mini_ui_setup_nodes(const char names[][20], int n, int wait_ms);
/* Two buttons: returns 1 for yes, 0 for no. */
int mini_ui_choice(const char *title, const char *l1, const char *l2, const char *yes, const char *no);

/* Four crosses at the corners; the taps are turned into the touch calibration and kept. */
void mini_ui_calibrate(void);

#endif
