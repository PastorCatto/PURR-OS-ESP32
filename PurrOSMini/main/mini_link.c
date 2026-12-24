/* mini_link.c - see mini_link.h. */
#include "mini_link.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs.h"

#include "mini_apps.h"
#include "mini_board.h"
#include "mini_gfx.h"
#include "mini_lcd.h"
#include "mini_touch.h"
#include "mini_ui.h"
#include "mini_px.h"
#include "purr_rdisp.h"
#include "purr_rdclient.h"
#include "purr_rdterm.h"
#include "purr_px_pair.h"

static const char *TAG = "mini-link";
#define MAX_PX 4096
#define RX_CAP 16384
#define DEC_CAP (MAX_PX * 2)
#define CORNER_MS 3000

static uint16_t s_seq;

/* ---------------------------------------------------------------- the host */

typedef struct {
    uint8_t id[8];
    struct in_addr addr;
    char name[20];
} host_t;

static bool corner_held(int64_t *since, const mini_touch_t *t)
{
    if (t->down && t->x >= MINI_W - 44 && t->y < 44) {
        if (*since == 0) {
            *since = esp_timer_get_time();
        }
        return (esp_timer_get_time() - *since) / 1000 >= CORNER_MS;
    }
    *since = 0;
    return false;
}

static void host_from(host_t *h, const purr_link_peer_t *p)
{
    memcpy(h->id, p->id, 8);
    h->addr.s_addr = p->ip;
    snprintf(h->name, sizeof(h->name), "%.19s", p->name);
}

bool mini_link_have_last(void)
{
    return mini_px_have_paired();
}

/* ---------------------------------------------------------------- the session */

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

/* Everything after the handshake is sealed by the link, one record per message: a 16-bit length and then the record (the host does the same). */
#define REC_CAP 8400
static int s_stream;
static uint8_t *s_rec, *s_pt, *s_txb;

static int tx_msg(int s, const uint8_t *m, int n)
{
    int rl = mini_px_stream_seal(s_stream, m, (size_t)n, s_txb + 2, 2 + 8 + 128 + 26 + 64 - 2);
    if (rl <= 0) {
        return -1;
    }
    s_txb[0] = (uint8_t)(rl & 0xFF);
    s_txb[1] = (uint8_t)(rl >> 8);
    return send_all(s, s_txb, 2 + rl);
}

static int rx_msg(int s, purr_rd_hdr_t *h, uint8_t *body, int cap)
{
    uint8_t lb[2];
    if (recv_exact(s, lb, 2) != 0) {
        return -1;
    }
    int rl = lb[0] | (lb[1] << 8);
    if (rl < 26 || rl > REC_CAP || recv_exact(s, s_rec, rl) != 0) {
        return -1;
    }
    int pl = mini_px_stream_open(s_stream, s_rec, (size_t)rl, s_pt, REC_CAP);
    if (pl < PURR_RD_HDR_LEN || purr_rd_hdr_get(s_pt, pl, h) < 0 || (int)h->len > cap || PURR_RD_HDR_LEN + (int)h->len != pl) {
        return -1;
    }
    memcpy(body, s_pt + PURR_RD_HDR_LEN, h->len);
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

static int send_input(int s, int kind, int x, int y)
{
    uint8_t b[PURR_RD_INPUT_LEN];
    purr_rd_input_t m = {(uint8_t)kind, 0, (uint16_t)x, (uint16_t)y};
    purr_rd_input_put(&m, b, sizeof(b));
    return send_msg(s, PURR_RD_T_INPUT, b, sizeof(b));
}

typedef struct {
    void (*run)(mini_shell_io_t *io, void *ctx);
    void *ctx;
} shell_req_t;

static int shell_login(mini_shell_io_t *io, const char *user, const char *pass, char *msg, int cap)
{
    uint8_t b[PURR_RDT_MAX_NAME + 80], rx[256];
    int n = purr_rdt_login_put(user, pass, b, sizeof(b));
    purr_rd_hdr_t h;
    snprintf(msg, (size_t)cap, "no answer");
    if (n < 0 || send_msg(io->sock, PURR_RD_T_SHELL, b, n) != 0) {
        return -1;
    }
    memset(b, 0, sizeof(b));
    for (int i = 0; i < 8; i++) {
        if (rx_msg(io->sock, &h, rx, sizeof(rx)) != 0) {
            return -1;
        }
        int ok = 0;
        if (h.type == PURR_RD_T_SHELL && purr_rdt_result_get(rx, (int)h.len, &ok, msg, cap) == 0) {
            return ok ? 0 : -1;
        }
    }
    return -1;
}

static int shell_line(mini_shell_io_t *io, const char *line, void (*out)(void *ctx, const char *text), void *ctx)
{
    uint8_t b[PURR_RDT_MAX_TEXT + 1], rx[256];
    int n = purr_rdt_text_put(PURR_RDT_LINE, line, b, sizeof(b));
    purr_rd_hdr_t h;
    if (n < 0 || n > 128 || send_msg(io->sock, PURR_RD_T_SHELL, b, n) != 0) {      /* send_msg carries up to 128 bytes */
        return -1;
    }
    for (;;) {                                                   /* the receive timeout (4 s) ends a host that went quiet: a command that takes longer than that is cut off here */
        if (rx_msg(io->sock, &h, rx, sizeof(rx)) != 0) {
            return -1;
        }
        if (h.type != PURR_RD_T_SHELL || h.len < 1) {
            continue;
        }
        char text[PURR_RDT_MAX_TEXT + 1];
        int rc = 0;
        if (rx[0] == PURR_RDT_OUT && purr_rdt_text_get(PURR_RDT_OUT, rx, (int)h.len, text, sizeof(text)) == 0) {
            out(ctx, text);
        } else if (rx[0] == PURR_RDT_DONE && purr_rdt_done_get(rx, (int)h.len, &rc) == 0) {
            return rc;
        } else if (rx[0] == PURR_RDT_RESULT) {
            return -1;                                           /* "not signed in": the host dropped the sign-in */
        }
    }
}

static int s_mode = PURR_RD_MODE_MIRROR;

void mini_link_display_mode(int mode)
{
    s_mode = mode;
}

static int session(const host_t *host, int *ran, const shell_req_t *shell)
{
    int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) {
        return MINI_LINK_LOST;
    }
    struct timeval tv = {.tv_sec = 4, .tv_usec = 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int nodelay = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(PURR_RD_TCP_PORT), .sin_addr = host->addr};
    int fl = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, fl | O_NONBLOCK);                          /* a host that is gone must not hold the screen for the many seconds a plain connect can take */
    int cr = connect(s, (struct sockaddr *)&to, sizeof(to));
    if (cr != 0 && errno == EINPROGRESS) {
        fd_set ws;
        FD_ZERO(&ws);
        FD_SET(s, &ws);
        struct timeval ct = {.tv_sec = 2, .tv_usec = 0};
        int err = 1;
        if (select(s + 1, NULL, &ws, NULL, &ct) > 0) {
            socklen_t el = sizeof(err);
            getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el);
        }
        cr = err;
    }
    if (cr != 0) {
        close(s);
        return MINI_LINK_LOST;
    }
    fcntl(s, F_SETFL, fl);
    uint8_t *rx = malloc(RX_CAP), *dec = malloc(DEC_CAP);
    s_rec = malloc(REC_CAP);
    s_pt = malloc(REC_CAP);
    s_txb = malloc(2 + 8 + 128 + 26 + 64);
    s_stream = 0;
    int result = MINI_LINK_LOST;
    if (rx == NULL || dec == NULL || s_rec == NULL || s_pt == NULL || s_txb == NULL) {
        goto done;
    }
    {   /* the handshake: "PRS1" and our hello, the host's hello back; it is signed by the keys we paired with */
        uint8_t hi[4 + 152], ho[144];
        memcpy(hi, "PRS1", 4);
        s_stream = mini_px_stream_start(host->id, hi + 4);
        if (s_stream < 1 || send_all(s, hi, sizeof(hi)) != 0 || recv_exact(s, ho, sizeof(ho)) != 0 || mini_px_stream_finish(s_stream, ho) != 0) {
            ESP_LOGW(TAG, "the host did not prove it is the paired one: the pairing is dropped, pair again");
            mini_px_forget(host->id);                            /* a half pairing (the host never saved its side) must not leave this Mini stuck */
            goto done;
        }
    }
    s_seq = 0;
    purr_rd_hello_t hello;
    memset(&hello, 0, sizeof(hello));
    hello.major = PURR_RD_MAJOR;
    hello.minor = PURR_RD_MINOR;
    hello.width = MINI_W;
    hello.height = MINI_H;
    hello.formats = 1 << PURR_RD_FMT_RGB565;
    hello.codecs = PURR_RD_CODEC_BIT(PURR_RD_CODEC_RAW) | PURR_RD_CODEC_BIT(PURR_RD_CODEC_RLE16) | PURR_RD_CODEC_BIT(PURR_RD_CODEC_LZ4);
    hello.caps = shell != NULL ? PURR_RD_CAP_SHELLONLY : (PURR_RD_CAP_FILL | PURR_RD_CAP_TOUCH);
    hello.max_px = MAX_PX;
    hello.rx_buf = RX_CAP;
    strlcpy(hello.board, "cyd_24c", sizeof(hello.board));
    uint8_t hb[PURR_RD_HELLO_LEN];
    purr_rd_hello_put(&hello, hb, sizeof(hb));
    uint8_t big[PURR_RD_HDR_LEN + PURR_RD_HELLO_LEN + 1];
    int mode = shell != NULL ? PURR_RD_MODE_MIRROR : s_mode;
    int hlen = PURR_RD_HELLO_LEN + (mode != PURR_RD_MODE_MIRROR ? 1 : 0);      /* the mode byte: a mirror says nothing, as before */
    purr_rd_hdr_t hh = {PURR_RD_T_HELLO, 0, s_seq++, (uint32_t)hlen};
    purr_rd_hdr_put(&hh, big, sizeof(big));
    memcpy(big + PURR_RD_HDR_LEN, hb, sizeof(hb));
    big[PURR_RD_HDR_LEN + PURR_RD_HELLO_LEN] = (uint8_t)mode;
    if (tx_msg(s, big, PURR_RD_HDR_LEN + hlen) != 0) {
        goto done;
    }
    purr_rd_hdr_t h;
    if (rx_msg(s, &h, rx, RX_CAP) != 0 || h.type != PURR_RD_T_WELCOME || h.len < PURR_RD_WELCOME_LEN) {
        goto done;
    }
    purr_rd_welcome_t wel;
    purr_rd_welcome_get(rx, (int)h.len, &wel);
    if (wel.width != MINI_W || wel.height != MINI_H) {
        mini_ui_status("Remote display", "Wrong screen size", "the host draws a different size");
        vTaskDelay(pdMS_TO_TICKS(3000));
        goto done;
    }
    if (shell == NULL && wel.reserved != mode) {                 /* a host from before the second screen would show its own instead */
        mini_ui_status("Remote display", "The host cannot do that yet", "update PURR OS on it");
        vTaskDelay(pdMS_TO_TICKS(3000));
        goto done;
    }
    ESP_LOGI(TAG, "secure session %08x with %s", (unsigned)wel.session, host->name);
    *ran = 1;
    if (shell != NULL) {
        mini_shell_io_t io = {shell_login, shell_line, s};
        shell->run(&io, shell->ctx);
        send_msg(s, PURR_RD_T_SHELL, (const uint8_t[]){PURR_RDT_CLOSE}, 1);
        goto done;
    }
    mini_lcd_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    mini_touch_t t, last = {0};
    int64_t corner = 0;
    for (;;) {
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(s, &rs);
        struct timeval wait = {.tv_sec = 0, .tv_usec = 12000};
        int r = select(s + 1, &rs, NULL, NULL, &wait);
        mini_touch_read(&t);
        if (corner_held(&corner, &t)) {
            result = MINI_LINK_MENU;
            send_msg(s, PURR_RD_T_BYE, (const uint8_t[]){0}, 1);
            goto done;
        }
        if (t.down != last.down || (t.down && (t.x != last.x || t.y != last.y))) {
            int kind = !last.down && t.down ? PURR_RD_IN_TOUCH_DOWN : (t.down ? PURR_RD_IN_TOUCH_MOVE : PURR_RD_IN_TOUCH_UP);
            if (send_input(s, kind, t.down ? t.x : last.x, t.down ? t.y : last.y) != 0) {
                goto done;
            }
            last = t;
        }
        if (r < 0) {
            goto done;
        }
        if (r == 0) {
            continue;
        }
        if (rx_msg(s, &h, rx, RX_CAP) != 0) {
            goto done;
        }
        switch (h.type) {
        case PURR_RD_T_RECT: {
            purr_rd_rect_msg_t rm;
            if (purr_rd_rect_get(rx, (int)h.len, &rm) < 0 || rm.fmt != PURR_RD_FMT_RGB565) {
                break;
            }
            int w = rm.r.w, hgt = rm.r.h, n = w * hgt * 2;
            if (w <= 0 || hgt <= 0 || w * hgt > MAX_PX || rm.r.x + w > MINI_W || rm.r.y + hgt > MINI_H) {
                break;                                           /* a rectangle that does not fit is dropped, never half drawn */
            }
            if (purr_rd_decode(rm.codec, rx + PURR_RD_RECT_HEAD, (int)h.len - PURR_RD_RECT_HEAD, dec, n) == 0) {
                mini_lcd_write_le(rm.r.x, rm.r.y, w, hgt, dec);
            }
            break;
        }
        case PURR_RD_T_FILL: {
            purr_rd_fill_t fm;
            if (purr_rd_fill_get(rx, (int)h.len, &fm) >= 0) {
                mini_lcd_fill(fm.r.x, fm.r.y, fm.r.w, fm.r.h, fm.colour);
            }
            break;
        }
        case PURR_RD_T_PRESENT:
            if (h.len >= 4 && send_msg(s, PURR_RD_T_ACK, rx, 4) != 0) {
                goto done;
            }
            break;
        case PURR_RD_T_PING:
            if (h.len >= 4 && send_msg(s, PURR_RD_T_PONG, rx, 4) != 0) {
                goto done;
            }
            break;
        case PURR_RD_T_BYE:
        case PURR_RD_T_ERROR:
            goto done;
        default:
            break;                                               /* a message this version does not know: its payload is already read */
        }
    }
done:
    if (s_stream > 0) {
        mini_px_stream_close(s_stream);
        s_stream = 0;
    }
    free(rx);
    free(dec);
    free(s_rec);
    free(s_pt);
    free(s_txb);
    s_rec = s_pt = s_txb = NULL;
    close(s);
    return result;
}

/* Waits for a paired host to be in range and runs the session. timeout_ms 0 waits until Cancel. */
static int attempt(int timeout_ms, const char *line1, const char *line2)
{
    mini_ui_search(line1, line2);
    int64_t deadline = timeout_ms > 0 ? esp_timer_get_time() + (int64_t)timeout_ms * 1000 : 0;
    if (!mini_px_have_paired()) {
        return MINI_LINK_NOHOST;
    }
    for (;;) {
        purr_link_peer_t p;
        if (mini_px_paired_host(&p) && p.ip != 0) {
            host_t host;
            host_from(&host, &p);
            int ran = 0;
            int r = session(&host, &ran, NULL);
            if (ran) {
                return r;
            }
        }
        int x, y;
        if (mini_ui_tap(&x, &y, 400) && mini_ui_cancel_hit(x, y)) {
            return MINI_LINK_NOHOST;
        }
        if (deadline != 0 && esp_timer_get_time() > deadline) {
            return MINI_LINK_NOHOST;
        }
    }
}

int mini_link_shell(void (*run)(mini_shell_io_t *io, void *ctx), void *ctx)
{
    purr_link_peer_t p;
    if (!mini_px_have_paired() || !mini_px_paired_host(&p) || p.ip == 0) {
        return -1;
    }
    host_t host;
    host_from(&host, &p);
    shell_req_t req = {run, ctx};
    int ran = 0;
    session(&host, &ran, &req);
    return ran ? 0 : -1;
}

/* ---------------------------------------------------------------- the shell of a node, over the radio link's session */

static uint8_t s_node_id[8];

static int node_wait(uint8_t *buf, int cap, int ms)
{
    int64_t t0 = esp_timer_get_time();
    while ((esp_timer_get_time() - t0) / 1000 < ms) {
        uint8_t ch;
        int n = mini_px_recv(s_node_id, &ch, buf, (size_t)cap);
        if (n > 0 && ch == PURR_PX_CH_TERMINAL) {
            return n;
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    return -1;
}

static int node_login(mini_shell_io_t *io, const char *user, const char *pass, char *msg, int cap)
{
    (void)io;
    uint8_t b[PURR_RDT_MAX_NAME + 80], rx[PURR_RDT_MAX_TEXT + 8];
    snprintf(msg, (size_t)cap, "no answer");
    int n = purr_rdt_login_put(user, pass, b, sizeof(b));
    if (n < 0 || mini_px_send(s_node_id, PURR_PX_CH_TERMINAL, b, (size_t)n) != 0) {
        return -1;
    }
    memset(b, 0, sizeof(b));
    int len = node_wait(rx, sizeof(rx), 8000);
    int ok = 0;
    if (len > 0 && purr_rdt_result_get(rx, len, &ok, msg, cap) == 0) {
        return ok ? 0 : -1;
    }
    return -1;
}

static int node_line(mini_shell_io_t *io, const char *line, void (*out)(void *ctx, const char *text), void *ctx)
{
    (void)io;
    uint8_t b[PURR_RDT_MAX_TEXT + 2], rx[PURR_RDT_MAX_TEXT + 8];
    int n = purr_rdt_text_put(PURR_RDT_LINE, line, b, sizeof(b));
    if (n < 0 || mini_px_send(s_node_id, PURR_PX_CH_TERMINAL, b, (size_t)n) != 0) {
        return -1;
    }
    for (;;) {                                                    /* each piece resets the wait; a node that goes quiet for 20 s is given up */
        int len = node_wait(rx, sizeof(rx), 20000);
        if (len < 1) {
            return -1;
        }
        char text[PURR_RDT_MAX_TEXT + 1];
        int rc = 0;
        if (rx[0] == PURR_RDT_OUT && purr_rdt_text_get(PURR_RDT_OUT, rx, len, text, sizeof(text)) == 0) {
            out(ctx, text);
        } else if (rx[0] == PURR_RDT_DONE && purr_rdt_done_get(rx, len, &rc) == 0) {
            return rc;
        } else if (rx[0] == PURR_RDT_RESULT) {
            return -1;                                            /* "not signed in" */
        }
    }
}

/* The link of a shell session, as purr_rdclient.h's table: the client of purr_rdview.h runs on it. For the TCP stream the receive looks first (so "nothing waiting" costs no wait); for a node it is
 * the radio session's terminal channel. */
static uint32_t rdc_now(void *c) { (void)c; return (uint32_t)(esp_timer_get_time() / 1000); }
static void rdc_sleep(void *c, uint32_t ms) { (void)c; vTaskDelay(pdMS_TO_TICKS(ms)); }
static int rdc_send(void *c, const uint8_t id[8], uint8_t ch, const uint8_t *d, size_t n)
{
    const mini_shell_io_t *io = c;
    (void)id;
    return io->sock >= 0 ? send_msg(io->sock, PURR_RD_T_SHELL, d, (int)n) : mini_px_send(s_node_id, ch, d, n);
}
static int rdc_recv(void *c, const uint8_t id[8], uint8_t *ch, uint8_t *b, size_t cap)
{
    const mini_shell_io_t *io = c;
    (void)id;
    if (io->sock < 0) {
        return mini_px_recv(s_node_id, ch, b, cap);
    }
    uint8_t peek;
    if (recv(io->sock, &peek, 1, MSG_PEEK | MSG_DONTWAIT) <= 0) {
        return 0;
    }
    purr_rd_hdr_t h;
    uint8_t body[256];
    if (rx_msg(io->sock, &h, body, sizeof(body)) != 0 || h.type != PURR_RD_T_SHELL || h.len < 1 || h.len > cap) {
        return 0;
    }
    memcpy(b, body, h.len);
    *ch = PURR_PX_CH_TERMINAL;
    return (int)h.len;
}
static const purr_rdc_link_t s_rdc_link = {rdc_now, rdc_sleep, rdc_send, rdc_recv};

void mini_link_rdc_init(mini_shell_io_t *io, purr_rdc_t *r)
{
    memset(r, 0, sizeof(*r));
    r->link = &s_rdc_link;
    r->ctx = io;
    memcpy(r->peer, s_node_id, 8);
}

int mini_link_node_shell(const uint8_t id[8], void (*run)(mini_shell_io_t *io, void *ctx), void *ctx)
{
    memcpy(s_node_id, id, 8);
    mini_px_connect(id);
    int64_t t0 = esp_timer_get_time();
    while (!mini_px_session_up(id) && (esp_timer_get_time() - t0) / 1000 < 8000) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (!mini_px_session_up(id)) {
        return -1;
    }
    mini_shell_io_t io = {node_login, node_line, -1};
    run(&io, ctx);
    uint8_t c = PURR_RDT_CLOSE;
    mini_px_send(id, PURR_PX_CH_TERMINAL, &c, 1);
    return 0;
}

int mini_link_reconnect(int timeout_ms)
{
    return attempt(timeout_ms, "Connecting", "to your paired host");
}

/* The pairing flow: hosts in range, tap one; a new one is paired with six digits both people check, then connected. */
static int pair_with(const purr_link_peer_t *p)
{
    if (mini_px_pair(p->id) != 0) {
        return 0;
    }
    mini_ui_status("Pair", "Waiting for the host", "open Settings > Network > Pair a new device");
    int64_t t0 = esp_timer_get_time();
    bool answered = false;
    while ((esp_timer_get_time() - t0) / 1000 < 30000) {
        purr_link_prompt_t pr;
        if (!answered && mini_px_prompt(&pr) == 1 && pr.code >= 0) {
            int a = mini_ui_code(pr.name, pr.code, 500);
            if (a >= 0) {
                mini_px_answer(a);
                answered = true;
                if (!a) {
                    return 0;
                }
                mini_ui_status("Pair", "Checking", "the host is confirming too");
            }
        }
        if (mini_px_is_paired(p->id)) {
            return 1;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    mini_ui_status("Pair", "No answer", "on the host: Settings > Network > Pair a new device, then try again");
    vTaskDelay(pdMS_TO_TICKS(3500));
    return 0;
}

int mini_link_search(void)
{
    mini_px_open_window(120);                               /* while the host list is up, another device may start a pairing with this one */
    for (;;) {
        purr_link_peer_t hosts[7];
        int n = mini_px_hosts(hosts, 7);
        char names[7][20];
        unsigned char paired[7];
        for (int i = 0; i < n; i++) {
            snprintf(names[i], sizeof(names[i]), "%.19s", hosts[i].name);
            paired[i] = hosts[i].paired;
        }
        int pick = mini_ui_hosts("Virtual display", names, paired, n, 1200);
        if (pick == -1) {
            return MINI_LINK_NOHOST;
        }
        if (pick < 0) {
            continue;
        }
        if (!hosts[pick].paired && !pair_with(&hosts[pick])) {
            continue;
        }
        host_t host;
        host_from(&host, &hosts[pick]);
        if (host.addr.s_addr == 0) {
            mini_ui_status("Virtual display", "Not on this network", "the host must be on the same Wi-Fi");
            vTaskDelay(pdMS_TO_TICKS(2500));
            continue;
        }
        int ran = 0;
        int r = session(&host, &ran, NULL);
        if (ran) {
            return r;
        }
    }
}

bool mini_link_pair(const purr_link_peer_t *p)
{
    return pair_with(p) != 0;
}

int mini_link_pair_interrupt(void)
{
    purr_link_prompt_t pr;
    if (mini_px_prompt(&pr) != 1 || pr.code < 0) {
        return 0;
    }
    uint8_t id[8];
    char name[20];
    memcpy(id, pr.id, 8);
    snprintf(name, sizeof(name), "%.19s", pr.name);
    for (;;) {
        if (mini_px_prompt(&pr) != 1) {
            break;                                           /* the other end said no, or it timed out */
        }
        int a = mini_ui_code(name, pr.code, 400);
        if (a >= 0) {
            mini_px_answer(a);
            if (a) {
                mini_ui_status("Pair", "Checking", "the other device is confirming too");
                for (int i = 0; i < 80 && !mini_px_is_paired(id); i++) {
                    vTaskDelay(pdMS_TO_TICKS(100));
                }
                if (mini_px_is_paired(id)) {
                    mini_ui_status("Pair", "Paired", name);
                } else {
                    mini_ui_status("Pair", "Not paired", "the other device did not confirm");
                }
                vTaskDelay(pdMS_TO_TICKS(1500));
            }
            break;
        }
    }
    return 1;
}
