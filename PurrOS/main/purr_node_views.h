/* purr_node_views.h - see purr_node_views.c. */
#ifndef PURR_NODE_VIEWS_H
#define PURR_NODE_VIEWS_H

#include <stdint.h>

#include "purr_rdview.h"

/* Answers one view request frame (purr_rdview.h) of a signed-in client with the device's own pages (app "node"). 0 if it was a request, -1 if not. */
int purr_node_views_serve(const uint8_t *frame, int n, int (*send)(void *sctx, const uint8_t *f, int len), void *sctx);

const purr_rdv_host_t *purr_node_views_host(void);   /* the same pages as a host table, for the VM's pretend node that serves more than one app */

#endif
