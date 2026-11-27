/* purr_rsetup.c - see purr_rsetup.h. The steps and their order are those of the Mini's wizard (PurrOSMini/main/mini_setup.c). */
#include "purr_rsetup.h"

#include <stdio.h>
#include <string.h>

#include "purr_px_pair.h"
#include "purr_px_setup.h"

#define ACK_WAIT(r)   ((r)->ack_wait_ms != 0 ? (r)->ack_wait_ms : 8000u)
#define NEEDS_WAIT(r) ((r)->needs_wait_ms != 0 ? (r)->needs_wait_ms : 4000u)
#define PAUSE(r)      ((r)->pause_ms != 0 ? (r)->pause_ms : 2000u)
#define TITLE "Remote setup"

/* the device's answer to what was just sent: its status, or -1 if it did not answer in time */
static int wait_ack(const purr_rsetup_t *r, const uint8_t id[8], int type)
{
    uint32_t t0 = r->link->now_ms(r->ctx);
    while (r->link->now_ms(r->ctx) - t0 < ACK_WAIT(r)) {
        uint8_t ch, buf[16];
        int n = r->link->recv(r->ctx, id, &ch, buf, sizeof(buf));
        int at, st;
        if (n > 0 && ch == PURR_PX_CH_SETUP && purr_pxs_parse_ack(buf, (size_t)n, &at, &st) == 0 && at == type) {
            return st;
        }
        r->link->sleep_ms(r->ctx, 50);
    }
    return -1;
}

/* sends one message and says what came of it; true if the device took it */
static bool send_step(const purr_rsetup_t *r, const uint8_t id[8], const uint8_t *m, int len, int type, const char *what)
{
    if (len < 0 || r->link->send(r->ctx, id, PURR_PX_CH_SETUP, m, (size_t)len) != 0) {
        r->ui->status(r->ctx, TITLE, "Could not send", what);
        r->link->sleep_ms(r->ctx, PAUSE(r));
        return false;
    }
    int st = wait_ack(r, id, type);
    if (st == PURR_PXS_OK) {
        return true;
    }
    r->ui->status(r->ctx, TITLE, st < 0 ? "No answer" : (st == PURR_PXS_REFUSED ? "The device refused" : "The device could not do it"), what);
    r->link->sleep_ms(r->ctx, PAUSE(r));
    return false;
}

purr_rsetup_result_t purr_rsetup_run(const purr_rsetup_t *r, const uint8_t id[8], const char *device)
{
    unsigned need = PURR_PXS_NEED_ACCOUNT | PURR_PXS_NEED_WIFI | PURR_PXS_NEED_NAME;      /* assumed until the device says */
    uint32_t t0 = r->link->now_ms(r->ctx);
    while (r->link->now_ms(r->ctx) - t0 < NEEDS_WAIT(r)) {                                /* its own list of what is missing, if it sends one */
        uint8_t ch, buf[40];
        int n = r->link->recv(r->ctx, id, &ch, buf, sizeof(buf));
        char nm[PURR_PXS_MAX_NAME + 1];
        unsigned f;
        if (n > 0 && ch == PURR_PX_CH_SETUP && purr_pxs_parse_needs(buf, (size_t)n, &f, nm) == 0) {
            need = f;
            break;
        }
        r->link->sleep_ms(r->ctx, 100);
    }
    uint8_t m[PURR_PXS_MAX_MSG + 8];
    char a[PURR_PXS_MAX_PASS + 1], b[PURR_PXS_MAX_PASS + 1];

    if (need & PURR_PXS_NEED_NAME) {
        snprintf(a, sizeof(a), "%s", device);
        if (!r->ui->text(r->ctx, TITLE, "A name for this device", a, PURR_PXS_MAX_NAME + 1, false)) {
            return PURR_RSETUP_ENDED;
        }
        if (a[0] != '\0' && !send_step(r, id, m, purr_pxs_make_name(a, m, sizeof(m)), PURR_PXS_SET_NAME, "the name")) {
            return PURR_RSETUP_ENDED;
        }
    }
    if (need & PURR_PXS_NEED_ACCOUNT) {
        for (;;) {
            a[0] = b[0] = '\0';
            if (!r->ui->text(r->ctx, TITLE, "User name for the first account", a, PURR_PXS_MAX_USER + 1, false) || a[0] == '\0') {
                return PURR_RSETUP_ENDED;
            }
            char p1[PURR_PXS_MAX_PASS + 1], p2[PURR_PXS_MAX_PASS + 1];
            p1[0] = p2[0] = '\0';
            if (!r->ui->text(r->ctx, TITLE, "Password", p1, PURR_PXS_MAX_PASS + 1, true) || p1[0] == '\0') {
                return PURR_RSETUP_ENDED;
            }
            if (!r->ui->text(r->ctx, TITLE, "Password again", p2, PURR_PXS_MAX_PASS + 1, true)) {
                memset(p1, 0, sizeof(p1));
                return PURR_RSETUP_ENDED;
            }
            if (strcmp(p1, p2) != 0) {
                r->ui->status(r->ctx, TITLE, "The passwords differ", "try again");
                r->link->sleep_ms(r->ctx, PAUSE(r));
                memset(p1, 0, sizeof(p1));
                memset(p2, 0, sizeof(p2));
                continue;
            }
            snprintf(b, sizeof(b), "%s", p1);
            memset(p1, 0, sizeof(p1));
            memset(p2, 0, sizeof(p2));
            break;
        }
        bool ok = send_step(r, id, m, purr_pxs_make_account(a, b, m, sizeof(m)), PURR_PXS_SET_ACCT, "the account");
        memset(b, 0, sizeof(b));
        memset(m, 0, sizeof(m));
        if (!ok) {
            return PURR_RSETUP_ENDED;
        }
    }
    if (need & PURR_PXS_NEED_WIFI) {
        char ssid[33] = "", pw[65] = "";
        if (r->ui->wifi(r->ctx, ssid, pw)) {
            send_step(r, id, m, purr_pxs_make_wifi(ssid, pw, m, sizeof(m)), PURR_PXS_SET_WIFI, "the Wi-Fi network");
        }
        memset(pw, 0, sizeof(pw));
        memset(m, 0, sizeof(m));
    }
    if (r->ui->choice(r->ctx, TITLE, "Put Meshtastic on it?", "it installs when it has the network", "Yes", "No")) {
        send_step(r, id, m, purr_pxs_make_install("meshtastic", m, sizeof(m)), PURR_PXS_INSTALL, "Meshtastic");
    }
    if (r->ui->choice(r->ctx, TITLE, "Finish and restart the device?", "setup closes afterwards", "Finish", "Not yet")) {
        if (send_step(r, id, m, purr_pxs_make_done(m, sizeof(m)), PURR_PXS_DONE, "finishing")) {
            r->ui->status(r->ctx, TITLE, "Done", "the device is restarting");
            r->link->sleep_ms(r->ctx, 2500);
            return PURR_RSETUP_DONE;
        }
    }
    return PURR_RSETUP_ENDED;
}
