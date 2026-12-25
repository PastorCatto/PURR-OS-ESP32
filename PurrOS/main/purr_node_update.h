/* purr_node_update.h - a node (no screen) takes a new system from its administrator over the proximity link (plan9.md "Node updates", purr_nodeupd.h). */
#ifndef PURR_NODE_UPDATE_H
#define PURR_NODE_UPDATE_H

#include <stdint.h>

/* First thing at start: arms the trial's timer when running from the loader slot, before anything that could hang. */
void purr_node_update_early(void);

/* Once, at start, with the file system mounted: what the last update left to do (a trial, a roll-back to note, a finished move). */
void purr_node_update_boot(void);

/* 1 when a new system did not hold and the one from before is running. Asked before the carried drivers are placed: they must be this system's own again, not
 * the newer ones the other system left. */
int purr_node_update_rolled_back(void);

/* From the node's link loop (purr_node_setup.c). admin: the paired device signed in to the node's command line now, or NULL. A trial is kept once an administrator
 * signs in (the system moves to the kernel slot); a rollback is reported at the next sign-in. A transfer that went quiet is given up. */
void purr_node_update_poll(const uint8_t *admin);

/* A message of the share channel from a paired device. signed_in: that device is signed in to the node's command line as an administrator. */
void purr_node_update_message(const uint8_t id[8], const uint8_t *msg, int len, int signed_in);

/* 1 while a package is coming in: the link loop then looks for the next piece sooner. */
int purr_node_update_busy(void);

#endif
