/* SPDX-License-Identifier: Apache-2.0
 * The 4.4-style (Holo) shell is licensed under the Apache License, Version 2.0, the licence the Android Open Source Project uses, in respect of its pictures (Android 4.4.4).
 * The licence text is in UI/holo-assets/NOTICE; the rest of PURR OS is under the GNU GPL version 3 (LICENSE). See THIRD_PARTY.md. */
/*
 * purr_holo.h - the 4.4-style (Holo) shell for PURR OS (plan1.md D20): the same five entry points as every shell, its own files (purr_holo*.c). Callers outside the shell
 * use purr_shell.h; this file is for purr_holo_slot.c.
 */
#ifndef PURR_HOLO_H
#define PURR_HOLO_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t purr_holo_start(void);
esp_err_t purr_holo_set_orientation(int degrees);
esp_err_t purr_holo_lock(void);
esp_err_t purr_holo_notify(const char *title, const char *text);
esp_err_t purr_holo_refresh_apps(void);

#ifdef __cplusplus
}
#endif

#endif /* PURR_HOLO_H */
