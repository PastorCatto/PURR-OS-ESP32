/* purr_rsetup.h - the admin side of remote setup as plain C: the steps of the wizard that sets up a node that is paired and connected (plan1.md "Remote setup", plan9.md "node setup").
 * The Mini had these steps inside its own UI code (mini_setup.c); this is the same logic with the screen and the radio behind two small tables, so the T-Deck's iPod Video shell
 * and the Mini use one wizard and a host test can drive it with a pretend node. */
#ifndef PURR_RSETUP_H
#define PURR_RSETUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What the wizard needs from the radio. Every call is the one of the device's own link code; the ids are the 8-byte device ids. */
typedef struct {
    uint32_t (*now_ms)(void *ctx);
    void (*sleep_ms)(void *ctx, uint32_t ms);
    int (*send)(void *ctx, const uint8_t id[8], uint8_t channel, const uint8_t *data, size_t len);    /* 0 on success */
    int (*recv)(void *ctx, const uint8_t id[8], uint8_t *channel, uint8_t *buf, size_t cap);          /* bytes, 0 for none */
} purr_rsetup_link_t;

/* What it needs from the screen. A text or choice that the person backs out of returns false / 0 and ends the wizard. */
typedef struct {
    bool (*text)(void *ctx, const char *title, const char *prompt, char *out, int cap, bool secret);
    int (*choice)(void *ctx, const char *title, const char *prompt, const char *sub, const char *yes, const char *no);   /* 1 yes, 0 no */
    void (*status)(void *ctx, const char *title, const char *line1, const char *line2);                                   /* a message, shown for a moment by the caller's own pause */
    /* A Wi-Fi network for the device: true with ssid/pass filled in; false to skip it. saved is the network this device itself uses (empty if none): offering it first is the UI's choice. */
    bool (*wifi)(void *ctx, char ssid[33], char pass[65]);
} purr_rsetup_ui_t;

typedef struct {
    const purr_rsetup_link_t *link;
    const purr_rsetup_ui_t *ui;
    void *ctx;                       /* handed back to every call above */
    uint32_t ack_wait_ms;            /* how long to wait for a device's answer; 0 means 8000 */
    uint32_t needs_wait_ms;          /* how long to wait for its list of what is missing; 0 means 4000 */
    uint32_t pause_ms;               /* how long a failure message stays up; 0 means 2000 */
} purr_rsetup_t;

typedef enum {
    PURR_RSETUP_DONE = 0,            /* every asked step went through and the device was told to finish */
    PURR_RSETUP_ENDED = 1,           /* the person backed out, or a step failed: the device keeps whatever it already accepted */
} purr_rsetup_result_t;

/* Runs the steps for one paired, connected device: its name, the first account, a Wi-Fi network, whether to put Meshtastic on it, and finish. Only the steps the device says it needs are asked. */
purr_rsetup_result_t purr_rsetup_run(const purr_rsetup_t *r, const uint8_t id[8], const char *device);

#ifdef __cplusplus
}
#endif

#endif
