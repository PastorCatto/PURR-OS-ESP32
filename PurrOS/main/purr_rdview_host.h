/* purr_rdview_host.h - see purr_rdview_host.c. */
#ifndef PURR_RDVIEW_HOST_H
#define PURR_RDVIEW_HOST_H

#include <stdint.h>

/* Answers one view request frame (purr_rdview.h) of a signed-in client with the apps running here. 0 if it was a request, -1 if not. */
int purr_rdview_host_handle(const uint8_t *frame, int n, int (*send)(void *sctx, const uint8_t *frame, int n), void *sctx);

#endif
