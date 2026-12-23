/*
 * purr_netguard.h - the network only for who may use it (plan1.md D18, GrapheneOS's Network permission), checked in the kernel.
 *
 * The system's own tasks always may. An app may only with the "network" permission (purr_perm.h): on the app's own task, and on a job task that works for it (the
 * Store and the Device Manager run their downloads on tasks of their own), which carries the app's answer with it. purr_fetch refuses a download that may not be
 * made, whatever the caller forgot to ask; the catcalls that open other connections ask here too.
 */
#ifndef PURR_NETGUARD_H
#define PURR_NETGUARD_H

#include <stdint.h>

/* The app a job works for, taken on the app's own task when it asks for the job. app "" = the system. */
typedef struct {
    char app[32];
    uint8_t privileged, declares;
    uint32_t declared;
} purr_netguard_who_t;

/* Installs the check in purr_fetch. Once, before apps run. */
void purr_netguard_init(void);

/* The calling app, for a job: 0, or -1 (and the system) when the caller is not an app. */
int purr_netguard_caller(purr_netguard_who_t *who);

/* The calling task works for that app until purr_netguard_end(). A who with no app (the system's own job) changes nothing. */
void purr_netguard_begin(const purr_netguard_who_t *who);
void purr_netguard_end(void);

/* 1 when the calling task may use the network now. */
int purr_netguard_ok(void);

#endif /* PURR_NETGUARD_H */
