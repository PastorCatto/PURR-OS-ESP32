/*
 * purr_holo_slot.c - the built-in shell's entry points, for the 4.4-style (Holo) shell (plan1.md D20).
 *
 * The shell dispatcher (purr_shell.c) calls the built-in shell by five fixed names and its share of the shared interface by the `<name>_droid` names (purr_shell_names.h; the
 * Holo files define those themselves). An image built with CONFIG_PURR_SHELL_HOLO has the 4.4-style shell in that place: this file is the whole of the glue.
 */
#include "purr_android.h"
#include "purr_holo.h"

esp_err_t purr_android_start(void) { return purr_holo_start(); }
esp_err_t purr_android_set_orientation(int degrees) { return purr_holo_set_orientation(degrees); }
esp_err_t purr_android_lock(void) { return purr_holo_lock(); }
esp_err_t purr_android_notify(const char *title, const char *text) { return purr_holo_notify(title, text); }
esp_err_t purr_android_refresh_apps(void) { return purr_holo_refresh_apps(); }
