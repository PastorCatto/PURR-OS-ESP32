/*
 * purr_studio.h - PURR Studio on the device: a task that keeps a sealed connection to the helper on the computer (Studio/SPEC.md) and the app logic behind the
 * screens (purr_studio_app.h). The computer is paired once, by the six digits every PURR pairing shows.
 */
#ifndef PURR_STUDIO_H
#define PURR_STUDIO_H

#include "purr_link.h"
#include "purr_studio_app.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PURR_STUDIO_STARTING,
    PURR_STUDIO_NO_LINK,        /* the pairing driver is not loaded */
    PURR_STUDIO_UNPAIRED,       /* no computer paired yet */
    PURR_STUDIO_CONNECTING,
    PURR_STUDIO_CONNECTED,
    PURR_STUDIO_NO_ANSWER,      /* paired, but the helper is not there (studio serve is not running) */
};

void purr_studio_start(void);                   /* the first call starts the task; later calls do nothing */
void purr_studio_lock(void);
void purr_studio_unlock(void);
purr_st_app_t *purr_studio_app(void);           /* only while locked; NULL before purr_studio_start() */
int purr_studio_conn(void);
void purr_studio_computer(char name[17]);        /* the paired computer's name, or "" */
int purr_studio_pair(const uint8_t id[8]);      /* asks a nearby computer to pair: the OS shows the digits */

#ifdef __cplusplus
}
#endif

#endif
