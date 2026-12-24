/* purr_catrt_link.c - see purr_catrt_link.h. A thin layer over purr_link_* (purr_link.c) that adds the permission gate and turns the driver's peer record into the catcall's. */
#include "purr_catrt_link.h"

#include <string.h>

#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_catrt_power.h"
#include "purr_driver_class.h"
#include "purr_link.h"
#include "purr_perm.h"

static int gate(void)
{
    char app[32];
    if (purr_catrt_caller(app, sizeof(app)) < 0) {
        return PURR_LINK_BAD;
    }
    int g = purr_catrt_perm_gate(PURR_PERM_LINK);
    if (g != 0) {
        return g == -3 ? PURR_LINK_ASK : PURR_LINK_DENIED;
    }
    return purr_link_present() ? 0 : PURR_LINK_NONE;
}

/* A peer reached over the network (and one we have not heard: nothing but the network could reach it) also needs the "network" permission: the link has
 * both roads, and the permission is about the network one, not about which catcall the bytes came through. */
static int find_peer(const uint8_t id[8], purr_link_peer_t *out)
{
    purr_link_peer_t tmp[16];
    for (int pass = 0; pass < 2; pass++) {
        int n = pass == 0 ? purr_link_paired(tmp, 16) : purr_link_nearby(tmp, 16);
        for (int i = 0; i < n && i < 16; i++) {
            if (memcmp(tmp[i].id, id, 8) == 0) {
                *out = tmp[i];
                return 0;
            }
        }
    }
    return -1;
}

static int gate_peer(const uint8_t id[8])
{
    if (id == NULL || !purr_catrt_ptr_ok(id, 8, 0)) {
        return PURR_LINK_BAD;
    }
    int g = gate();
    if (g != 0) {
        return g;
    }
    purr_link_peer_t p;
    if (find_peer(id, &p) == 0 && p.via == PURR_LINK_VIA_RADIO) {
        return 0;
    }
    g = purr_catrt_perm_gate(PURR_PERM_NETWORK);
    if (g != 0) {
        return g == -3 ? PURR_LINK_ASK : PURR_LINK_DENIED;
    }
    return 0;
}

static void copy_peer(purr_cc_link_peer_t *o, const purr_link_peer_t *p)
{
    memcpy(o->id, p->id, 8);
    memcpy(o->name, p->name, sizeof(o->name));
    o->roles = p->roles;
    o->klass = p->klass;
    o->rssi = p->rssi;
    o->paired = p->paired;
    o->close = p->close;
    o->online = p->online;
    o->session = p->session;
    o->via = p->via;
    o->ip = p->ip;
}

static int cc_present(void) { return purr_link_present(); }

static int cc_self(uint8_t id[8], char name[17])
{
    if (id == NULL || name == NULL || !purr_catrt_ptr_ok(id, 8, 1) || !purr_catrt_ptr_ok(name, 17, 1)) {
        return PURR_LINK_BAD;
    }
    int g = gate();
    return g != 0 ? g : (purr_link_self(id, name) < 0 ? PURR_LINK_BAD : 0);
}

static int list(int paired, purr_cc_link_peer_t *out, int max)
{
    int g = gate();
    if (g != 0) {
        return g;
    }
    if (out == NULL || max <= 0 || max > 16 || !purr_catrt_ptr_ok(out, (size_t)max * sizeof(*out), 1)) {
        return PURR_LINK_BAD;
    }
    purr_link_peer_t tmp[16];
    int n = paired ? purr_link_paired(tmp, max) : purr_link_nearby(tmp, max);
    if (n < 0) {
        return n;
    }
    int may = purr_catrt_perm_possible(PURR_PERM_NETWORK), has = purr_catrt_perm_granted(PURR_PERM_NETWORK), k = 0;
    for (int i = 0; i < n && i < max; i++) {
        if (tmp[i].via == PURR_LINK_VIA_UDP && !may) {
            continue;                                           /* what is on the network is not for an app that can never have it */
        }
        copy_peer(&out[k], &tmp[i]);
        if (!has) {
            out[k].ip = 0;
        }
        k++;
    }
    return k;
}

static int cc_nearby(purr_cc_link_peer_t *out, int max) { return list(0, out, max); }
static int cc_paired(purr_cc_link_peer_t *out, int max) { return list(1, out, max); }

static int cc_pair(const uint8_t id[8])
{
    int g = gate_peer(id);
    return g != 0 ? g : (purr_link_pair(id) < 0 ? PURR_LINK_BAD : 0);
}

static int cc_forget(const uint8_t id[8])
{
    if (id == NULL || !purr_catrt_ptr_ok(id, 8, 0)) {
        return PURR_LINK_BAD;
    }
    int g = gate();
    return g != 0 ? g : purr_link_forget(id);
}

static int cc_connect(const uint8_t id[8])
{
    int g = gate_peer(id);
    return g != 0 ? g : (purr_link_connect(id) < 0 ? PURR_LINK_BAD : 0);
}

static int cc_send(const uint8_t id[8], int channel, const uint8_t *data, size_t len)
{
    if (id == NULL || !purr_catrt_ptr_ok(id, 8, 0) || (len > 0 && (data == NULL || !purr_catrt_ptr_ok(data, len, 0)))) {
        return -1;
    }
    int g = gate_peer(id);
    if (g != 0) {
        return g;
    }
    if (data == NULL || len == 0 || len > 1024 || channel <= PURR_CC_LINK_CH_CONTROL || channel > 7) {    /* channel 0 is the system's: a Wi-Fi network offered there is saved and trusted over there */
        return PURR_LINK_BAD;
    }
    return purr_link_send(id, (uint8_t)channel, data, len) < 0 ? PURR_LINK_BAD : 0;
}

static int cc_recv(const uint8_t id[8], int *channel, uint8_t *buf, size_t cap)
{
    if (id == NULL || !purr_catrt_ptr_ok(id, 8, 0) || (channel != NULL && !purr_catrt_ptr_ok(channel, sizeof(*channel), 1)) || (buf != NULL && !purr_catrt_ptr_ok(buf, cap, 1))) {
        return -1;
    }
    int g = gate_peer(id);
    if (g != 0) {
        return g;
    }
    uint8_t ch = 0;
    int n = purr_link_recv(id, &ch, buf, cap);
    if (channel != NULL) {
        *channel = ch;
    }
    return n;
}

static int cc_option(int opt, int value)
{
    int g = gate();
    if (g != 0) {
        return g;
    }
    if (opt != PURR_CC_LINK_OPT_PAIR_WINDOW) {
        return PURR_LINK_BAD;                                   /* the other options stay with the system */
    }
    return purr_link_option(opt, value);
}

static const purr_cc_link_t s_cc = {
    .version = 1, .present = cc_present, .self = cc_self, .nearby = cc_nearby, .paired = cc_paired, .pair = cc_pair, .forget = cc_forget,
    .connect = cc_connect, .send = cc_send, .recv = cc_recv, .option = cc_option,
};

void purr_catrt_link_init(void)
{
    purr_catrt_set_link(&s_cc);
}
