/* purr_node_setup.c - the node side of remote setup (plan1.md "Remote setup", plan9.md "Node sessions"): the Mini or a T-Deck pairs with this device while it waits in setup mode, and sends it a
 * name, the first account, a Wi-Fi network and "done" on the setup channel of the secure session (Modules/proximity/purr_px_setup.h). The state machine is the plain C one of
 * purr_px_setup.c (host tested); this file gives it the device's own hands: the settings, the accounts, the network list and the restart. Polled by the link pump (purr_link.c). */
#include "sdkconfig.h"

#if CONFIG_PURR_PROFILE_FULL && !CONFIG_PURR_BOARD_COLOR_LCD

#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include "login.h"
#include "purr_link.h"
#include "purr_net.h"
#include "purr_px_pair.h"
#include "purr_px_setup.h"
#include "purr_settings.h"

static const char *TAG = "node-setup";

#include "purr_node_term.h"
#include "purr_node_update.h"
#include "purr_nodeupd.h"

static purr_pxs_node_t s_node;
static int s_inited;
static uint8_t s_peer[8];
static int s_peer_up;
static int64_t s_restart_at;

static int op_has_account(void *ctx) { (void)ctx; return purr_login_node_is_set_up(); }

static int op_set_name(void *ctx, const char *name)
{
    (void)ctx;
    ESP_LOGI(TAG, "name: %s", name);
    if (purr_settings_kv_set("device.name", name) != 0) {
        return -1;
    }
    purr_link_rename();                                 /* and the others are shown it */
    return 0;
}

static int op_set_account(void *ctx, const char *user, const char *pass)
{
    (void)ctx;
    int r = purr_login_node_provision(user, pass);
    ESP_LOGI(TAG, "account %s: %s", user, r == 0 ? "made" : "refused");
    return r == 0 ? 0 : -1;
}

static int op_set_wifi(void *ctx, const char *ssid, const char *pass)
{
    (void)ctx;
    ESP_LOGI(TAG, "network %s", ssid);
    return purr_net_save(ssid, pass != NULL ? pass : "") == ESP_OK ? 0 : -1;
}

/* "Install" on a node is "enable": Meshtastic is built into the node's firmware (it is too big to load as an app into this memory), and the step sets the setting that turns it on. */
static int op_install(void *ctx, const char *app)
{
    (void)ctx;
    if (strcmp(app, "meshtastic") == 0) {
        ESP_LOGI(TAG, "meshtastic enabled");
        return purr_settings_kv_set("node.meshtastic", "1") == 0 ? 0 : -1;
    }
    ESP_LOGI(TAG, "%s: not a service this node has", app);
    return -1;
}

static void op_done(void *ctx)
{
    (void)ctx;
    ESP_LOGI(TAG, "setup finished: restarting");
    s_restart_at = esp_timer_get_time() + 2000000;   /* after the answer has gone out */
}

static const purr_pxs_ops_t k_ops = {op_has_account, op_set_name, op_set_account, op_set_wifi, op_install, op_done};

void purr_node_status_tick(void);                                  /* purr_node_logo.c */

void purr_node_setup_poll(void)
{
    purr_node_status_tick();
    if (!s_inited) {
        purr_pxs_node_init(&s_node, &k_ops, NULL);
        s_inited = 1;
    }
    if (s_restart_at != 0 && esp_timer_get_time() > s_restart_at) {
        esp_restart();
    }
    /* Open while the node is not set up, and for the rest of this setup once it has started: the account step makes the node "set up", and the steps after it (the Wi-Fi network, the
     * install, done) must still be taken (found on the bench: the node refused every command after the account). It closes for good at the restart. */
    static int latched;
    if (purr_link_setup_active() && !purr_login_node_is_set_up()) {
        latched = 1;
    }
    s_node.open = purr_link_setup_active() && latched;
    static int64_t last_diag;
    if (esp_timer_get_time() - last_diag > 10000000) {                  /* every ten seconds: the radio channel and who is heard (found on the bench: a setup beacon nobody sees) */
        last_diag = esp_timer_get_time();
        uint8_t pc = 0;
        wifi_second_chan_t sc;
        esp_wifi_get_channel(&pc, &sc);
        purr_link_peer_t all[8];
        int heard = purr_link_nearby(all, 8);
        ESP_LOGI(TAG, "channel %u, %d device(s) heard, setup mode %d", (unsigned)pc, heard, purr_link_setup_active());
    }
    purr_link_peer_t pr[4];
    int n = purr_link_paired(pr, 4);
    int up = 0;
    for (int i = 0; i < n && i < 4; i++) {
        purr_node_term_session(pr[i].id, pr[i].session);                               /* a shell sign-in ends with its session */
        if (!pr[i].session) {
            continue;
        }
        up = 1;
        if (!s_peer_up || memcmp(s_peer, pr[i].id, 8) != 0) {                      /* a session just came up: say what is missing */
            memcpy(s_peer, pr[i].id, 8);
            s_peer_up = 1;
            uint8_t id[8];
            char name[17] = "";
            purr_link_self(id, name);
            uint8_t out[PURR_PXS_MAX_MSG + 8];
            int len = purr_pxs_node_needs(&s_node, name, out, sizeof(out));
            if (len > 0) {
                purr_link_send(pr[i].id, PURR_PX_CH_SETUP, out, (size_t)len);
            }
        }
        for (int k = 0; k < (purr_node_update_busy() ? 16 : 4); k++) {
            /* Large enough for a command line and for a piece of an update; a longer message is dropped by the link */
            static uint8_t buf[512];
            _Static_assert(sizeof(buf) >= PURR_NODEUPD_CHUNK + 5 && sizeof(buf) >= PURR_PXS_MAX_MSG + 8, "node receive buffer");
            uint8_t ch, out[PURR_PXS_MAX_MSG + 8];
            int m = purr_link_recv(pr[i].id, &ch, buf, sizeof(buf));
            if (m <= 0) {
                break;
            }
            if (ch == PURR_PX_CH_TERMINAL) {
                purr_node_term_handle(pr[i].id, pr[i].session, buf, m);                              /* the shell of the node (purr_node_term.c) */
                memset(buf, 0, sizeof(buf));
                continue;
            }
            if (ch == PURR_PX_CH_SHARE) {                                                            /* a new system for this node (purr_node_update.c) */
                const uint8_t *admin = purr_node_term_admin();
                purr_node_update_message(pr[i].id, buf, m, admin != NULL && memcmp(admin, pr[i].id, 8) == 0);
                continue;
            }
            if (ch == PURR_PX_CH_SETUP) {
                int len = purr_pxs_node_rx(&s_node, buf, (size_t)m, out, sizeof(out));
                if (len > 0) {
                    purr_link_send(pr[i].id, PURR_PX_CH_SETUP, out, (size_t)len);
                }
                memset(buf, 0, sizeof(buf));                                          /* it held a password */
            }
        }
    }
    if (!up) {
        s_peer_up = 0;
    }
    purr_node_update_poll(purr_node_term_admin());
}

#endif
