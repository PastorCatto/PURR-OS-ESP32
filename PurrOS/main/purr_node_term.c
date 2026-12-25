/* purr_node_term.c - the shell on the secure session of the link (the terminal channel of purr_px_pair.h): a node's, for the Server Tools of a Mini that is paired with it (plan1.md "Server Tools"), and
 * (2026-12-23) that of a device with a screen, under the network shell's rules (purr_rd_host.c): remote.shell on, the screen unlocked, the signed-in account and its password.
 * The frames are the ones of the remote shell on a host (Modules/vdisplay/purr_rdterm.h) carried as messages of the session instead of a TCP connection: a node has no network. On a node
 * only an administrator account may log in (the one made in the setup). A sign-in ends with its session, or after 10 minutes unused. Each wrong password makes the next try wait longer (purr_login_remote_wait), and the commands run one at a
 * time on a task of their own with the stack in internal RAM. Polled by the link task (purr_link.c). */
#include "sdkconfig.h"

#if CONFIG_PURR_PROFILE_FULL

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "commands.h"
#include "login.h"
#include "purr_cli.h"
#include "purr_link.h"
#include "purr_px_pair.h"
#include "purr_node_views.h"
#include "purr_rdterm.h"
#include "purr_rdview.h"
#include "purr_users.h"
#include "purr_node_term.h"
#if CONFIG_PURR_BOARD_COLOR_LCD
#include "purr_rd_host.h"
#include "purr_shell.h"
#include "purr_ui_core.h"
#endif

static const char *TAG = "node-term";

typedef struct {
    uint8_t peer[8];
    char line[PURR_RDT_MAX_TEXT + 1];
    int rc;
    char buf[PURR_RDT_MAX_TEXT];
    int n;
} job_t;

#if CONFIG_PURR_BOARD_COLOR_LCD
#define WORKER_STACK   12288            /* the commands of a full device are heavier */
#define LINE_WAIT_MS   120000
static char s_in_user[PURR_RDT_MAX_NAME];
#else
#define WORKER_STACK   8192
#define LINE_WAIT_MS   30000
#endif
#define IDLE_LIMIT_US  (600 * 1000000LL)  /* a sign-in unused this long ends */

static job_t s_job;
static uint8_t s_in[8];                 /* the peer signed in, if s_in_ok */
static int s_in_ok;
static uint8_t s_in_session;            /* the number of the session it was made in */
static int64_t s_in_used;               /* when it was last used */
static SemaphoreHandle_t s_done;        /* given by the command's task when it has finished */
static volatile int s_running;          /* a command is still on its task (it may outlive the wait for it): s_job is in use */

/* Output comes faster than a radio takes it: a full queue (the other end has not yet said it has the last ones) is waited out, moving the link meanwhile. After one that never got
 * room the rest are not waited for: the other end has gone. */
static void send_frame(const uint8_t id[8], const uint8_t *p, int n)
{
    static int gone;
    if (n <= 0) {
        return;
    }
    int tries = gone ? 1 : 250;                                   /* about five seconds */
    for (int i = 0; i < tries; i++) {
        if (purr_link_send(id, PURR_PX_CH_TERMINAL, p, (size_t)n) == 0) {
            gone = 0;
            return;
        }
        purr_link_pump();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    gone = 1;
}

static void flush_out(job_t *j)
{
    if (j->n > 0) {
        uint8_t b[PURR_RDT_MAX_TEXT + 2];
        j->buf[j->n] = '\0';
        send_frame(j->peer, b, purr_rdt_text_put(PURR_RDT_OUT, j->buf, b, sizeof(b)));
    }
    j->n = 0;
}

static void put_char(void *ctx, char c)
{
    job_t *j = ctx;
    if (c == '\r') {
        return;
    }
    if (j->n >= PURR_RDT_MAX_TEXT - 1) {
        flush_out(j);
    }
    j->buf[j->n++] = c;
    if (c == '\n') {
        flush_out(j);
    }
}

static void worker(void *arg)
{
    job_t *j = arg;
    static purr_cli_t cli;
    int n = 0;
    const purr_cmd_t *cmds = purr_commands(&n);
    purr_cli_init(&cli, cmds, n, put_char, j, "");
    j->rc = purr_cli_run(&cli, j->line);
    flush_out(j);
    s_running = 0;
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);
}

static void on_login(const uint8_t id[8], uint8_t session, const uint8_t *msg, int len)
{
    char user[PURR_RDT_MAX_NAME], pass[72];
    const char *why = NULL;
    uint8_t out[PURR_RDT_MAX_TEXT + 2];
    char wait[48];
    if (memcmp(s_in, id, 8) == 0) {
        s_in_ok = 0;                                        /* a new sign-in from the same device ends the old one; another device's attempt does not */
    }
    if (purr_login_remote_wait() > 0) {
        snprintf(wait, sizeof(wait), "too many tries: wait %u s", (unsigned)purr_login_remote_wait());
        why = wait;
    } else if (purr_rdt_login_get(msg, len, user, sizeof(user), pass, sizeof(pass)) != 0) {
        why = "bad request";
    } else {
#if CONFIG_PURR_BOARD_COLOR_LCD
        if (!purr_rd_shell_enabled()) {                    /* the network shell's rules, in its words */
            why = "the shell is off on this device";
        } else if (w10m_is_locked()) {
            why = "this device is locked";
        } else {
            int ok = purr_login_current() != NULL && strcmp(purr_login_current()->name, user) == 0 && purr_shadow_check(purr_login_shadow(), user, pass);
            purr_login_remote_result(ok);
            if (!ok) {
                why = "wrong account or password";
            } else {
                snprintf(s_in_user, sizeof(s_in_user), "%s", user);
            }
        }
#else
        const purr_user_t *u = purr_user_list_find(purr_login_users(), user);
        int ok = u != NULL && u->role == PURR_ROLE_USER_ADMIN && purr_shadow_check(purr_login_shadow(), user, pass);
        purr_login_remote_result(ok);
        if (!ok) {
            why = "wrong account or password, or not an administrator";
        }
#endif
    }
    memset(pass, 0, sizeof(pass));
    if (why != NULL) {
        vTaskDelay(pdMS_TO_TICKS(800));
    } else {
        s_in_ok = 1;
        s_in_session = session;
        s_in_used = esp_timer_get_time();
        memcpy(s_in, id, 8);
        ESP_LOGW(TAG, "%s signed in from a paired device", user);
#if CONFIG_PURR_BOARD_COLOR_LCD && CONFIG_PURR_PROFILE_FULL
        purr_shell_notify("Command line", "A paired device signed in to this device's command line");     /* never silent */
#endif
    }
    send_frame(id, out, purr_rdt_result_put(why == NULL, why == NULL ? "signed in" : why, out, sizeof(out)));
}

/* 1 while the sign-in still holds for this line */
static int still_allowed(void)
{
    int64_t now = esp_timer_get_time();
    if (now - s_in_used > IDLE_LIMIT_US) {
        return 0;                                       /* left alone too long */
    }
#if CONFIG_PURR_BOARD_COLOR_LCD
    if (!purr_rd_shell_enabled() || w10m_is_locked() || purr_login_current() == NULL || strcmp(purr_login_current()->name, s_in_user) != 0) {
        return 0;                                       /* switched off, locked, signed out or another account: sign in again */
    }
#endif
    s_in_used = now;
    return 1;
}

void purr_node_term_session(const uint8_t id[8], uint8_t session)
{
    if (s_in_ok && memcmp(s_in, id, 8) == 0 && session != s_in_session) {
        s_in_ok = 0;                                    /* that connection is gone, or was made anew */
    }
}

const uint8_t *purr_node_term_admin(void)
{
    return s_in_ok && esp_timer_get_time() - s_in_used <= IDLE_LIMIT_US ? s_in : NULL;
}

void purr_node_term_drop(void)
{
    s_in_ok = 0;
}

static void on_line(const uint8_t id[8], const uint8_t *msg, int len)
{
    uint8_t out[PURR_RDT_MAX_TEXT + 2];
    if (s_in_ok && memcmp(s_in, id, 8) == 0 && !still_allowed()) {
        s_in_ok = 0;
    }
    if (!s_in_ok || memcmp(s_in, id, 8) != 0) {
        send_frame(id, out, purr_rdt_result_put(0, "not signed in", out, sizeof(out)));
        return;
    }
    if (s_running) {                                          /* the last one is past its time and still going */
        send_frame(id, out, purr_rdt_text_put(PURR_RDT_OUT, "a command is still running on the device\n", out, sizeof(out)));
        send_frame(id, out, purr_rdt_done_put(1, out, sizeof(out)));
        return;
    }
    if (purr_rdt_text_get(PURR_RDT_LINE, msg, len, s_job.line, sizeof(s_job.line)) != 0 || (s_done == NULL && (s_done = xSemaphoreCreateBinary()) == NULL)) {
        send_frame(id, out, purr_rdt_done_put(1, out, sizeof(out)));
        return;
    }
    ESP_LOGI(TAG, "line: %.60s", s_job.line);
    memcpy(s_job.peer, id, 8);
    s_job.n = 0;
    s_job.rc = 1;
    (void)xSemaphoreTake(s_done, 0);                          /* left given by one that finished after its wait ended */
    s_running = 1;
    if (xTaskCreate(worker, "node-term", WORKER_STACK, &s_job, 3, NULL) != pdPASS) {
        s_running = 0;
        send_frame(id, out, purr_rdt_text_put(PURR_RDT_OUT, "not enough memory to run that\n", out, sizeof(out)));
    } else {
        int waited = 0;
        while (xSemaphoreTake(s_done, pdMS_TO_TICKS(100)) != pdTRUE) {
            purr_link_pump();                                     /* a quiet command must not leave the link unattended (acks, keep-alive) */
            if ((waited += 100) >= LINE_WAIT_MS) {
                s_in_ok = 0;                                      /* a command that never ends: the sign-in is dropped */
                return;
            }
        }
    }
    send_frame(id, out, purr_rdt_done_put(s_job.rc, out, sizeof(out)));
}

static int node_view_reply(void *sctx, const uint8_t *f, int n)
{
    send_frame((const uint8_t *)sctx, f, n);
    return 0;
}

/* One message of the terminal channel, handed over by the setup poll (purr_node_setup.c), which does the receiving for every channel of the session. */
void purr_node_term_handle(const uint8_t id[8], uint8_t session, const uint8_t *msg, int len)
{
    if (len < 1) {
        return;
    }
    purr_node_term_session(id, session);
    if (msg[0] == PURR_RDV_REQ) {                          /* a page of the node (purr_node_views.c) for a client that paints descriptions: only after a login */
        if (s_in_ok && memcmp(s_in, id, 8) == 0 && still_allowed()) {
            purr_node_views_serve(msg, len, node_view_reply, (void *)id);
        } else {
            uint8_t out[PURR_RDT_MAX_TEXT + 2];
            send_frame(id, out, purr_rdt_result_put(0, "not signed in", out, sizeof(out)));
        }
    } else if (msg[0] == PURR_RDT_LOGIN) {
        on_login(id, session, msg, len);
    } else if (msg[0] == PURR_RDT_LINE) {
        on_line(id, msg, len);
    } else if (msg[0] == PURR_RDT_CLOSE) {
        s_in_ok = 0;
    }
}

#endif
