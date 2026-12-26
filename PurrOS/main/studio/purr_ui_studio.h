/*
 * purr_ui_studio.h - PURR Studio's screens (the approved mock-up, 2026-12-25), a built-in app of the Studio board. Everything runs on the UI service task.
 * It opens by itself at the first unlock after sign-in; only an administrator gets it.
 */
#ifndef PURR_UI_STUDIO_H
#define PURR_UI_STUDIO_H

#include "lvgl.h"

void w10m_studio_build(void);
void w10m_studio_layout(void);
void w10m_studio_open(void);
void w10m_studio_close(void);
int w10m_studio_is_open(void);
void w10m_studio_back(void);                /* a dialog closes, then up a page, then the app */
int w10m_studio_allowed(void);              /* the signed-in user may use it (an administrator) */

#endif
