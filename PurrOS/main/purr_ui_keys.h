/* The system's key registry (plan1.md D5): the values a form screen binds to (`sys.net.wifi.enabled`, `sys.net.status`), served by native providers. One registry for the device, made on first use. */
#pragma once
#include "purr_keys.h"

#ifdef __cplusplus
extern "C" {
#endif

purr_keys_t *purr_ui_keys(void);                    /* NULL when there is no memory for it */
const purr_key_caller_t *purr_ui_keys_system(void); /* the shell acting for the signed-in user */
void purr_ui_keys_boot(void);                       /* applies what is saved (Wi-Fi off) once the network is up; safe to call more than once */

#ifdef __cplusplus
}
#endif
