/* pxshim.c - the PURR OS proximity link on a computer (tools/purrlink). The link manager, the pairing, the encrypted sessions and the display codecs are the very
 * files the devices run (Modules/proximity, Modules/vdisplay); this file only gives them a computer's sockets, random numbers, clock and a file to keep the keys in.
 * A computer has no ESP-NOW radio, so it meets devices over the network (UDP). purrlink.py drives it through ctypes, one call at a time (it holds a lock). */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "purr_px_link.h"
#include "uECC.h"

#define API __attribute__((visibility("default")))

static purr_pxl_t s_link;
static purr_pxl_io_t s_io;
static int s_open;
static char s_state[1024];
static uint16_t s_bind_port;                 /* 0: any free port */
static struct { uint32_t ip; uint16_t port; } s_extra[8];
static int s_nextra;
static int s_broadcast = 1;                  /* 0: "everyone" is only the addresses named on the command line */
static int s_local_only;                     /* 1: the socket is on this computer only (PURR Studio's helper) */
static struct { char ssid[33]; char pass[65]; } s_offer;          /* the network this computer offers to hand over */
static struct { char ssid[33]; char pass[65]; int new_one; } s_got;  /* the one a device handed to us */

/* ---------------------------------------------------------------- random numbers and the curve */

static void rnd(uint8_t *out, int n)
{
    int got = 0;
    while (got < n) {
        ssize_t r = getrandom(out + got, (size_t)(n - got), 0);
        if (r <= 0) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "purrlink: no random numbers\n");
            _exit(70);                        /* never carry on with a weak key */
        }
        got += (int)r;
    }
}

static int rng(uint8_t *dest, unsigned size) { rnd(dest, (int)size); return 1; }
static int e_keypair(uint8_t pub[64], uint8_t priv[32]) { return uECC_make_key(pub, priv, uECC_secp256r1()); }
static int e_shared(const uint8_t pub[64], const uint8_t priv[32], uint8_t out[32]) { return uECC_valid_public_key(pub, uECC_secp256r1()) && uECC_shared_secret(pub, priv, out, uECC_secp256r1()); }
static int e_sign(const uint8_t priv[32], const uint8_t hash[32], uint8_t sig[64]) { return uECC_sign(priv, hash, 32, sig, uECC_secp256r1()); }
static int e_verify(const uint8_t pub[64], const uint8_t hash[32], const uint8_t sig[64]) { return uECC_verify(pub, hash, 32, sig, uECC_secp256r1()); }
static const purr_px_ecc_t s_ecc = {.random = rnd, .keypair = e_keypair, .shared = e_shared, .sign = e_sign, .verify = e_verify};

/* ---------------------------------------------------------------- the clock, the network, the file */

static uint64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static int no_radio_send(const uint8_t *mac, const uint8_t *data, size_t len) { (void)mac; (void)data; (void)len; return -1; }
static int no_radio_recv(uint8_t mac[6], int8_t *rssi, uint8_t *buf, size_t cap) { (void)mac; (void)rssi; (void)buf; (void)cap; return 0; }

static int udp_open(uint16_t port)
{
    (void)port;                               /* the devices' port: we bind the one asked for on the command line instead */
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(s_bind_port);
    a.sin_addr.s_addr = htonl(s_local_only ? INADDR_LOOPBACK : INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        if (s_local_only) {                   /* the other side dials this port: no other will do */
            close(fd);
            return -1;
        }
        a.sin_port = 0;                       /* taken (another purrlink, or an emulator forward): any port does for a computer */
        if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
            close(fd);
            return -1;
        }
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return fd + 1;
}

static void to_one(int fd, uint32_t ip, uint16_t port, const uint8_t *data, size_t len)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = ip;
    (void)sendto(fd, data, len, 0, (struct sockaddr *)&a, sizeof(a));
}

static int udp_send(int handle, uint32_t ip, uint16_t port, const uint8_t *data, size_t len)
{
    if (handle <= 0) {
        return -1;
    }
    int fd = handle - 1;
    if (ip != 0xFFFFFFFFu) {
        to_one(fd, ip, port, data, len);
        return 0;
    }
    /* "everyone": each network this computer is on (255.255.255.255 alone only leaves by the default route), and the addresses named on the command line */
    struct ifaddrs *all = NULL;
    if (s_broadcast && getifaddrs(&all) == 0) {
        for (struct ifaddrs *i = all; i != NULL; i = i->ifa_next) {
            if (i->ifa_addr != NULL && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_BROADCAST) && (i->ifa_flags & IFF_UP) && i->ifa_broadaddr != NULL) {
                to_one(fd, ((struct sockaddr_in *)i->ifa_broadaddr)->sin_addr.s_addr, port, data, len);
            }
        }
        freeifaddrs(all);
    }
    for (int i = 0; i < s_nextra; i++) {
        to_one(fd, s_extra[i].ip, s_extra[i].port, data, len);
    }
    return 0;
}

static int udp_recv(int handle, uint32_t *ip, uint16_t *port, uint8_t *buf, size_t cap)
{
    if (handle <= 0) {
        return -1;
    }
    struct sockaddr_in a;
    socklen_t al = sizeof(a);
    ssize_t n = recvfrom(handle - 1, buf, cap, 0, (struct sockaddr *)&a, &al);
    if (n < 0) {
        return 0;
    }
    *ip = a.sin_addr.s_addr;
    *port = ntohs(a.sin_port);
    return (int)n;
}

static void udp_close(int handle) { if (handle > 0) close(handle - 1); }

static int store_load(uint8_t *buf, size_t cap)
{
    FILE *f = fopen(s_state, "rb");
    if (f == NULL) {
        return -1;
    }
    size_t n = fread(buf, 1, cap, f);
    int bad = ferror(f);
    fclose(f);
    return bad ? -1 : (int)n;
}

/* The computer's private key is in this file: readable by its owner only, and replaced whole (never half written). */
static int store_save(const uint8_t *data, size_t len)
{
    char tmp[1100];
    snprintf(tmp, sizeof(tmp), "%s.new", s_state);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return -1;
    }
    fchmod(fd, 0600);
    int ok = write(fd, data, len) == (ssize_t)len && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    return ok && rename(tmp, s_state) == 0 ? 0 : -1;
}

static int net_get(const char *ssid, char pass[65])
{
    if (s_offer.ssid[0] == '\0' || strcmp(ssid, s_offer.ssid) != 0) {
        return -1;
    }
    memcpy(pass, s_offer.pass, sizeof(s_offer.pass));
    return 0;
}

static int net_add(const char *ssid, const char *pass, const uint8_t peer_id[8])
{
    (void)peer_id;
    snprintf(s_got.ssid, sizeof(s_got.ssid), "%s", ssid);
    snprintf(s_got.pass, sizeof(s_got.pass), "%s", pass);
    s_got.new_one = 1;
    return 0;
}

/* ---------------------------------------------------------------- what purrlink.py calls */

API int pxs_open(const char *state_file, const char *name_prefix, int bind_port)
{
    static char prefix[16];
    if (s_open) {
        return 0;
    }
    snprintf(s_state, sizeof(s_state), "%s", state_file);
    snprintf(prefix, sizeof(prefix), "%s", name_prefix);
    s_bind_port = (uint16_t)bind_port;
    uECC_set_rng(rng);
    s_io = (purr_pxl_io_t){
        .ecc = &s_ecc, .now_us = now_us, .radio_send = no_radio_send, .radio_recv = no_radio_recv,
        .udp_open = udp_open, .udp_send = udp_send, .udp_recv = udp_recv, .udp_close = udp_close,
        .store_load = store_load, .store_save = store_save, .net_saved_get = net_get, .net_saved_add = net_add,
        .klass = PURR_PX_CLASS_PC, .caps = PURR_PX_CAP_DISPLAY, .headless = 0, .name_prefix = prefix,
    };
    if (purr_pxl_init(&s_link, &s_io) != 0) {
        return -1;
    }
    s_open = 1;
    return 0;
}

API void pxs_close(void)
{
    if (s_open) {
        purr_pxl_shutdown(&s_link);
        s_open = 0;
    }
}

/* also send "everyone" frames to this address (a device a broadcast cannot reach: an emulator behind a port forward, another subnet) */
API int pxs_add_address(const char *ip, int port)
{
    struct in_addr a;
    if (s_nextra >= 8 || inet_pton(AF_INET, ip, &a) != 1 || port <= 0 || port > 65535) {
        return -1;
    }
    s_extra[s_nextra].ip = a.s_addr;
    s_extra[s_nextra].port = (uint16_t)port;
    s_nextra++;
    return 0;
}

API void pxs_broadcast(int on) { s_broadcast = on; }
/* before pxs_open */
API void pxs_local_only(int on) { s_local_only = on; }
API int pxs_has_udp(void) { return s_open && s_link.udp > 0; }

#define H (&s_link)
#define OPS purr_pxl_ops

API void pxs_tick(void) { OPS.tick(H, (uint32_t)(now_us() / 1000u)); }
/* the server side of a secure stream: a handle, < 0 for a device that is not paired */
API int pxs_stream_accept(const uint8_t *hello1, size_t n, uint8_t *hello2, size_t cap, uint8_t peer_id[8])
{
    return s_open ? purr_pxl_stream_accept(&s_link, hello1, n, hello2, cap, peer_id) : -1;
}
API int pxs_self(uint8_t id[8], char name[17]) { return OPS.self(H, id, name); }
API int pxs_nearby(purr_link_peer_t *out, int max) { return OPS.nearby(H, out, max); }
API int pxs_paired(purr_link_peer_t *out, int max) { return OPS.paired(H, out, max); }
API int pxs_pair(const uint8_t id[8]) { return OPS.pair(H, id); }
API int pxs_prompt(purr_link_prompt_t *p) { return OPS.prompt(H, p); }
API int pxs_answer(int yes) { return OPS.answer(H, yes); }
/* where a pairing is (PURR_PX_PAIR_*, 0 when none is going on): a prompt goes away both when it is finished and while the other side is still deciding */
API int pxs_pairing(void) { return (int)s_link.pair.state; }
API int pxs_forget(const uint8_t id[8]) { return OPS.forget(H, id); }
API int pxs_option(int opt, int value) { return OPS.option(H, opt, value); }
API int pxs_connect(const uint8_t id[8]) { return OPS.connect(H, id); }
API int pxs_send(const uint8_t id[8], int channel, const uint8_t *data, size_t len) { return OPS.send(H, id, (uint8_t)channel, data, len); }
API int pxs_recv(const uint8_t id[8], uint8_t *channel, uint8_t *buf, size_t cap) { return OPS.recv(H, id, channel, buf, cap); }

API int pxs_share_wifi(const uint8_t id[8], const char *ssid, const char *pass)
{
    snprintf(s_offer.ssid, sizeof(s_offer.ssid), "%s", ssid);
    snprintf(s_offer.pass, sizeof(s_offer.pass), "%s", pass);
    int r = OPS.share_wifi(H, id, ssid);
    memset(&s_offer, 0, sizeof(s_offer));
    return r;
}

/* 1 and the network, once, when a device handed one to this computer */
API int pxs_got_wifi(char ssid[33], char pass[65])
{
    if (!s_got.new_one) {
        return 0;
    }
    memcpy(ssid, s_got.ssid, sizeof(s_got.ssid));
    memcpy(pass, s_got.pass, sizeof(s_got.pass));
    memset(&s_got, 0, sizeof(s_got));
    return 1;
}

API int pxs_stream_start(const uint8_t id[8], uint8_t *hello1, size_t cap) { return purr_pxl_stream_start(H, id, hello1, cap); }
API int pxs_stream_finish(int s, const uint8_t *hello2, size_t n) { return purr_pxl_stream_finish(H, s, hello2, n); }
API int pxs_stream_seal(int s, int ch, const uint8_t *pt, size_t n, uint8_t *out, size_t cap) { return purr_pxl_stream_seal(H, s, (uint8_t)ch, pt, n, out, cap); }
API int pxs_stream_open(int s, const uint8_t *rec, size_t n, uint8_t *ch, uint8_t *pt, size_t cap) { return purr_pxl_stream_open(H, s, rec, n, ch, pt, cap); }
API void pxs_stream_close(int s) { purr_pxl_stream_close(H, s); }

API int pxs_sizeof_peer(void) { return (int)sizeof(purr_link_peer_t); }
API int pxs_sizeof_prompt(void) { return (int)sizeof(purr_link_prompt_t); }
