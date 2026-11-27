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
    TK_DONE("uidesc");
}
