/* The UI description reader (purr_uidesc.c) against the blob purrstrap writes for the Messages app: the screens, their fields, the template expander, the tap forms, and refusing damage. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_uidesc.h"
#include "uidesc_fixture.h"

typedef struct {
    const char *name, *last, *unread;
} rec_t;

static int field(void *ctx, const char *name, char *out, size_t cap)
{
    const rec_t *r = ctx;
    const char *v = strcmp(name, "name") == 0 ? r->name : strcmp(name, "last") == 0 ? r->last : strcmp(name, "unread") == 0 ? r->unread : NULL;
    if (v == NULL) {
        return -1;
    }
    snprintf(out, cap, "%s", v);
    return 0;
}

int main(void)
{
    purr_uid_t d;
    purr_uid_screen_t s;
    CHECK_EQ(purr_uid_open(&d, uid_fixture, sizeof(uid_fixture)), PURR_UID_OK);
    CHECK_EQ(d.nscreens, 3);

    CHECK_EQ(purr_uid_screen(&d, 0, &s), PURR_UID_OK);                        /* home is first */
    CHECK(strcmp(s.id, "home") == 0 && s.kind == PURR_UID_LIST);
    CHECK(strcmp(s.title, "Messages") == 0 && strcmp(s.source, "threads") == 0);
    CHECK(strcmp(s.row_title, "{name}") == 0 && strcmp(s.row_badge, "{unread}") == 0 && s.back == NULL);
    CHECK(strcmp(s.actions, "mark_read") == 0);
    CHECK(s.links != NULL && strcmp(s.links, "New message|open:compose") == 0);

    CHECK(purr_uid_find(&d, "compose", &s) >= 0 && s.kind == PURR_UID_COMPOSE && strcmp(s.send, "send") == 0 && strcmp(s.hint, "Message") == 0);
    CHECK(purr_uid_find(&d, "thread", &s) >= 0 && strcmp(s.back, "Messages") == 0);
    CHECK_EQ(purr_uid_find(&d, "nowhere", &s), -1);

    rec_t r = {"Ann", "see you at 6", "2"};
    char out[64];
    CHECK_EQ((int)purr_uid_expand("{name}: {last} ({unread})", field, &r, out, sizeof(out)), 21);
    CHECK(strcmp(out, "Ann: see you at 6 (2)") == 0);
    purr_uid_expand("a {{b}} {nope}c", field, &r, out, sizeof(out));
    CHECK(strcmp(out, "a {b} c") == 0);                                       /* literal braces, an unknown field gives nothing */
    purr_uid_expand("{name}{name}{name}", field, &r, out, 8);
    CHECK(strcmp(out, "AnnAnnA") == 0);                                       /* cut, still terminated */
    CHECK_EQ((int)purr_uid_expand(NULL, field, &r, out, sizeof(out)), 0);

    char target[24], args[48];
    CHECK_EQ(purr_uid_tap("open:thread?thread={id}", target, sizeof(target), args, sizeof(args)), PURR_UID_TAP_OPEN);
    CHECK(strcmp(target, "thread") == 0 && strcmp(args, "thread={id}") == 0);
    CHECK_EQ(purr_uid_tap("action:send", target, sizeof(target), args, sizeof(args)), PURR_UID_TAP_ACTION);
    CHECK(strcmp(target, "send") == 0 && args[0] == '\0');
    CHECK_EQ(purr_uid_tap("go:home", target, sizeof(target), args, sizeof(args)), -1);
    CHECK_EQ(purr_uid_tap(NULL, target, sizeof(target), args, sizeof(args)), PURR_UID_TAP_NONE);
    CHECK_EQ(purr_uid_tap("open:", target, sizeof(target), args, sizeof(args)), -1);

    /* damage: too short, wrong magic, another version, offsets that do not fit, a string that never ends */
    uint8_t bad[sizeof(uid_fixture)];
    CHECK_EQ(purr_uid_open(&d, uid_fixture, 8), PURR_UID_E_SHORT);
    memcpy(bad, uid_fixture, sizeof(bad));
    bad[0] ^= 0xFF;
    CHECK_EQ(purr_uid_open(&d, bad, sizeof(bad)), PURR_UID_E_MAGIC);
    memcpy(bad, uid_fixture, sizeof(bad));
    bad[4] = 9;
    CHECK_EQ(purr_uid_open(&d, bad, sizeof(bad)), PURR_UID_E_VERSION);
    memcpy(bad, uid_fixture, sizeof(bad));
    CHECK_EQ(purr_uid_open(&d, bad, sizeof(bad) - 3), PURR_UID_E_BOUNDS);     /* the string table runs past the end */
    memcpy(bad, uid_fixture, sizeof(bad));
    bad[6] = 200;
    CHECK_EQ(purr_uid_open(&d, bad, sizeof(bad)), PURR_UID_E_BOUNDS);         /* more screens than there is room for */
    memcpy(bad, uid_fixture, sizeof(bad));
    bad[PURR_UID_HDR + 4] = 0xF0;                                              /* the first screen's title points far out */
    bad[PURR_UID_HDR + 5] = 0x7F;
    CHECK_EQ(purr_uid_open(&d, bad, sizeof(bad)), PURR_UID_OK);
    CHECK_EQ(purr_uid_screen(&d, 0, &s), PURR_UID_E_BOUNDS);
    memcpy(bad, uid_fixture, sizeof(bad));
    bad[sizeof(bad) - 1] = 'x';                                                /* the last string loses its end */
    CHECK_EQ(purr_uid_open(&d, bad, sizeof(bad)), PURR_UID_OK);
    int saw = 0;
    for (int i = 0; i < d.nscreens; i++) {
        saw |= purr_uid_screen(&d, i, &s) == PURR_UID_E_UNTERMINATED;
    }
    CHECK(saw);
    CHECK_EQ(purr_uid_screen(&d, 99, &s), PURR_UID_E_BOUNDS);

    /* version 1 has no elements */
    CHECK_EQ(purr_uid_open(&d, uid_fixture, sizeof(uid_fixture)), PURR_UID_OK);
    purr_uid_screen(&d, 0, &s);
    purr_uid_elem_t el;
    CHECK(s.nelem == 0 && purr_uid_elem(&d, &s, 0, &el) == PURR_UID_E_BOUNDS);

    /* version 2: a form screen and its elements */
    CHECK_EQ(purr_uid_open(&d, uid_form_fixture, sizeof(uid_form_fixture)), PURR_UID_OK);
    CHECK_EQ(d.nscreens, 2);
    CHECK(purr_uid_find(&d, "home", &s) == 0 && s.kind == PURR_UID_FORM && s.nelem == 7 && s.first_elem == 0 && strcmp(s.title, "Network") == 0);
    CHECK(purr_uid_elem(&d, &s, 0, &el) == 0 && el.kind == PURR_UID_EL_SECTION && strcmp(el.label, "Wi-Fi") == 0 && el.key == NULL);
    CHECK(purr_uid_elem(&d, &s, 1, &el) == 0 && el.kind == PURR_UID_EL_TOGGLE && strcmp(el.key, "sys.net.wifi.enabled") == 0);
    CHECK(purr_uid_elem(&d, &s, 2, &el) == 0 && el.kind == PURR_UID_EL_INFO && strcmp(el.key, "status") == 0);
    CHECK(purr_uid_elem(&d, &s, 3, &el) == 0 && el.kind == PURR_UID_EL_SLIDER && strcmp(el.opts, "0|100|5") == 0);
    char piece[16];
    CHECK_EQ(purr_uid_pieces(el.opts), 3);
    CHECK(purr_uid_piece(el.opts, 1, piece, sizeof(piece)) == 3 && strcmp(piece, "100") == 0);
    CHECK_EQ((int)purr_uid_piece(el.opts, 3, piece, sizeof(piece)), 0);
    CHECK(purr_uid_elem(&d, &s, 4, &el) == 0 && el.kind == PURR_UID_EL_CHOICE && purr_uid_pieces(el.opts) == 3);
    CHECK(purr_uid_piece(el.opts, 1, piece, sizeof(piece)) == 7 && strcmp(piece, "2.4 GHz") == 0);
    CHECK(purr_uid_piece(el.opts, 2, piece, 4) == 3 && strcmp(piece, "5 G") == 0);              /* cut */
    CHECK(purr_uid_elem(&d, &s, 5, &el) == 0 && el.kind == PURR_UID_EL_LIST && strcmp(el.key, "networks") == 0 && strcmp(el.value, "{ssid}") == 0 && strcmp(el.a2, "{bars}") == 0 && el.a1 == NULL && strcmp(el.tap, "open:join?ssid={ssid}") == 0);
    CHECK(purr_uid_elem(&d, &s, 6, &el) == 0 && el.kind == PURR_UID_EL_BUTTON && PURR_UID_EF_STYLE(el.flags) == 1 && strcmp(el.tap, "action:scan") == 0);
    CHECK_EQ(purr_uid_elem(&d, &s, 7, &el), PURR_UID_E_BOUNDS);
    CHECK_EQ(purr_uid_elem(&d, &s, -1, &el), PURR_UID_E_BOUNDS);
    CHECK(purr_uid_find(&d, "join", &s) == 1 && s.first_elem == 7 && s.nelem == 2 && strcmp(s.back, "Network") == 0);
    CHECK(purr_uid_elem(&d, &s, 0, &el) == 0 && el.kind == PURR_UID_EL_FIELD && (el.flags & PURR_UID_EF_SECRET) && strcmp(el.opts, "63") == 0 && strcmp(el.value, "Typed on the keyboard") == 0);
    CHECK(purr_uid_elem(&d, &s, 1, &el) == 0 && PURR_UID_EF_STYLE(el.flags) == 2);
    CHECK_EQ(purr_uid_pieces(NULL), 0);
    CHECK_EQ(purr_uid_pieces(""), 0);

    /* damage to a version 2 blob */
    uint8_t fb[sizeof(uid_form_fixture)];
    CHECK_EQ(purr_uid_open(&d, uid_form_fixture, 20), PURR_UID_E_SHORT);
    memcpy(fb, uid_form_fixture, sizeof(fb));
    fb[20] = 200;                                                              /* more elements than allowed */
    CHECK_EQ(purr_uid_open(&d, fb, sizeof(fb)), PURR_UID_E_BOUNDS);
    memcpy(fb, uid_form_fixture, sizeof(fb));
    fb[16] = 0xF0;                                                             /* the element table starts inside the records */
    fb[17] = 0x00;
    CHECK_EQ(purr_uid_open(&d, fb, sizeof(fb)), PURR_UID_E_BOUNDS);
    memcpy(fb, uid_form_fixture, sizeof(fb));
    fb[PURR_UID_HDR2 + 32] = 50;                                               /* the first screen claims 50 elements */
    CHECK_EQ(purr_uid_open(&d, fb, sizeof(fb)), PURR_UID_OK);
    CHECK_EQ(purr_uid_screen(&d, 0, &s), PURR_UID_E_BOUNDS);
    memcpy(fb, uid_form_fixture, sizeof(fb));
    fb[PURR_UID_HDR2 + 2 * PURR_UID_REC2 + 0] = 99;                            /* an element of an unknown kind */
    CHECK_EQ(purr_uid_open(&d, fb, sizeof(fb)), PURR_UID_OK);
    purr_uid_screen(&d, 0, &s);
    CHECK_EQ(purr_uid_elem(&d, &s, 0, &el), PURR_UID_E_BOUNDS);
    TK_DONE("uidesc");
}
