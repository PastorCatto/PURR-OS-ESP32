/*
 * purr_catrt_net.c - the "net" catcall for apps (purr_cc_net_t): one HTTP(S) GET at a time, only with the "network" permission. The download runs on a task of
 * its own, which carries the app's permission with it (purr_netguard.c checks it again inside purr_fetch). When it ends the app gets PURR_APPEV_UI with the
 * name "net" (arg 0 it worked, 1 it did not) and copies the body with read(). Nothing is sent but the address: no body, no headers of the app's choosing.
 */
#include "purr_catrt_net.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_catrt_power.h"
#include "purr_fetch.h"
#include "purr_netguard.h"
#include "purr_perm.h"
#include "purr_runtime.h"

#define URL_MAX 200

typedef enum { NET_IDLE = 0, NET_RUNNING, NET_DONE, NET_FAILED } net_state_t;

static struct {
    net_state_t state;
    int slot;                                   /* whose job this is; -1 once that app has gone */
    char app[PURR_RT_NAME_LEN];
    char url[URL_MAX + 1];
    char why[96];
    uint8_t *body;
    size_t len;
    purr_netguard_who_t who;
} s_net;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/* The calling app's slot when the current job (or its result) is its own, else -1. */
static int mine(void)
{
    char app[PURR_RT_NAME_LEN];
    int slot = purr_catrt_caller(app, sizeof(app));
    return slot >= 0 && slot == s_net.slot && strcmp(app, s_net.app) == 0 ? slot : -1;
}

static void body_free(void)
{
    heap_caps_free(s_net.body);
    s_net.body = NULL;
    s_net.len = 0;
}

static void net_task(void *arg)
{
    (void)arg;
    uint8_t *body = NULL;
    size_t len = 0;
    purr_netguard_begin(&s_net.who);
    esp_err_t e = purr_fetch_alloc(s_net.url, &body, &len, PURR_NET_MAX);
    purr_netguard_end();
    if (e != ESP_OK) {
        snprintf(s_net.why, sizeof(s_net.why), "%s", purr_fetch_last_error());   /* before the state says it failed */
    }
    portENTER_CRITICAL(&s_mux);
    int slot = s_net.slot;
    if (slot >= 0 && e == ESP_OK) {
        s_net.body = body;
        s_net.len = len;
        s_net.state = NET_DONE;
        body = NULL;
    } else {
        s_net.state = slot >= 0 ? NET_FAILED : NET_IDLE;
    }
    portEXIT_CRITICAL(&s_mux);
    heap_caps_free(body);                       /* the app went away while it ran */
    if (slot >= 0) {
        purr_catrt_post_ui(slot, e == ESP_OK ? 0 : 1, "net");
    }
    vTaskDelete(NULL);
}

static int url_ok(const char *url)
{
    if (url == NULL || !purr_catrt_str_ok(url, URL_MAX + 1)) {
        return 0;
    }
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) {
        return 0;
    }
    size_t n = 0;
    for (; url[n] != '\0'; n++) {
        if ((unsigned char)url[n] <= 0x20 || (unsigned char)url[n] >= 0x7f || n >= URL_MAX) {
            return 0;                           /* a space or a control character would let an app write its own request lines */
        }
    }
    return 1;
}

static int cc_online(void)
{
    static const char *const keys[] = {"WIFI_STA_DEF", "ETH_DEF"};     /* Wi-Fi, or a wired board's Ethernet */
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        esp_netif_t *nif = esp_netif_get_handle_from_ifkey(keys[i]);
        esp_netif_ip_info_t ip;
        if (nif != NULL && esp_netif_get_ip_info(nif, &ip) == ESP_OK && ip.ip.addr != 0) {
            return 1;
        }
    }
    return 0;
}

static int cc_get(const char *url)
{
    char app[PURR_RT_NAME_LEN];
    int slot = purr_catrt_caller(app, sizeof(app));
    if (slot < 0 || !url_ok(url)) {
        return PURR_NET_BAD;
    }
    int g = purr_catrt_perm_gate(PURR_PERM_NETWORK);
    if (g != 0) {
        return g;                               /* PURR_NET_ASK or PURR_NET_DENIED: the same numbers */
    }
    portENTER_CRITICAL(&s_mux);
    int busy = s_net.state == NET_RUNNING;
    if (!busy) {
        s_net.state = NET_RUNNING;
    }
    portEXIT_CRITICAL(&s_mux);
    if (busy) {
        return PURR_NET_BUSY;
    }
    body_free();                                /* an unread answer */
    s_net.slot = slot;
    snprintf(s_net.app, sizeof(s_net.app), "%s", app);
    snprintf(s_net.url, sizeof(s_net.url), "%s", url);
    s_net.why[0] = '\0';
    purr_netguard_caller(&s_net.who);
    if (xTaskCreate(net_task, "app-net", 12288, NULL, 3, NULL) != pdPASS) {
        s_net.state = NET_IDLE;
        return PURR_NET_BAD;
    }
    return PURR_NET_OK;
}

static int cc_status(uint32_t *len)
{
    if (mine() < 0 || (len != NULL && !purr_catrt_ptr_ok(len, sizeof(*len), 1))) {
        return PURR_NET_BAD;
    }
    if (s_net.state == NET_RUNNING) {
        return PURR_NET_BUSY;
    }
    if (s_net.state != NET_DONE) {
        return PURR_NET_BAD;
    }
    if (len != NULL) {
        *len = (uint32_t)s_net.len;
    }
    return PURR_NET_OK;
}

static int cc_read(void *buf, uint32_t cap)
{
    if (mine() < 0 || s_net.state != NET_DONE || buf == NULL || cap < s_net.len || !purr_catrt_ptr_ok(buf, s_net.len, 1)) {
        return PURR_NET_BAD;
    }
    int n = (int)s_net.len;
    if (n > 0) {
        memcpy(buf, s_net.body, s_net.len);
    }
    body_free();
    s_net.state = NET_IDLE;
    return n;
}

static int cc_error(char *out, size_t cap)
{
    if (mine() < 0 || out == NULL || cap == 0 || !purr_catrt_ptr_ok(out, cap, 1)) {
        return PURR_NET_BAD;
    }
    snprintf(out, cap, "%s", s_net.why);
    return (int)strlen(out);
}

/* The app in this slot has gone: its answer is thrown away, now or when the download ends. */
static void release(int slot)
{
    if (s_net.slot != slot) {
        return;
    }
    portENTER_CRITICAL(&s_mux);
    int running = s_net.state == NET_RUNNING;
    s_net.slot = -1;
    portEXIT_CRITICAL(&s_mux);
    if (!running) {
        body_free();
        s_net.state = NET_IDLE;
    }
}

static const purr_cc_net_t s_cc_net = {
    .version = 1,
    .online = cc_online,
    .get = cc_get,
    .status = cc_status,
    .read = cc_read,
    .error = cc_error,
};

void purr_catrt_net_init(void)
{
    s_net.slot = -1;
    purr_catrt_set_net(&s_cc_net, release);
}
