/* purr_rd_host.c - see purr_rd_host.h. */
#include "purr_rd_host.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#include "purr_display.h"
#include "purr_kernel.h"
#include "purr_link.h"
#include "purr_lvgl.h"
#include "purr_shell.h"
#include "purr_net.h"
#include "purr_power_plat.h"
#include "purr_rd_extend.h"
#include "purr_catrt_game.h"
#include "purr_rdisp.h"
#include "purr_rdterm.h"
#include "purr_rdview.h"
#include "purr_rdview_host.h"
#include "purr_admin.h"
#include "purr_cli.h"
#include "commands.h"
#include "login.h"
#include "purr_users.h"
#include "purr_settings.h"
#include "purr_vm.h"
#include "purr_ui_service.h"
#include "purr_ui_core.h"

static const char *TAG = "rd-host";

#define MAX_PX 4096
#define WINDOW 3
#define FRAME_MS 25                      /* at least this long between frames: redraws that come close together go out as one */
#define SCENE_BATCH (16 * 1024)          /* the records of one walk of the second screen; what does not fit goes with the next */
#define SCENE_WALK_MS 150                /* a secondary GPU's screen is looked at this often */

static SemaphoreHandle_t s_mu;
static volatile int s_active;            /* a client is connected: the flush hook copies */
static uint16_t *s_fb;                   /* the shadow of the screen (PSRAM), s_w * s_h */
static int s_w, s_h;
static purr_rd_damage_t s_dmg;
static volatile int s_need_full;         /* a rectangle could not be copied in time: the screen is drawn again */
static volatile int s_extend;            /* this session shows a second screen (purr_rd_extend.c), not the device's own */
static volatile int s_gpu;               /* and describes it instead of sending its pixels (the secondary GPU) */
static volatile int s_admin;             /* the second screen is a remote administrator's desktop (purr_admin.c) */
static volatile int s_show_game;         /* "Show on ..." for a game: its pixels go to the second screen though remote.game is off */
static QueueHandle_t s_keys;             /* typed on a remote screen, waiting for the keypad to take them */
#define EXT_MIN_W 160
#define EXT_MIN_H 120
#define EXT_MAX_W 800
#define EXT_MAX_H 480

static struct {
    volatile uint8_t down;
    volatile uint8_t presses;           /* counts presses: one whose release arrived before the screen looked (a quick tap, or a network that delivered them together) still counts */
    volatile uint16_t x, y;
} s_touch;
static lv_indev_t *s_indev;

/* Who is connected, for what the screen says: watching this screen or using its command line is never silent. */
static char s_viewer[20], s_told[20];
static uint32_t s_left_ms;

static void viewer_name(const uint8_t id[8])
{
    static purr_link_peer_t pr[8];                             /* only the host's task comes here */
    int n = id != NULL ? purr_link_paired(pr, 8) : 0;
    snprintf(s_viewer, sizeof(s_viewer), "%s", id != NULL ? "A paired device" : "A display");
    for (int i = 0; i < n && i < 8; i++) {
        if (memcmp(pr[i].id, id, 8) == 0 && pr[i].name[0] != '\0') {
            snprintf(s_viewer, sizeof(s_viewer), "%s", pr[i].name);
        }
    }
}

static void tell(const char *title, const char *what)
{
    char t[72];
    snprintf(t, sizeof(t), "%s %s", s_viewer, what);
    purr_shell_notify(title, t);
}


/* ---------------------------------------------------------------- the settings key */

/* Off on a real device until the owner turns it on; on by default inside a virtual machine (purr_vm.h: the one runtime flag), where it is a test fixture and nobody's screen. */
static int enabled(void)
{
    return purr_settings_kv_int("remote.display", purr_vm_info()->present ? 1 : 0);
}

/* The service listens for screens, and for a remote administrator where one is allowed. */
static int listening(void)
{
    return enabled() || purr_admin_allowed();
}

int purr_rd_host_enabled(void) { return enabled(); }

void purr_rd_host_set_enabled(int on)
{
    purr_settings_kv_set("remote.display", on ? "1" : "0");
}

static int rd_get(char *o, size_t c)
{
    snprintf(o, c, "%s", enabled() ? "on" : "off");
    return 0;
}

static int rd_set(const char *v, char *e, size_t c)
{
    if (strcmp(v, "on") == 0 || strcmp(v, "1") == 0) {
        return purr_settings_kv_set("remote.display", "1");
    }
    if (strcmp(v, "off") == 0 || strcmp(v, "0") == 0) {
        return purr_settings_kv_set("remote.display", "0");
    }
    snprintf(e, c, "on or off");
    return -1;
}

static const purr_setting_t s_setting = {"remote.display", "serve this screen to paired devices on the network (PURR OS Mini, purrlink), over an encrypted stream", "on|off", 1, rd_get, rd_set};

/* The remote shell for a paired Mini (RemoteDisplay/SPEC.md section 4a): off until an administrator turns it on, and never in a virtual machine's default. */
static int shell_enabled(void)
{
    return purr_settings_kv_int("remote.shell", 0);
}

int purr_rd_shell_enabled(void) { return shell_enabled(); }

static int sh_get(char *o, size_t c)
{
    snprintf(o, c, "%s", shell_enabled() ? "on" : "off");
    return 0;
}

static int sh_set(const char *v, char *e, size_t c)
{
    if (strcmp(v, "on") == 0 || strcmp(v, "1") == 0) {
        return purr_settings_kv_set("remote.shell", "1");
    }
    if (strcmp(v, "off") == 0 || strcmp(v, "0") == 0) {
        return purr_settings_kv_set("remote.shell", "0");
    }
    snprintf(e, c, "on or off");
    return -1;
}

static const purr_setting_t s_shell_setting = {"remote.shell", "let a paired device open a shell on this device, over the network or the proximity link (it signs in with the password of the account that is signed in here; never while the screen is locked)", "on|off", 1, sh_get, sh_set};

/* ---------------------------------------------------------------- the flush hook */

/* One drawn rectangle into the shadow of whichever screen this session shows. -1 when there is no session, or the sender held the shadow too long. */
static int shadow_put(int x, int y, int w, int h, const uint16_t *px, uint32_t wait_ms)
{
    if (!s_active || s_mu == NULL || xSemaphoreTake(s_mu, pdMS_TO_TICKS(wait_ms)) != pdTRUE) {
        return -1;
    }
    if (s_fb != NULL && x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= s_w && y + h <= s_h) {
        for (int r = 0; r < h; r++) {
            memcpy(s_fb + (size_t)(y + r) * s_w + x, px + (size_t)r * w, (size_t)w * 2);
        }
        purr_rd_damage_add(&s_dmg, x, y, w, h);
    }
    xSemaphoreGive(s_mu);
    return 0;
}

static void push_rect(int x, int y, int w, int h, const uint16_t *px)
{
    if (s_active && s_mu != NULL && shadow_put(x, y, w, h, px, 20) != 0) {
        s_need_full = 1;                                         /* the sender is busy copying: do not hold the UI, send everything next time */
    }
}

/* ---------------------------------------------------------------- a game on the second screen */

static int game_blit(void *ctx, int x, int y, int w, int h, const uint16_t *px)
{
    (void)ctx;
    return shadow_put(x, y, w, h, px, 100);                      /* a game's own task may wait a little: a lost piece of its picture is not drawn again */
}

/* Where a running game draws: on the second screen while one is connected and remote.game is on, else on this panel. */
static void game_left(void);

static void game_screen(void)
{
    xSemaphoreTake(s_mu, portMAX_DELAY);
    int on = s_active && s_extend && !s_gpu && !s_admin &&                                   /* pixels, so not for a client that takes descriptions */
             (s_show_game || purr_settings_kv_int("remote.game", 0));
    purr_catrt_game_set_remote(on ? game_blit : NULL, on ? s_w : 0, on ? s_h : 0, on ? game_left : NULL);
    xSemaphoreGive(s_mu);
}

/* A game gave the second screen back: what was there before draws again, and a one-off "Show on" is over. */
static void game_left(void)
{
    if (s_show_game) {
        s_show_game = 0;
        game_screen();
    }
    purr_rd_extend_redraw();
}

int purr_rd_host_screen(char *name, size_t cap, int *w, int *h)
{
    if (!s_active || !s_extend || s_admin) {
        return 0;
    }
    snprintf(name, cap, "%s", s_viewer[0] != '\0' ? s_viewer : "the second screen");
    *w = s_w;
    *h = s_h;
    return s_gpu ? 2 : 1;
}

void purr_rd_host_show_game(void)
{
    s_show_game = 1;
    game_screen();
}

/* ---------------------------------------------------------------- a secondary GPU: the records of one walk, gathered on the UI task and sent from the session's */

typedef struct {
    uint8_t *buf;
    int used;
} batch_t;

static int batch_emit(void *ctx, uint8_t type, const uint8_t *p, int len)
{
    batch_t *b = ctx;
    if (b->used + 3 + len > SCENE_BATCH) {
        return -1;
    }
    b->buf[b->used] = type;
    b->buf[b->used + 1] = (uint8_t)len;
    b->buf[b->used + 2] = (uint8_t)(len >> 8);
    memcpy(b->buf + b->used + 3, p, (size_t)len);
    b->used += 3 + len;
    return 0;
}

static int gm_get(char *out, size_t cap)
{
    snprintf(out, cap, "%s", purr_settings_kv_int("remote.game", 0) ? "on" : "off");
    return 0;
}

static int gm_set(const char *v, char *e, size_t c)
{
    int on;
    if (purr_settings_parse_bool(v, &on) != 0) {
        snprintf(e, c, "on or off");
        return -1;
    }
    int r = purr_settings_kv_set("remote.game", on ? "1" : "0");
    game_screen();
    return r;
}

static const purr_setting_t s_game_setting = {"remote.game", "while a second screen is connected (Extend), a running game draws there and this device is its controller", "on|off", 1, gm_get, gm_set};

void purr_rd_host_flush(int x, int y, int w, int h, const uint16_t *px)
{
    if (!s_extend) {
        push_rect(x, y, w, h, px);
    }
}

/* ---------------------------------------------------------------- the client's keys */

static void key_in(uint16_t k)
{
    if (s_keys == NULL || w10m_is_locked()) {                    /* a locked screen is display only */
        return;
    }
    if (!((k >= 32 && k <= 127) || k == 8 || k == 9 || k == 13 || k == 27 || (k >= PURR_RD_KEY_UP && k <= PURR_RD_KEY_HOME))) {
        return;
    }
    (void)xQueueSend(s_keys, &k, 0);                             /* typed faster than it is read: dropped, never blocked on */
}

int purr_rd_host_key(char *c, uint32_t *lv_key)
{
    uint16_t k;
    if (s_keys == NULL || xQueueReceive(s_keys, &k, 0) != pdTRUE || w10m_is_locked()) {
        return 0;
    }
    switch (k) {
    case PURR_RD_KEY_UP:    *lv_key = LV_KEY_UP; break;
    case PURR_RD_KEY_DOWN:  *lv_key = LV_KEY_DOWN; break;
    case PURR_RD_KEY_LEFT:  *lv_key = LV_KEY_LEFT; break;
    case PURR_RD_KEY_RIGHT: *lv_key = LV_KEY_RIGHT; break;
    case PURR_RD_KEY_HOME:  *lv_key = LV_KEY_HOME; break;
    default:                *c = (char)k; break;
    }
    return 1;
}

/* ---------------------------------------------------------------- the client's touch */

static void remote_touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    static uint8_t seen;
    uint8_t presses = s_touch.presses;
    int pressed = s_touch.down || presses != seen;
    seen = presses;
    if (s_active && !s_extend && pressed && !w10m_is_locked()) {      /* a locked screen is display only (RemoteDisplay/SPEC.md section 4) */
        data->point.x = s_touch.x;
        data->point.y = s_touch.y;
        data->state = LV_INDEV_STATE_PRESSED;
        purr_rd_note_press(1);
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

static volatile uint8_t s_press_remote;

void purr_rd_note_press(int remote)
{
    s_press_remote = (uint8_t)(remote != 0);
}

int purr_rd_latest_press_was_remote(void)
{
    return s_press_remote;
}

int purr_rd_refused_remote(lv_event_t *e)
{
    /* A click carries the input that made it. A switch's change does not, and LVGL's "active input" is right while it handles one. */
    lv_indev_t *in = lv_event_get_code(e) == LV_EVENT_CLICKED ? lv_event_get_indev(e) : lv_indev_active();
    if (in == NULL || (in != s_indev && !purr_lvgl_indev_is_remote_key(in))) {
        return 0;
    }
    purr_shell_notify("On this device only", "A connected screen cannot approve that. Do it on the device itself.");
    return 1;
}

static void *make_indev(void *arg)
{
    (void)arg;
    if (s_indev == NULL) {
        s_indev = lv_indev_create();
        lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(s_indev, remote_touch_read_cb);
    }
    return NULL;
}

/* ---------------------------------------------------------------- sockets */

static int recv_exact(int s, uint8_t *p, int n)
{
    int got = 0;
    while (got < n) {
        int r = recv(s, p + got, n - got, 0);
        if (r <= 0) {
            return -1;
        }
        got += r;
    }
    return 0;
}

static int send_all(int s, const uint8_t *p, int n)
{
    while (n > 0) {
        int r = send(s, p, n, 0);
        if (r <= 0) {
            return -1;
        }
        p += r;
        n -= r;
    }
    return 0;
}

static uint16_t s_seq;

/* The stream of this session when it is secure (a paired device's, sealed record by record by the link driver), 0 when it is the plain one. A secure message on the wire is
 * a 16-bit length and then the record; the protocol message inside is exactly what the plain stream carries. */
static int s_stream;
static uint8_t *s_txb;                   /* 2 + the longest message + the record's overhead */
static uint8_t *s_rxb;
static uint8_t *s_ptb;
#define SEAL_EXTRA 26
#define TXB_LEN (2 + PURR_RD_HDR_LEN + PURR_RD_RECT_HEAD + MAX_PX * 2 + 16 + SEAL_EXTRA)
#define RXB_LEN (2 + 512 + SEAL_EXTRA)

static int tx_msg(int s, const uint8_t *m, int n)
{
    if (s_stream == 0) {
        return send_all(s, m, n);
    }
    int rl = purr_link_stream_seal(s_stream, 0, m, (size_t)n, s_txb + 2, TXB_LEN - 2);
    if (rl <= 0) {
        return -1;
    }
    s_txb[0] = (uint8_t)(rl & 0xFF);
    s_txb[1] = (uint8_t)(rl >> 8);
    return send_all(s, s_txb, 2 + rl);
}

/* One protocol message from the peer: its header and body (at most 256 bytes of it). */
static int rx_msg(int s, purr_rd_hdr_t *h, uint8_t *body, int cap)
{
    uint8_t hdr[PURR_RD_HDR_LEN];
    if (s_stream == 0) {
        if (recv_exact(s, hdr, sizeof(hdr)) != 0 || purr_rd_hdr_get(hdr, sizeof(hdr), h) < 0 || (int)h->len > cap || recv_exact(s, body, (int)h->len) != 0) {
            return -1;
        }
        return 0;
    }
    uint8_t lb[2];
    if (recv_exact(s, lb, 2) != 0) {
        return -1;
    }
    int rl = lb[0] | (lb[1] << 8);
    if (rl < SEAL_EXTRA || rl > RXB_LEN - 2 || recv_exact(s, s_rxb, rl) != 0) {
        return -1;
    }
    uint8_t ch;
    int pl = purr_link_stream_open(s_stream, s_rxb, (size_t)rl, &ch, s_ptb, RXB_LEN);
    if (pl < PURR_RD_HDR_LEN || purr_rd_hdr_get(s_ptb, pl, h) < 0 || (int)h->len > cap || PURR_RD_HDR_LEN + (int)h->len != pl) {
        return -1;                                          /* did not authenticate, or was not one whole message: the connection ends */
    }
    memcpy(body, s_ptb + PURR_RD_HDR_LEN, h->len);
    return 0;
}

static int send_msg(int s, uint8_t type, const uint8_t *payload, int len)
{
    uint8_t b[PURR_RD_HDR_LEN + 128];
    if (len > 128) {
        return -1;
    }
    purr_rd_hdr_t h = {type, 0, s_seq++, (uint32_t)len};
    purr_rd_hdr_put(&h, b, sizeof(b));
    if (len > 0) {
        memcpy(b + PURR_RD_HDR_LEN, payload, (size_t)len);
    }
    return tx_msg(s, b, PURR_RD_HDR_LEN + len);
}

static void devid(uint8_t id[8])
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    memset(id, 0, 8);
    memcpy(id, mac, 6);
}

static void answer_probe(int udp, const struct sockaddr_in *to)
{
    uint8_t pk[40];
    memset(pk, 0, sizeof(pk));
    memcpy(pk, "PRD1", 4);
    pk[4] = 1;                                                   /* kind: announce */
    pk[5] = (uint8_t)(PURR_RD_TCP_PORT & 0xFF);
    pk[6] = (uint8_t)(PURR_RD_TCP_PORT >> 8);
    pk[7] = 1;                                                   /* accepting (the setting is on) */
    devid(pk + 8);
    snprintf((char *)pk + 16, 24, "PURR OS %02X%02X", pk[12], pk[13]);
    sendto(udp, pk, sizeof(pk), 0, (const struct sockaddr *)to, sizeof(*to));
}

/* ---------------------------------------------------------------- one session */

/* ---------------------------------------------------------------- the remote shell */

#define SHELL_WORKER_STACK 12288

typedef struct {
    int cs;
    char line[PURR_RDT_MAX_TEXT + 1];
    TaskHandle_t waiter;
    int rc;
    char buf[PURR_RDT_MAX_TEXT];
    int n;
    volatile int dead;                   /* a send failed: the link is gone */
} shell_job_t;

static int shell_send(int cs, const uint8_t *p, int n)
{
    return send_msg(cs, PURR_RD_T_SHELL, p, n);
}

static void shell_flush(shell_job_t *j)
{
    if (j->n > 0 && !j->dead) {
        uint8_t b[PURR_RDT_MAX_TEXT + 1];
        j->buf[j->n] = '\0';
        int n = purr_rdt_text_put(PURR_RDT_OUT, j->buf, b, sizeof(b));
        if (n < 0 || shell_send(j->cs, b, n) != 0) {
            j->dead = 1;
        }
    }
    j->n = 0;
}

static void shell_put(void *ctx, char c)
{
    shell_job_t *j = ctx;
    if (c == '\r') {
        return;
    }
    if (j->n >= PURR_RDT_MAX_TEXT - 1) {
        shell_flush(j);
    }
    j->buf[j->n++] = c;
    if (c == '\n') {
        shell_flush(j);
    }
}

/* One line, on a task of its own with a stack in internal RAM (a command may touch flash, which a PSRAM stack must not do). */
static void shell_worker(void *arg)
{
    shell_job_t *j = arg;
    static purr_cli_t cli;
    int n = 0;
    const purr_cmd_t *cmds = purr_commands(&n);
    purr_cli_init(&cli, cmds, n, shell_put, j, "");
    j->rc = purr_cli_run(&cli, j->line);
    shell_flush(j);
    xTaskNotifyGive(j->waiter);
    vTaskDelete(NULL);
}

static int shell_run_line(int cs, const char *line)
{
    static shell_job_t job;                                       /* one line at a time, one session at a time */
    memset(&job, 0, sizeof(job));
    job.cs = cs;
    job.waiter = xTaskGetCurrentTaskHandle();
    snprintf(job.line, sizeof(job.line), "%s", line);
    if (xTaskCreate(shell_worker, "rd-shell", SHELL_WORKER_STACK, &job, 3, NULL) != pdPASS) {
        uint8_t b[PURR_RDT_MAX_TEXT + 1];
        int n = purr_rdt_text_put(PURR_RDT_OUT, "not enough memory to run that\n", b, sizeof(b));
        shell_send(cs, b, n);
        job.rc = 1;
    } else if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(120000)) == 0) {
        return -1;                                                /* a command that never ends: the session is dropped (the worker may still be running) */
    }
    uint8_t d[2];
    int n = purr_rdt_done_put(job.rc, d, sizeof(d));
    return job.dead || shell_send(cs, d, n) != 0 ? -1 : 0;
}

/* The session of a client that asked for the shell only. The caller has already checked the secure stream, the setting and the hello. */
static int view_reply(void *sctx, const uint8_t *frame, int n)
{
    return shell_send(*(int *)sctx, frame, n);
}

static void shell_session(int cs)
{
    int logged = 0, fails = 0;
    uint8_t body[256];
    purr_rd_hdr_t h;
    struct timeval tv = {.tv_sec = 60};
    setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));         /* a client that says nothing for a minute is dropped */
    ESP_LOGI(TAG, "a paired Mini opened the shell");
    while (rx_msg(cs, &h, body, sizeof(body)) == 0) {
        if (h.type == PURR_RD_T_PING && h.len >= 4) {
            send_msg(cs, PURR_RD_T_PONG, body, 4);
            continue;
        }
        if (h.type == PURR_RD_T_BYE || h.type == PURR_RD_T_ERROR) {
            break;
        }
        if (h.type != PURR_RD_T_SHELL || h.len < 1) {
            continue;
        }
        uint8_t out[PURR_RDT_MAX_TEXT + 2];
        if (body[0] == PURR_RDT_CLOSE) {
            break;
        }
        if (body[0] == PURR_RDT_LOGIN) {
            char user[PURR_RDT_MAX_NAME], pass[72];
            const char *why = NULL;
            if (purr_rdt_login_get(body, (int)h.len, user, sizeof(user), pass, sizeof(pass)) != 0) {
                why = "bad request";
            } else if (!shell_enabled()) {
                why = "the shell is off on this device";
            } else if (w10m_is_locked()) {
                why = "this device is locked";
            } else if (purr_login_remote_wait() > 0) {
                why = "too many tries: wait a moment";
            } else {
                int ok = purr_login_current() != NULL && strcmp(purr_login_current()->name, user) == 0 && purr_shadow_check(purr_login_shadow(), user, pass);
                purr_login_remote_result(ok);
                if (!ok) {
                    why = "wrong account or password";
                }
            }
            memset(pass, 0, sizeof(pass));
            memset(body, 0, sizeof(body));                              /* the sign-in carried the password */
            int n = purr_rdt_result_put(why == NULL, why == NULL ? "signed in" : why, out, sizeof(out));
            if (why == NULL) {
                logged = 1;
                ESP_LOGW(TAG, "remote shell: %s signed in from a paired Mini", user);
                tell("Command line", "signed in to this device's command line");
            } else {
                logged = 0;
                ESP_LOGW(TAG, "remote shell refused: %s", why);
                vTaskDelay(pdMS_TO_TICKS(1500 * (1 + fails)));        /* every wrong password costs more time */
                fails++;
            }
            if (shell_send(cs, out, n) != 0 || fails >= 3) {
                break;
            }
            continue;
        }
        if (body[0] == PURR_RDV_REQ) {                     /* an app's views and actions, for a client that paints them (purr_rdview.h) */
            if (!logged || !shell_enabled() || w10m_is_locked()) {
                int n = purr_rdt_result_put(0, "not signed in", out, sizeof(out));
                shell_send(cs, out, n);
                logged = 0;
                continue;
            }
            purr_rdview_host_handle(body, (int)h.len, view_reply, &cs);
            continue;
        }
        if (body[0] == PURR_RDT_LINE) {
            char line[PURR_RDT_MAX_TEXT + 1];
            if (!logged || !shell_enabled() || w10m_is_locked() || purr_rdt_text_get(PURR_RDT_LINE, body, (int)h.len, line, sizeof(line)) != 0) {
                int n = purr_rdt_result_put(0, "not signed in", out, sizeof(out));
                shell_send(cs, out, n);
                logged = 0;
                continue;
            }
            ESP_LOGI(TAG, "remote shell: %.60s", line);
            if (shell_run_line(cs, line) != 0) {
                break;
            }
        }
    }
    ESP_LOGI(TAG, "the remote shell closed");
}

static void admin_state(int cs, int state, uint32_t seconds)
{
    const uint8_t m[3] = {PURR_RD_ADMIN_STATE, (uint8_t)state, (uint8_t)(seconds > 255 ? 255 : seconds)};
    (void)send_msg(cs, PURR_RD_T_ADMIN, m, sizeof(m));
}

/* A remote administrator: the sign-in, then the local user's 30 second warning. 0 once the session is the administrator's; -1 to end. */
static int admin_gate(int cs, const uint8_t who[8])
{
    uint8_t body[256];
    purr_rd_hdr_t h;
    struct timeval tv = {.tv_sec = 30};                          /* time to type the password */
    setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (rx_msg(cs, &h, body, sizeof(body)) != 0 || h.type != PURR_RD_T_ADMIN || h.len < 1 || body[0] != PURR_RD_ADMIN_ASK) {
        return -1;
    }
    char user[PURR_RDT_MAX_NAME], pass[72];
    const char *why = "bad request";
    if (purr_rdt_login_get(body, (int)h.len, user, sizeof(user), pass, sizeof(pass)) == 0) {
        why = purr_admin_ask(who, user, pass);
    }
    memset(pass, 0, sizeof(pass));
    memset(body, 0, sizeof(body));                               /* the request carried the password */
    uint8_t out[PURR_RDT_MAX_TEXT + 2];
    int n = purr_rdt_result_put(why == NULL, why == NULL ? "the local user has been warned" : why, out, sizeof(out));
    if (send_msg(cs, PURR_RD_T_ADMIN, out, n) != 0 || why != NULL) {
        if (why != NULL) {
            ESP_LOGW(TAG, "refused a remote administrator: %s", why);
            vTaskDelay(pdMS_TO_TICKS(1500));
        }
        return -1;
    }
    tv.tv_sec = 3;
    setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int heard = 1, sent = -1;
    for (;;) {
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(cs, &rs);
        struct timeval wait = {.tv_sec = 0, .tv_usec = 250000};
        int r = select(cs + 1, &rs, NULL, NULL, &wait);
        if (r < 0) {
            return -1;
        }
        if (r > 0) {
            if (rx_msg(cs, &h, body, sizeof(body)) != 0) {
                return -1;                                       /* dropped: unless it comes back, nobody is signed out */
            }
            heard = 1;
            if (h.type == PURR_RD_T_PING && h.len >= 4) {
                (void)send_msg(cs, PURR_RD_T_PONG, body, 4);
            } else if (h.type == PURR_RD_T_BYE || (h.type == PURR_RD_T_ADMIN && h.len >= 1 && body[0] == PURR_RD_ADMIN_CLOSE)) {
                purr_admin_remote_end(who);
                return -1;
            }
        }
        uint32_t secs = 0;
        purr_admin_state_t st = purr_admin_poll(who, heard, &secs);
        heard = 0;
        if (st == PURR_ADMIN_ACTIVE) {
            admin_state(cs, 2, 0);
            return 0;
        }
        if (st != PURR_ADMIN_WARNING) {
            admin_state(cs, st == PURR_ADMIN_ENDED ? 3 : 0, 0);
            return -1;
        }
        if ((int)secs != sent) {
            sent = (int)secs;
            admin_state(cs, 1, secs);
        }
    }
}

static void session_inner(int cs)
{
    uint8_t who[8] = {0};
    wifi_ps_type_t old_ps = WIFI_PS_MIN_MODEM;
    int ps_set = 0;
    uint8_t body[256];
    purr_rd_hdr_t h;
    purr_display_info_t info;
    const purr_display_v2_t *d = purr_kernel_display();
    if (d == NULL || d->get_info(&info) != ESP_OK) {
        return;
    }
    s_w = info.width;
    s_h = info.height;
    struct timeval tv = {.tv_sec = 3};
    setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cs, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    s_seq = 0;

    /* A paired device opens with "PRS1" and the link's hello and gets a secure stream. A real device serves nothing else (SPEC.md section 4: a client the host does not know gets no screen data).
     * The plain stream is only for the test client in a virtual machine, and only while no device is paired. */
    uint8_t first[4];
    if (recv(cs, first, sizeof(first), MSG_PEEK) != (int)sizeof(first)) {
        return;
    }
    if (memcmp(first, "PRS1", 4) == 0) {
        uint8_t hello1[4 + 152], hello2[144];
        if (recv_exact(cs, hello1, sizeof(hello1)) != 0) {
            return;
        }
        s_stream = purr_link_stream_accept(hello1 + 4, 152, hello2, sizeof(hello2), who);
        if (s_stream < 1 || send_all(cs, hello2, sizeof(hello2)) != 0) {
            ESP_LOGW(TAG, "refused a display that is not paired with this device");
            return;
        }
        s_txb = heap_caps_malloc(TXB_LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_rxb = heap_caps_malloc(RXB_LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_ptb = heap_caps_malloc(RXB_LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_txb == NULL || s_rxb == NULL || s_ptb == NULL) {
            return;
        }
        ESP_LOGI(TAG, "a paired display connected (secure stream)");
        viewer_name(who);
    } else if (!purr_vm_info()->present || purr_link_has_peers() > 0) {
        ESP_LOGW(TAG, "refused a display that is not paired: only paired devices may look");
        return;
    } else {
        viewer_name(NULL);
    }
    purr_rd_hello_t hello;
    if (rx_msg(cs, &h, body, sizeof(body)) != 0 || h.type != PURR_RD_T_HELLO || h.len < PURR_RD_HELLO_LEN || purr_rd_hello_get(body, (int)h.len, &hello) < 0) {
        return;
    }
    int mode = h.len > PURR_RD_HELLO_LEN && !(hello.caps & PURR_RD_CAP_SHELLONLY) ? body[PURR_RD_HELLO_LEN] : PURR_RD_MODE_MIRROR;
    if (mode != PURR_RD_MODE_MIRROR && mode != PURR_RD_MODE_EXTEND && mode != PURR_RD_MODE_GPU && mode != PURR_RD_MODE_ADMIN) {
        const uint8_t err[] = {4, 'm', 'o', 'd', 'e'};
        send_msg(cs, PURR_RD_T_ERROR, err, sizeof(err));
        return;
    }
    if (mode != PURR_RD_MODE_MIRROR && hello.width >= EXT_MIN_W && hello.width <= EXT_MAX_W && hello.height >= EXT_MIN_H && hello.height <= EXT_MAX_H) {
        s_w = hello.width;                                       /* a second screen takes the viewer's size */
        s_h = hello.height;
    }
    if (mode == PURR_RD_MODE_ADMIN && (s_stream < 1 || !purr_admin_allowed() || (hello.caps & PURR_RD_CAP_SHELLONLY))) {
        const uint8_t err[] = {4, 'm', 'o', 'd', 'e'};
        send_msg(cs, PURR_RD_T_ERROR, err, sizeof(err));
        ESP_LOGW(TAG, "refused a remote administrator: %s", s_stream < 1 ? "not a paired device" : "not allowed on this device");
        return;
    }
    if (mode != PURR_RD_MODE_ADMIN && !enabled()) {              /* listening only for administrators: no screen, no shell */
        const uint8_t err[] = {4, 'm', 'o', 'd', 'e'};
        send_msg(cs, PURR_RD_T_ERROR, err, sizeof(err));
        return;
    }
    if (hello.major != PURR_RD_MAJOR || hello.width != s_w || hello.height != s_h || !(hello.formats & (1 << PURR_RD_FMT_RGB565))) {
        const uint8_t err[] = {1, 's', 'i', 'z', 'e'};
        send_msg(cs, PURR_RD_T_ERROR, err, sizeof(err));
        ESP_LOGW(TAG, "refused a client: %dx%d (major %d), this screen is %dx%d", hello.width, hello.height, hello.major, s_w, s_h);
        return;
    }
    if (hello.max_px < s_w) {                                    /* a piece smaller than one row of the screen: not worth the thousands of messages it would take */
        const uint8_t err[] = {2, 'b', 'u', 'f'};
        send_msg(cs, PURR_RD_T_ERROR, err, sizeof(err));
        return;
    }
    if (hello.caps & PURR_RD_CAP_SHELLONLY) {                    /* the Terminal: no screen stream, only the shell, and only over the encrypted stream of a paired device */
        if (s_stream < 1 || !shell_enabled()) {
            const uint8_t err[] = {3, 's', 'h', 'e', 'l', 'l'};
            send_msg(cs, PURR_RD_T_ERROR, err, sizeof(err));
            ESP_LOGW(TAG, "refused a shell: %s", s_stream < 1 ? "not a paired device" : "the shell is off");
            return;
        }
        purr_rd_welcome_t sw = {PURR_RD_MAJOR, PURR_RD_MINOR, PURR_RD_FMT_RGB565, PURR_RD_CODEC_BIT(PURR_RD_CODEC_RAW), (uint16_t)s_w, (uint16_t)s_h, 0, 1, 0, esp_random()};
        uint8_t swb[PURR_RD_WELCOME_LEN];
        purr_rd_welcome_put(&sw, swb, sizeof(swb));
        if (send_msg(cs, PURR_RD_T_WELCOME, swb, sizeof(swb)) == 0) {
            shell_session(cs);
        }
        return;
    }
    unsigned codecs = (hello.codecs & 7u) | PURR_RD_CODEC_BIT(PURR_RD_CODEC_RAW);
    int max_px = hello.max_px < MAX_PX ? hello.max_px : MAX_PX;
    ESP_LOGI(TAG, "display '%.15s' %dx%d%s, codecs %u, up to %d pixels a piece", hello.board, hello.width, hello.height, mode == PURR_RD_MODE_EXTEND ? " (second screen)" : mode == PURR_RD_MODE_GPU ? " (secondary GPU)" : "", codecs, max_px);

    purr_rd_welcome_t wel = {PURR_RD_MAJOR, PURR_RD_MINOR, PURR_RD_FMT_RGB565, (uint8_t)codecs, (uint16_t)s_w, (uint16_t)s_h, (uint16_t)max_px, WINDOW, (uint8_t)mode, esp_random()};
    uint8_t wb[PURR_RD_WELCOME_LEN];
    purr_rd_welcome_put(&wel, wb, sizeof(wb));
    if (send_msg(cs, PURR_RD_T_WELCOME, wb, sizeof(wb)) != 0) {
        return;
    }

    int admin = mode == PURR_RD_MODE_ADMIN;
    if (admin && admin_gate(cs, who) != 0) {
        return;
    }

    uint8_t *raw = heap_caps_malloc(MAX_PX * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *out = heap_caps_malloc(PURR_RD_HDR_LEN + PURR_RD_RECT_HEAD + MAX_PX * 2 + 16, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint16_t *table = heap_caps_malloc(PURR_RD_LZ4_TABLE * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint16_t *fb = heap_caps_malloc((size_t)s_w * s_h * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    purr_scene_host_t *scene = NULL;                             /* a secondary GPU: what the client has, and the next records for it */
    batch_t batch = {NULL, 0};
    int64_t walked = 0;
    if (raw == NULL || out == NULL || table == NULL || fb == NULL) {
        ESP_LOGW(TAG, "no memory for a session");
        goto done;
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    purr_rd_damage_init(&s_dmg, s_w, s_h);
    memset(fb, 0xFF, (size_t)s_w * s_h * 2);
    s_fb = fb;
    s_need_full = 0;
    s_gpu = mode == PURR_RD_MODE_GPU;
    s_extend = mode != PURR_RD_MODE_MIRROR;                      /* before s_active: the device's own screen must never be copied into a second screen's picture */
    s_admin = admin;
    s_show_game = 0;
    s_active = 1;
    xSemaphoreGive(s_mu);
    if (!admin && (strcmp(s_viewer, s_told) != 0 || (uint32_t)(esp_timer_get_time() / 1000) - s_left_ms > 60000u)) {     /* a connection that drops and returns is not told twice */
        tell("Screen shared", s_extend ? "is using a second screen" : "is viewing and can touch this screen");
        snprintf(s_told, sizeof(s_told), "%s", s_viewer);
    }
    if (s_extend) {
        if (purr_rd_extend_start_with(s_w, s_h, s_gpu ? NULL : push_rect, admin ? purr_admin_build_desktop : NULL) != 0) {
            ESP_LOGW(TAG, "no memory for a second screen");
            goto done;
        }
        game_screen();
        if (s_gpu) {
            scene = heap_caps_calloc(1, sizeof(*scene), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            batch.buf = heap_caps_malloc(SCENE_BATCH, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            uint8_t size[4] = {(uint8_t)s_w, (uint8_t)(s_w >> 8), (uint8_t)s_h, (uint8_t)(s_h >> 8)};
            if (scene == NULL || batch.buf == NULL || send_msg(cs, PURR_RD_T_SCENE, size, sizeof(size)) != 0) {
                goto done;
            }
        }
    } else {
        purr_ui_service_run(make_indev, NULL, NULL);
        purr_ui_service_repaint();                               /* the whole screen is drawn again: every rectangle of it goes through the flush hook into the shadow */
    }

    ps_set = esp_wifi_get_ps(&old_ps) == ESP_OK && esp_wifi_set_ps(WIFI_PS_NONE) == ESP_OK;      /* no modem sleep while a display is connected: it wakes in bursts and shows up as lag */
    int inflight = 0, swallow = 0, admin_heard = 1;
    int64_t admin_at = 0;
    uint32_t frame = 0, st_frames = 0, st_bytes = 0, st_stalls = 0;
    int64_t last_frame = 0, st_t0 = esp_timer_get_time();
    for (;;) {
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(cs, &rs);
        struct timeval wait = {.tv_sec = 0, .tv_usec = 10000};
        int r = select(cs + 1, &rs, NULL, NULL, &wait);
        if (r < 0) {
            break;
        }
        if (r > 0) {
            if (rx_msg(cs, &h, body, sizeof(body)) != 0) {
                break;
            }
            if (h.type == PURR_RD_T_ACK) {
                if (inflight > 0) {
                    inflight--;
                }
            } else if (h.type == PURR_RD_T_INPUT) {
                purr_rd_input_t in;
                if (purr_rd_input_get(body, (int)h.len, &in) >= 0) {
                    int x = in.x < s_w ? in.x : s_w - 1, y = in.y < s_h ? in.y : s_h - 1;
                    if (s_extend) {                                  /* the second screen: its own finger and keys */
                        if (in.kind <= PURR_RD_IN_TOUCH_UP && !purr_catrt_game_on_remote()) {     /* under a game, the screen's own buttons are not there to press */
                            purr_rd_extend_touch(in.kind != PURR_RD_IN_TOUCH_UP, x, y);
                        } else if (in.kind == PURR_RD_IN_KEY_DOWN) {
                            purr_rd_extend_key(in.x);
                        }
                    } else if (in.kind == PURR_RD_IN_TOUCH_DOWN) {
                        /* Using a device from afar is using it: it stays awake. A touch that woke a sleeping screen does only that, as a finger on the glass would. */
                        swallow = purr_power_sys_activity();
                        s_touch.x = x;
                        s_touch.y = y;
                        s_touch.down = !swallow;
                        if (!swallow) {
                            s_touch.presses++;
                        }
                    } else if (in.kind == PURR_RD_IN_TOUCH_MOVE) {
                        s_touch.x = x;
                        s_touch.y = y;
                        s_touch.down = !swallow;
                    } else if (in.kind == PURR_RD_IN_TOUCH_UP) {
                        s_touch.down = 0;
                    } else if (in.kind == PURR_RD_IN_KEY_DOWN && !purr_power_sys_activity()) {
                        key_in(in.x);
                    }
                }
            } else if (h.type == PURR_RD_T_PING && h.len >= 4) {
                if (send_msg(cs, PURR_RD_T_PONG, body, 4) != 0) {
                    break;
                }
            } else if (h.type == PURR_RD_T_BYE || (admin && h.type == PURR_RD_T_ADMIN && h.len >= 1 && body[0] == PURR_RD_ADMIN_CLOSE)) {
                if (admin) {
                    purr_admin_remote_end(who);                  /* on purpose: the session ends; a dropped link only waits */
                }
                break;
            } else if (h.type == PURR_RD_T_ERROR) {
                break;
            }
            admin_heard = 1;
        }
        if (admin && esp_timer_get_time() - admin_at > 250000) {
            admin_at = esp_timer_get_time();
            purr_admin_state_t st = purr_admin_poll(who, admin_heard, NULL);
            admin_heard = 0;
            if (st != PURR_ADMIN_ACTIVE) {
                admin_state(cs, st == PURR_ADMIN_ENDED ? 3 : 0, 0);
                break;
            }
        }
        if (esp_timer_get_time() - st_t0 > 5000000) {            /* how the stream is doing, every five seconds (frames, kilobytes, times the window was full) */
            ESP_LOGI(TAG, "stream: %u frames, %u KB, window full %u times in 5 s", (unsigned)st_frames, (unsigned)(st_bytes / 1024), (unsigned)st_stalls);
            st_frames = st_bytes = st_stalls = 0;
            st_t0 = esp_timer_get_time();
        }
        if (inflight >= WINDOW) {
            st_stalls++;
            continue;
        }
        if ((esp_timer_get_time() - last_frame) / 1000 < FRAME_MS) {
            continue;
        }
        if (s_gpu) {                                             /* what changed on the second screen, then draw */
            if ((esp_timer_get_time() - walked) / 1000 < SCENE_WALK_MS) {
                continue;
            }
            walked = esp_timer_get_time();
            batch.used = 0;
            if (purr_rd_extend_describe(scene, batch_emit, &batch) != 0 || batch.used == 0) {
                continue;
            }
            int bad = 0;
            for (int at = 0; at < batch.used && !bad;) {
                int len = batch.buf[at + 1] | (batch.buf[at + 2] << 8);
                bad = send_msg(cs, batch.buf[at], batch.buf + at + 3, len) != 0;
                st_bytes += (uint32_t)(PURR_RD_HDR_LEN + len);
                at += 3 + len;
            }
            uint8_t cf[4] = {(uint8_t)frame, (uint8_t)(frame >> 8), (uint8_t)(frame >> 16), (uint8_t)(frame >> 24)};
            frame++;
            if (bad || send_msg(cs, PURR_RD_T_COMMIT, cf, 4) != 0) {
                break;
            }
            inflight++;
            st_frames++;
            last_frame = esp_timer_get_time();
            continue;
        }
        purr_rd_rect_t rects[PURR_RD_DAMAGE_MAX];
        int n;
        if (s_need_full) {                                       /* one rectangle never reached the shadow: draw everything again (resending the shadow would not have it) */
            s_need_full = 0;
            if (s_extend) {
                purr_rd_extend_redraw();
            } else {
                purr_ui_service_repaint();
            }
        }
        xSemaphoreTake(s_mu, portMAX_DELAY);
        n = purr_rd_damage_take(&s_dmg, rects, PURR_RD_DAMAGE_MAX);
        xSemaphoreGive(s_mu);
        if (n == 0) {
            continue;
        }
        int failed = 0;
        for (int i = 0; i < n && !failed; i++) {
            purr_rd_rect_t pieces[256];
            int np = purr_rd_split(rects[i], max_px, pieces, 256);
            if (np < 0) {
                np = 0;
                pieces[0] = rects[i];                              /* cannot happen with a 4096 piece on a 320 x 240 screen; send nothing rather than guess */
            }
            for (int k = 0; k < np && !failed; k++) {
                purr_rd_rect_t p = pieces[k];
                int px = p.w * p.h;
                xSemaphoreTake(s_mu, portMAX_DELAY);
                for (int row = 0; row < p.h; row++) {
                    memcpy(raw + (size_t)row * p.w * 2, s_fb + (size_t)(p.y + row) * s_w + p.x, (size_t)p.w * 2);
                }
                xSemaphoreGive(s_mu);
                const uint16_t *pp = (const uint16_t *)raw;
                int flat = 1;
                for (int q = 1; q < px && flat; q++) {
                    flat = pp[q] == pp[0];
                }
                uint8_t *m = out + PURR_RD_HDR_LEN;
                int len, type;
                if (flat) {
                    purr_rd_fill_t f = {p, pp[0]};
                    len = purr_rd_fill_put(&f, m, PURR_RD_FILL_LEN);
                    type = PURR_RD_T_FILL;
                } else {
                    uint8_t codec;
                    int e = purr_rd_encode_best(raw, px * 2, PURR_RD_FMT_RGB565, codecs, m + PURR_RD_RECT_HEAD, px * 2 + 16, table, &codec);
                    if (e < 0) {
                        failed = 1;
                        break;
                    }
                    purr_rd_rect_msg_t rm = {p, codec, PURR_RD_FMT_RGB565};
                    purr_rd_rect_put(&rm, m, PURR_RD_RECT_HEAD);
                    len = PURR_RD_RECT_HEAD + e;
                    type = PURR_RD_T_RECT;
                }
                purr_rd_hdr_t mh = {(uint8_t)type, 0, s_seq++, (uint32_t)len};
                purr_rd_hdr_put(&mh, out, PURR_RD_HDR_LEN);
                if (tx_msg(cs, out, PURR_RD_HDR_LEN + len) != 0) {
                    failed = 1;
                }
                st_bytes += (uint32_t)(PURR_RD_HDR_LEN + len);
            }
        }
        if (failed) {
            break;
        }
        uint8_t pf[4] = {(uint8_t)frame, (uint8_t)(frame >> 8), (uint8_t)(frame >> 16), (uint8_t)(frame >> 24)};
        frame++;
        if (send_msg(cs, PURR_RD_T_PRESENT, pf, 4) != 0) {
            break;
        }
        inflight++;
        st_frames++;
        last_frame = esp_timer_get_time();
    }
done:
    if (ps_set) {
        esp_wifi_set_ps(old_ps);
    }
    s_active = 0;
    s_touch.down = 0;
    heap_caps_free(scene);
    heap_caps_free(batch.buf);
    if (s_extend) {
        game_screen();                                           /* a game that was there comes back to the panel */
        purr_rd_extend_stop();
        s_extend = 0;
        s_gpu = 0;
    }
    xQueueReset(s_keys);
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_fb = NULL;
    xSemaphoreGive(s_mu);
    heap_caps_free(fb);
    heap_caps_free(raw);
    heap_caps_free(out);
    heap_caps_free(table);
    ESP_LOGI(TAG, "session ended");
}

static void session(int cs)
{
    s_stream = 0;
    s_txb = s_rxb = s_ptb = NULL;
    s_viewer[0] = '\0';
    session_inner(cs);
    if (s_viewer[0] != '\0' && strcmp(s_viewer, s_told) == 0) {
        s_left_ms = (uint32_t)(esp_timer_get_time() / 1000);
    }
    if (s_stream > 0) {
        purr_link_stream_close(s_stream);
    }
    s_stream = 0;
    heap_caps_free(s_txb);
    heap_caps_free(s_rxb);
    heap_caps_free(s_ptb);
    s_txb = s_rxb = s_ptb = NULL;
}

static void serve(void)
{
    int udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int lis = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (udp < 0 || lis < 0) {
        goto out;
    }
    int one = 1;
    setsockopt(udp, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(lis, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_ANY)};
    a.sin_port = htons(PURR_RD_DISCOVERY_PORT);
    if (bind(udp, (struct sockaddr *)&a, sizeof(a)) != 0) {
        goto out;
    }
    a.sin_port = htons(PURR_RD_TCP_PORT);
    if (bind(lis, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(lis, 1) != 0) {
        goto out;
    }
    ESP_LOGI(TAG, "listening: discovery %d, display %d", PURR_RD_DISCOVERY_PORT, PURR_RD_TCP_PORT);
    for (;;) {
        purr_net_status_t ns;
        purr_net_status(&ns);
        if (!listening() || !ns.connected) {
            break;
        }
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(udp, &rs);
        FD_SET(lis, &rs);
        struct timeval wait = {.tv_sec = 0, .tv_usec = 500000};
        int mx = (udp > lis ? udp : lis) + 1;
        if (select(mx, &rs, NULL, NULL, &wait) <= 0) {
            continue;
        }
        if (FD_ISSET(udp, &rs)) {
            uint8_t pk[64];
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            int n = recvfrom(udp, pk, sizeof(pk), 0, (struct sockaddr *)&from, &fl);
            if (n >= 12 && memcmp(pk, "PRD1", 4) == 0) {
                answer_probe(udp, &from);
            }
        }
        if (FD_ISSET(lis, &rs)) {
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            int cs = accept(lis, (struct sockaddr *)&from, &fl);
            if (cs >= 0) {
                ESP_LOGI(TAG, "a display connected from %s", inet_ntoa(from.sin_addr));
                session(cs);
                close(cs);
            }
        }
    }
out:
    if (udp >= 0) {
        close(udp);
    }
    if (lis >= 0) {
        close(lis);
    }
}

static void host_task(void *arg)
{
    (void)arg;
    for (;;) {
        purr_net_status_t ns;
        purr_net_status(&ns);
        if (listening() && ns.connected) {
            serve();
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void purr_rd_host_start(void)
{
    if (s_mu != NULL) {
        return;
    }
    s_mu = xSemaphoreCreateMutex();
    s_keys = xQueueCreate(32, sizeof(uint16_t));
    purr_settings_register(&s_setting);
    purr_settings_register(&s_shell_setting);
    purr_settings_register(&s_game_setting);
    if (xTaskCreateWithCaps(host_task, "rd-host", 8192, NULL, 3, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGW(TAG, "the service task did not start");
    }
}
