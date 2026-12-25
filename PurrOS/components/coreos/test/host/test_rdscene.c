/* The secondary GPU records (Modules/vdisplay/purr_rdscene.c): the node record there and back, what a decoder refuses (random bytes among it), and the host's memory of what the client has:
 * only changes are sent, what is gone is dropped, and what there was no room for goes on a later walk. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "testkit.h"
#include "purr_rdscene.h"

static uint8_t got_type[1024];
static uint16_t got_id[1024];
static int got, room = 1 << 20;

static int emit(void *ctx, uint8_t type, const uint8_t *p, int len)
{
    (void)ctx;
    if (room <= 0 || got >= 1024) {
        return -1;
    }
    room--;
    CHECK(type == PURR_RD_T_NODE ? len >= PURR_SCENE_NODE_FIXED : len == 2);
    got_type[got] = type;
    got_id[got] = (uint16_t)(p[0] | (p[1] << 8));
    got++;
    return 0;
}

static purr_scene_node_t node(uint16_t id, const char *text)
{
    purr_scene_node_t n = {.id = id, .kind = PURR_SCENE_LABEL, .x = 4, .y = 5, .w = 100, .h = 16, .fg = 0xFFFF, .font = 14};
    n.text = text;
    n.text_len = (uint16_t)(text != NULL ? strlen(text) : 0);
    return n;
}

/* One walk over `n` objects named 1000, 1001, ... (skipping `gone`), each with the text in `texts`. */
static void walk(purr_scene_host_t *h, int n, int gone, const char **texts)
{
    purr_scene_begin(h);
    for (int i = 0; i < n; i++) {
        if (i == gone) {
            continue;
        }
        purr_scene_node_t nd = node(purr_scene_id(h, (uintptr_t)(1000 + i)), texts[i]);
        purr_scene_update(h, &nd, emit, NULL);
    }
    purr_scene_end(h, emit, NULL);
}

int main(void)
{
    static uint8_t rec[PURR_SCENE_NODE_MAX], again[PURR_SCENE_NODE_MAX];
    purr_scene_node_t a = node(7, "Battery 80%"), b;
    a.parent = 3;
    a.place = 2;
    a.flags = PURR_SCENE_CLICKABLE | PURR_SCENE_CHECKED;
    a.x = -12;
    a.y = -1;
    a.bg = 0x1234;
    a.bg_opa = 200;
    a.radius = 6;
    a.border = 0xABCD;
    a.border_w = 2;
    a.font = 0x80 | 28;
    a.image = 0xDEADBEEFu;
    a.value = 1000;
    int len = purr_scene_node_put(&a, rec, sizeof(rec));
    CHECK_EQ(len, PURR_SCENE_NODE_FIXED + 11);
    CHECK_EQ(purr_scene_node_get(rec, len, &b), 0);
    CHECK_EQ(b.id, 7);
    CHECK_EQ(b.parent, 3);
    CHECK_EQ(b.place, 2);
    CHECK_EQ(b.flags, a.flags);
    CHECK_EQ(b.x, -12);
    CHECK_EQ(b.y, -1);
    CHECK_EQ(b.w, 100);
    CHECK_EQ(b.bg, 0x1234);
    CHECK_EQ(b.bg_opa, 200);
    CHECK_EQ(b.radius, 6);
    CHECK_EQ(b.fg, 0xFFFF);
    CHECK_EQ(b.border, 0xABCD);
    CHECK_EQ(b.border_w, 2);
    CHECK_EQ(b.font, 0x80 | 28);
    CHECK(b.image == 0xDEADBEEFu);
    CHECK_EQ(b.value, 1000);
    CHECK_EQ(b.text_len, 11);
    CHECK(memcmp(b.text, "Battery 80%", 11) == 0);
    CHECK_EQ(purr_scene_node_put(&a, rec, len - 1), -1);                    /* no room */

    /* a text is cut at the limit on a whole character, and where it stops being UTF-8 */
    static char longer[700];
    memset(longer, 'x', sizeof(longer) - 1);
    memcpy(longer + PURR_SCENE_MAX_TEXT - 1, "\xC3\xA9", 2);               /* an e-acute across the limit */
    purr_scene_node_t c = node(1, longer);
    len = purr_scene_node_put(&c, rec, sizeof(rec));
    CHECK_EQ(len, PURR_SCENE_NODE_FIXED + PURR_SCENE_MAX_TEXT - 1);
    CHECK_EQ(purr_scene_node_get(rec, len, &b), 0);
    const char *bad[] = {"ab\xff" "cd", "ab\xc0\xaf", "ab\xed\xa0\x80", "ab\xe2\x82", "ab\x80"};
    for (int i = 0; i < 5; i++) {
        purr_scene_node_t d = node(1, bad[i]);
        len = purr_scene_node_put(&d, rec, sizeof(rec));
        CHECK_EQ(len, PURR_SCENE_NODE_FIXED + 2);
    }
    purr_scene_node_t e = node(1, "ok");
    len = purr_scene_node_put(&e, rec, sizeof(rec));
    rec[PURR_SCENE_NODE_FIXED] = 0xFF;                                      /* a decoder does not cut: it refuses */
    CHECK_EQ(purr_scene_node_get(rec, len, &b), -1);

    /* what is not a record */
    len = purr_scene_node_put(&e, rec, sizeof(rec));
    CHECK_EQ(purr_scene_node_get(rec, len - 1, &b), -1);
    CHECK_EQ(purr_scene_node_get(rec, len + 1, &b), -1);
    CHECK_EQ(purr_scene_node_get(rec, PURR_SCENE_NODE_FIXED - 1, &b), -1);
    struct { int at; uint8_t v; } wrong[] = {{0, 0}, {1, 3}, {2, 1}, {6, PURR_SCENE_KINDS}, {7, 0x10}, {31, 4}, {33, 3}};
    for (int i = 0; i < 7; i++) {
        memcpy(again, rec, (size_t)len);
        again[wrong[i].at] = wrong[i].v;                                    /* id 0, id over 512, its own parent, kind, flag, value over 1000, a text that is not there */
        CHECK_EQ(purr_scene_node_get(again, len, &b), -1);
    }
    purr_scene_node_t f = node(0, "x");
    CHECK_EQ(purr_scene_node_put(&f, rec, sizeof(rec)), -1);
    f = node(PURR_SCENE_MAX_NODES + 1, "x");
    CHECK_EQ(purr_scene_node_put(&f, rec, sizeof(rec)), -1);

    /* random bytes: never read past the end, and whatever is taken writes back as it came */
    srand(7);
    int taken = 0;
    for (int it = 0; it < 200000; it++) {
        int n = PURR_SCENE_NODE_FIXED + rand() % 24;
        uint8_t *p = malloc((size_t)n);
        for (int i = 0; i < n; i++) p[i] = (uint8_t)rand();
        p[1] &= 1;
        p[3] &= 1;
        p[6] %= 10;
        p[7] &= 0x1F;
        p[31] &= 3;
        p[32] = (uint8_t)(n - PURR_SCENE_NODE_FIXED);
        p[33] = 0;
        for (int i = PURR_SCENE_NODE_FIXED; i < n; i++) p[i] = (rand() % 8) ? (uint8_t)('a' + rand() % 26) : p[i];
        if (purr_scene_node_get(p, n, &b) == 0) {
            taken++;
            CHECK_EQ(purr_scene_node_put(&b, again, sizeof(again)), n);
            CHECK(memcmp(again, p, (size_t)n) == 0);
        }
        free(p);
    }
    CHECK(taken > 1000);

    /* the host's side */
    static purr_scene_host_t h;
    const char *t[4] = {"12:00", "Wednesday", "Wi-Fi", "Clear"};
    purr_scene_reset(&h);
    got = 0;
    walk(&h, 4, -1, t);
    CHECK_EQ(got, 4);
    CHECK_EQ(got_id[0], 1);
    CHECK_EQ(got_id[3], 4);
    got = 0;
    walk(&h, 4, -1, t);
    CHECK_EQ(got, 0);                                                        /* nothing changed, nothing sent */
    t[0] = "12:01";
    walk(&h, 4, -1, t);
    CHECK_EQ(got, 1);
    CHECK_EQ(got_type[0], PURR_RD_T_NODE);
    CHECK_EQ(got_id[0], 1);
    got = 0;
    walk(&h, 4, 2, t);                                                       /* the third is gone */
    CHECK_EQ(got, 1);
    CHECK_EQ(got_type[0], PURR_RD_T_DROP);
    CHECK_EQ(got_id[0], 3);
    got = 0;
    walk(&h, 4, -1, t);                                                      /* and back: it takes the freed id, and is sent */
    CHECK_EQ(got, 1);
    CHECK_EQ(got_id[0], 3);

    /* no room: it goes on a later walk, a drop too */
    t[1] = "Thursday";
    t[2] = "off";
    got = 0;
    room = 1;
    walk(&h, 4, -1, t);
    CHECK_EQ(got, 1);
    room = 1 << 20;
    got = 0;
    walk(&h, 4, -1, t);
    CHECK_EQ(got, 1);
    CHECK_EQ(got_id[0], 3);
    got = 0;
    room = 0;
    walk(&h, 4, 3, t);
    CHECK_EQ(got, 0);
    room = 1 << 20;
    walk(&h, 4, 3, t);
    CHECK_EQ(got, 1);
    CHECK_EQ(got_type[0], PURR_RD_T_DROP);
    CHECK_EQ(got_id[0], 4);

    /* too many objects: the ones over the limit get no id */
    purr_scene_reset(&h);
    purr_scene_begin(&h);
    int ids = 0;
    for (int i = 0; i < PURR_SCENE_MAX_NODES + 5; i++) {
        ids += purr_scene_id(&h, (uintptr_t)(1 + i)) != 0;
    }
    CHECK_EQ(ids, PURR_SCENE_MAX_NODES);
    CHECK_EQ(purr_scene_id(&h, 1), 1);                                       /* the same object, the same id */
    CHECK_EQ(purr_scene_id(&h, 0), 0);
    TK_DONE("rdscene");
}
