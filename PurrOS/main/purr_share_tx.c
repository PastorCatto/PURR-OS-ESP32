/* purr_share_tx.c - handing an installed app to a paired device (plan1.md "Sharing apps over the link"; the frames and the sending state machine in coreos purr_share.h).
 *
 * The signed package is sent as it was installed. The device that gets it checks the signature, the chip and the version itself and asks its person before anything is
 * installed (purr_share_rx.c), so nothing sent here is taken on trust. One transfer at a time. Started on the UI task (Settings, Connectivity, "Send an app"), carried on by
 * the link task (purr_link.c). */
#include "sdkconfig.h"

#if CONFIG_PURR_PROFILE_FULL

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "purr_link.h"
#include "purr_px_pair.h"
#include "purr_share.h"
#include "purr_share_tx.h"
#include "purr_shell.h"

static const char *TAG = "share";

#define CONNECT_MS 20000u              /* no session for this long: it cannot be reached */

/* The UI fills these and then sets s_active; from then on they are the link task's until it clears s_active. */
static purr_share_tx_t s_tx;
static uint8_t *s_pkg;
static char s_to[17];
static uint8_t s_session, s_fresh;              /* s_fresh: a new session was asked for, for this send */
static uint32_t s_since, s_connect_at;
static char s_result[112];
static volatile int s_active, s_cancel;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

int purr_share_send(const uint8_t peer[8], const char *peer_name, uint8_t *pkg, uint32_t len, const char *name, const char *version, char *why, size_t cap)
{
    purr_share_offer_t o = {.kind = PURR_SHARE_KIND_APP, .size = len};
    snprintf(o.name, sizeof(o.name), "%s", name);
    snprintf(o.version, sizeof(o.version), "%s", version);
    if (s_active) {
        snprintf(why, cap, "another app is being sent");
    } else if (!purr_link_present()) {
        snprintf(why, cap, "the link driver is not installed");
    } else if (purr_share_tx_start(&s_tx, peer, &o, pkg, now_ms()) != 0) {
        snprintf(why, cap, "that app cannot be sent");
    } else {
        s_pkg = pkg;
        snprintf(s_to, sizeof(s_to), "%s", peer_name[0] != '\0' ? peer_name : "the other device");
        s_session = 0;
        s_fresh = 0;
        s_since = now_ms();
        s_connect_at = s_since - 10000u;
        s_cancel = 0;
        s_result[0] = '\0';
        __sync_synchronize();
        s_active = 1;
        return 0;
    }
    heap_caps_free(pkg);
    return -1;
}

int purr_share_sending(void)
{
    return s_active;
}

void purr_share_send_cancel(void)
{
    if (s_active) {
        s_cancel = 1;
    }
}

int purr_share_send_state(char *out, size_t cap)
{
    if (!s_active) {
        snprintf(out, cap, "%s", s_result);
        return 0;
    }
    switch (s_tx.state) {
    case PURR_SHARE_TX_OFFER:
        snprintf(out, cap, "Connecting to %s...", s_to);
        break;
    case PURR_SHARE_TX_ASKED:
        snprintf(out, cap, "Asking %s...", s_to);
        break;
    case PURR_SHARE_TX_DATA:
        snprintf(out, cap, "Sending %s to %s: %u%%", s_tx.offer.name, s_to, (unsigned)(s_tx.sent * 100u / s_tx.offer.size));
        break;
    default:
        snprintf(out, cap, "Waiting for %s to install it...", s_to);
        break;
    }
    return 1;
}

static void end(int ok, const char *what)
{
    if (ok) {
        snprintf(s_result, sizeof(s_result), "%s is installed on %s.", s_tx.offer.name, s_to);
    } else {
        snprintf(s_result, sizeof(s_result), "%s was not sent to %s: %s", s_tx.offer.name, s_to, what);
    }
    ESP_LOGI(TAG, "%s", s_result);
    purr_shell_notify(ok ? "App sent" : "App not sent", s_result);
    heap_caps_free(s_pkg);
    s_pkg = NULL;
    s_tx.data = NULL;
    __sync_synchronize();
    s_active = 0;
}

void purr_share_send_step(void)
{
    static purr_link_peer_t pr[8];                             /* only the link task comes here */
    static uint8_t frame[PURR_SHARE_FRAME_MAX];
    if (!s_active) {
        return;
    }
    uint32_t now = now_ms();
    int n = purr_link_paired(pr, 8);
    uint8_t session = 0;
    for (int i = 0; i < n && i < 8; i++) {
        if (memcmp(pr[i].id, s_tx.peer, 8) == 0) {
            session = pr[i].session;
        }
    }
    if (s_cancel) {
        if (session != 0 && s_tx.state > PURR_SHARE_TX_OFFER) {
            uint8_t c = PURR_SHARE_CANCEL;
            purr_link_send(s_tx.peer, PURR_PX_CH_SHARE, &c, 1);
        }
        end(0, "cancelled");
        return;
    }
    if (s_session == 0) {
        /* Always a new session: one left from before looks fine here but cannot be read by a computer or device that restarted
         * since. Screen streams have keys of their own and are not touched. */
        if (s_fresh && session != 0) {
            s_session = session;
            s_tx.last_ms = now;
        } else if ((uint32_t)(now - s_since) >= CONNECT_MS) {
            end(0, "it could not be reached");
            return;
        } else {
            if ((uint32_t)(now - s_connect_at) >= 3000u) {
                s_connect_at = now;
                if (purr_link_connect(s_tx.peer) >= 0) {
                    s_fresh = 1;                                   /* the old one is gone from the driver: the next one seen is new */
                }
            }
            return;
        }
    }
    if (session != s_session) {
        end(0, "the connection dropped");
        return;
    }
    if (purr_share_tx_timed_out(&s_tx, now)) {
        end(0, s_tx.state == PURR_SHARE_TX_ASKED ? "no answer. Open Receive an app on it first." : "it stopped answering");
        return;
    }
    for (int i = 0; i < 4; i++) {                              /* as far as the link's queue takes */
        int m = purr_share_tx_next(&s_tx, frame, sizeof(frame));
        if (m <= 0 || purr_link_send(s_tx.peer, PURR_PX_CH_SHARE, frame, (size_t)m) != 0) {
            break;
        }
        purr_share_tx_sent(&s_tx, now);
    }
}

void purr_share_send_message(const uint8_t id[8], const uint8_t *msg, int len)
{
    if (s_active && purr_share_tx_feed(&s_tx, id, msg, len, now_ms())) {
        end(s_tx.code == PURR_SHARE_OK, s_tx.text[0] != '\0' ? s_tx.text : "refused");
    }
}

#endif
