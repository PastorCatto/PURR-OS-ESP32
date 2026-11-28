/* purr_node_term.c - the shell of a node, on the secure session of the link (the terminal channel of purr_px_pair.h), for the Server Tools of a Mini that is paired with it (plan1.md "Server Tools").
 * The frames are the ones of the remote shell on a host (Modules/vdisplay/purr_rdterm.h) carried as messages of the session instead of a TCP connection: a node has no network. Only an
 * administrator account of the node may log in (the one made in the setup), three wrong passwords stop it for a minute, and the commands run on a task of their own with the stack in
 * internal RAM. Polled by the link pump (purr_link.c) after the setup channel. */
#include "sdkconfig.h"

#if CONFIG_PURR_PROFILE_FULL && !CONFIG_PURR_BOARD_COLOR_LCD

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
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

static const char *TAG = "node-term";

typedef struct {
    uint8_t peer[8];
    char line[PURR_RDT_MAX_TEXT + 1];
    TaskHandle_t waiter;
    int rc;
    char buf[PURR_RDT_MAX_TEXT];
    int n;
} job_t;

static job_t s_job;
static uint8_t s_in[8];                 /* the peer signed in, if s_in_ok */
static int s_in_ok;
static int s_fails;
static int64_t s_locked_until;

static void send_frame(const uint8_t id[8], const uint8_t *p, int n)
{
    if (n > 0) {
        purr_link_send(id, PURR_PX_CH_TERMINAL, p, (size_t)n);
    }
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
    xTaskNotifyGive(j->waiter);
    vTaskDelete(NULL);
}

static void on_login(const uint8_t id[8], const uint8_t *msg, int len)
{
    char user[PURR_RDT_MAX_NAME], pass[72];
    const char *why = NULL;
    uint8_t out[PURR_RDT_MAX_TEXT + 2];
    s_in_ok = 0;
    if (esp_timer_get_time() < s_locked_until) {
        why = "too many tries: wait a minute";
    } else if (purr_rdt_login_get(msg, len, user, sizeof(user), pass, sizeof(pass)) != 0) {
        why = "bad request";
    } else {
        const purr_user_t *u = purr_user_list_find(purr_login_users(), user);
        if (u == NULL || u->role != PURR_ROLE_USER_ADMIN || !purr_shadow_check(purr_login_shadow(), user, pass)) {
            why = "wrong account or password, or not an administrator";
        }
    }
    memset(pass, 0, sizeof(pass));
    if (why != NULL) {
        if (++s_fails >= 3) {
            s_fails = 0;
            s_locked_until = esp_timer_get_time() + 60000000;
        }
        vTaskDelay(pdMS_TO_TICKS(800));
    } else {
        s_fails = 0;
        s_in_ok = 1;
        memcpy(s_in, id, 8);
        ESP_LOGW(TAG, "%s signed in from a paired device", user);
    }
    send_frame(id, out, purr_rdt_result_put(why == NULL, why == NULL ? "signed in" : why, out, sizeof(out)));
}

static void on_line(const uint8_t id[8], const uint8_t *msg, int len)
{
    uint8_t out[PURR_RDT_MAX_TEXT + 2];
    if (!s_in_ok || memcmp(s_in, id, 8) != 0 || purr_rdt_text_get(PURR_RDT_LINE, msg, len, s_job.line, sizeof(s_job.line)) != 0) {
        send_frame(id, out, purr_rdt_result_put(0, "not signed in", out, sizeof(out)));
        return;
    }
    ESP_LOGI(TAG, "line: %.60s", s_job.line);
    memcpy(s_job.peer, id, 8);
    s_job.n = 0;
    s_job.rc = 1;
    s_job.waiter = xTaskGetCurrentTaskHandle();
    if (xTaskCreate(worker, "node-term", 8192, &s_job, 3, NULL) != pdPASS) {
        send_frame(id, out, purr_rdt_text_put(PURR_RDT_OUT, "not enough memory to run that\n", out, sizeof(out)));
    } else if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(30000)) == 0) {
        s_in_ok = 0;                                              /* a command that never ends: the sign-in is dropped */
        return;
    }
    send_frame(id, out, purr_rdt_done_put(s_job.rc, out, sizeof(out)));
}

static int node_view_reply(void *sctx, const uint8_t *f, int n)
{
    send_frame((const uint8_t *)sctx, f, n);
    return 0;
}

/* One message of the terminal channel, handed over by the setup poll (purr_node_setup.c), which does the receiving for every channel of the session. */
void purr_node_term_handle(const uint8_t id[8], const uint8_t *msg, int len)
{
    if (len < 1) {
        return;
    }
    if (msg[0] == PURR_RDV_REQ) {                          /* a page of the node (purr_node_views.c) for a client that paints descriptions: only after a login */
        if (s_in_ok && memcmp(s_in, id, 8) == 0) {
            purr_node_views_serve(msg, len, node_view_reply, (void *)id);
        } else {
            uint8_t out[PURR_RDT_MAX_TEXT + 2];
            send_frame(id, out, purr_rdt_result_put(0, "not signed in", out, sizeof(out)));
        }
    } else if (msg[0] == PURR_RDT_LOGIN) {
        on_login(id, msg, len);
    } else if (msg[0] == PURR_RDT_LINE) {
        on_line(id, msg, len);
    } else if (msg[0] == PURR_RDT_CLOSE) {
        s_in_ok = 0;
    }
}

#endif
