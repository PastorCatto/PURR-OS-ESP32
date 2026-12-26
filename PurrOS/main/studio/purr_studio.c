/* purr_studio.c - see purr_studio.h. The computer is reached at the network's gateway: under the emulator's user network that is the computer it runs on. */
#include "purr_studio.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "purr_prox.h"
#include "purr_settings.h"

#define TASK_STACK   8192
#define RETRY_MS     3000
#define KEY_HELPER   "studio.helper"            /* the paired computer's link id, in hex */
#define NEARBY_MAX   8

static const char *TAG = "studio";

static purr_st_app_t *s_app;
static SemaphoreHandle_t s_lock;
static volatile int s_conn = PURR_STUDIO_STARTING;
static int s_fd = -1, s_stream = -1;
static uint8_t s_helper[8];
static char s_helper_name[17];

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

void purr_studio_lock(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
void purr_studio_unlock(void) { xSemaphoreGive(s_lock); }
purr_st_app_t *purr_studio_app(void) { return s_app; }
int purr_studio_conn(void) { return s_conn; }

void purr_studio_computer(char name[17])
{
    snprintf(name, 17, "%s", s_helper_name);
}

/* ---------------------------------------------------------------- what the app logic asks of the platform */

static int io_seal(void *ctx, const uint8_t *pt, size_t n, uint8_t *out, size_t cap)
{
    (void)ctx;
    return s_stream >= 0 ? purr_link_stream_seal(s_stream, 0, pt, n, out, cap) : -1;
}

static int io_open(void *ctx, const uint8_t *rec, size_t n, uint8_t *pt, size_t cap)
{
    (void)ctx;
    uint8_t ch;
    return s_stream >= 0 ? purr_link_stream_open(s_stream, rec, n, &ch, pt, cap) : -1;
}

static int send_all(int fd, const uint8_t *data, size_t n)
{
    while (n > 0) {
        int sent = send(fd, data, n, 0);
        if (sent <= 0) {
            return -1;
        }
        data += sent;
        n -= (size_t)sent;
    }
    return 0;
}

static int io_send(void *ctx, const uint8_t *data, size_t n)
{
    (void)ctx;
    return s_fd >= 0 ? send_all(s_fd, data, n) : -1;
}

/* ---------------------------------------------------------------- the paired computer */

static void hex_id(const uint8_t id[8], char out[17])
{
    for (int i = 0; i < 8; i++) {
        snprintf(out + 2 * i, 3, "%02x", id[i]);
    }
}

/* The computer chosen at pairing; with none chosen yet, the only paired computer. 0 with none. */
static int find_helper(void)
{
    static purr_link_peer_t peers[NEARBY_MAX];
    int n = purr_link_paired(peers, NEARBY_MAX);
    char want[17] = "", hex[17];
    purr_settings_kv_get(KEY_HELPER, want, sizeof(want));
    int only = -1, computers = 0;
    for (int i = 0; i < n; i++) {
        hex_id(peers[i].id, hex);
        if (strcmp(hex, want) == 0) {
            memcpy(s_helper, peers[i].id, 8);
            snprintf(s_helper_name, sizeof(s_helper_name), "%s", peers[i].name);
            return 1;
        }
        if (peers[i].klass == PURR_PX_CLASS_PC || n == 1) {
            only = i;
            computers++;
        }
    }
    if (computers == 1) {
        memcpy(s_helper, peers[only].id, 8);
        snprintf(s_helper_name, sizeof(s_helper_name), "%s", peers[only].name);
        hex_id(s_helper, hex);
        purr_settings_kv_set(KEY_HELPER, hex);
        return 1;
    }
    s_helper_name[0] = '\0';
    return 0;
}

int purr_studio_pair(const uint8_t id[8])
{
    char hex[17];
    hex_id(id, hex);
    purr_settings_kv_set(KEY_HELPER, hex);
    return purr_link_pair(id);
}

/* ---------------------------------------------------------------- one connection */

static int dial(void)
{
    esp_netif_t *nif = esp_netif_get_default_netif();
    esp_netif_ip_info_t info;
    if (nif == NULL || esp_netif_get_ip_info(nif, &info) != ESP_OK || info.gw.addr == 0) {
        return -1;
    }
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        return -1;
    }
    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(PURR_ST_PORT);
    a.sin_addr.s_addr = info.gw.addr;
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* PRS1 and our HELLO1, then the helper's reply: the link proves it is the computer that was paired. */
static int handshake(int fd)
{
    uint8_t out[4 + 152], reply[144];
    memcpy(out, "PRS1", 4);
    s_stream = purr_link_stream_start(s_helper, out + 4, 152);
    if (s_stream < 0 || send_all(fd, out, sizeof(out)) != 0) {
        return -1;
    }
    size_t got = 0;
    while (got < sizeof(reply)) {
        int n = recv(fd, reply + got, sizeof(reply) - got, 0);
        if (n <= 0) {
            return -1;                          /* the helper closed: it does not have this device paired */
        }
        got += (size_t)n;
    }
    return purr_link_stream_finish(s_stream, reply, sizeof(reply));
}

static void session(void)
{
    static uint8_t buf[1460];
    while (s_conn == PURR_STUDIO_CONNECTED) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(s_fd, &r);
        struct timeval tv = {.tv_sec = 0, .tv_usec = 200000};
        int ready = select(s_fd + 1, &r, NULL, NULL, &tv);
        if (ready < 0) {
            return;
        }
        int rc = 0;
        if (ready > 0) {
            int n = recv(s_fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                return;
            }
            purr_studio_lock();
            rc = purr_st_app_feed(s_app, buf, (size_t)n, now_ms());
            purr_studio_unlock();
        } else {
            purr_studio_lock();
            rc = purr_st_app_tick(s_app, now_ms());
            purr_studio_unlock();
        }
        if (rc != 0) {
            ESP_LOGW(TAG, "the session ended: %s", ready > 0 ? "a message did not check out" : "the helper went quiet");
            return;
        }
    }
}

static void drop(void)
{
    purr_studio_lock();
    purr_st_app_dropped(s_app, NULL);
    if (s_stream >= 0) {
        purr_link_stream_close(s_stream);
        s_stream = -1;
    }
    if (s_fd >= 0) {
        close(s_fd);
        s_fd = -1;
    }
    purr_studio_unlock();
}

static void studio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!purr_link_present()) {
            s_conn = PURR_STUDIO_NO_LINK;
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (!find_helper()) {
            s_conn = PURR_STUDIO_UNPAIRED;
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (s_conn != PURR_STUDIO_NO_ANSWER) {
            s_conn = PURR_STUDIO_CONNECTING;
        }
        int fd = dial();
        if (fd >= 0) {
            purr_studio_lock();
            s_fd = fd;
            int ok = handshake(fd) == 0 && purr_st_app_connected(s_app, now_ms()) == 0;
            purr_studio_unlock();
            if (ok) {
                ESP_LOGI(TAG, "connected to %s", s_helper_name);
                s_conn = PURR_STUDIO_CONNECTED;
                session();
                ESP_LOGI(TAG, "disconnected");
            }
            drop();
        }
        s_conn = PURR_STUDIO_NO_ANSWER;
        vTaskDelay(pdMS_TO_TICKS(RETRY_MS));
    }
}

void purr_studio_start(void)
{
    if (s_lock != NULL) {
        return;
    }
    s_lock = xSemaphoreCreateMutex();
    s_app = heap_caps_calloc(1, sizeof(*s_app), MALLOC_CAP_SPIRAM);
    uint8_t *in = heap_caps_malloc(PURR_ST_MAX_IN + 1, MALLOC_CAP_SPIRAM);
    if (s_lock == NULL || s_app == NULL || in == NULL) {
        ESP_LOGE(TAG, "no memory for the Studio");
        heap_caps_free(s_app);
        heap_caps_free(in);
        s_app = NULL;
        return;
    }
    purr_st_io_t io = {io_seal, io_open, io_send, NULL};
    purr_st_app_init(s_app, &io, in, PURR_ST_MAX_IN + 1);
    if (xTaskCreate(studio_task, "studio", TASK_STACK, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "the Studio's task did not start");
    }
}
