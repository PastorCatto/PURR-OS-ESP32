/* The update channels, the legacy list and what installing a version needs (purr_channel.c). */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_channel.h"
#include "purr_util.h"

static uint32_t v(const char *s)
{
    uint32_t out = 0;
    purr_version_parse(s, strlen(s), &out);
    return out;
}

static void channels(void)
{
    CHECK(strcmp(purr_channel_name(PURR_CHANNEL_STABLE), "stable") == 0);
    CHECK(strcmp(purr_channel_name(PURR_CHANNEL_EDGE), "edge") == 0);
    CHECK(purr_channel_name(3) == NULL && purr_channel_name(-1) == NULL && purr_channel_label(7) == NULL);
    CHECK_EQ(purr_channel_allowed(PURR_CHANNEL_STABLE, 0), 1);
    CHECK_EQ(purr_channel_allowed(PURR_CHANNEL_BETA, 0), 0);
    CHECK_EQ(purr_channel_allowed(PURR_CHANNEL_EDGE, 0), 0);
    CHECK_EQ(purr_channel_allowed(PURR_CHANNEL_BETA, 1), 1);
    CHECK_EQ(purr_channel_allowed(5, 1), 0);
    /* a saved choice wins while it is allowed; without developer mode it falls back to stable, never to another pre-release */
    CHECK_EQ(purr_channel_active(PURR_CHANNEL_EDGE, PURR_CHANNEL_BETA, 1), PURR_CHANNEL_EDGE);
    CHECK_EQ(purr_channel_active(PURR_CHANNEL_EDGE, PURR_CHANNEL_BETA, 0), PURR_CHANNEL_STABLE);
    CHECK_EQ(purr_channel_active(-1, PURR_CHANNEL_BETA, 1), PURR_CHANNEL_BETA);
    CHECK_EQ(purr_channel_active(-1, PURR_CHANNEL_BETA, 0), PURR_CHANNEL_STABLE);
    CHECK_EQ(purr_channel_active(99, PURR_CHANNEL_STABLE, 1), PURR_CHANNEL_STABLE);
    CHECK_EQ(purr_channel_active(PURR_CHANNEL_STABLE, PURR_CHANNEL_BETA, 1), PURR_CHANNEL_STABLE);

    char url[64];
    CHECK_EQ(purr_channel_url("https://x/OTA/channels", PURR_CHANNEL_BETA, "recovery.manifest", url, sizeof(url)), 0);
    CHECK(strcmp(url, "https://x/OTA/channels/beta/recovery/recovery.manifest") == 0);
    CHECK_EQ(purr_channel_url("", PURR_CHANNEL_BETA, "recovery.manifest", url, sizeof(url)), -1);
    CHECK_EQ(purr_channel_url("https://x", 9, "recovery.manifest", url, sizeof(url)), -1);
    CHECK_EQ(purr_channel_url("https://xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", PURR_CHANNEL_EDGE, "recovery.manifest", url, sizeof(url)), -1);
    CHECK(url[0] == '\0');
}

static void legacy(void)
{
    static const char *const pre[2] = {"https://github.com/PastorCatto/PURR-OS-ESP32/releases/download/", "https://raw.githubusercontent.com/PastorCatto/"};
    static const char text[] =
        "# legacy releases\r\n"
        "1.1|https://github.com/PastorCatto/PURR-OS-ESP32/releases/download/JumpingJaguar1/recovery.manifest\r\n"
        "bad|line without bar\n"
        "0.9|http://github.com/PastorCatto/PURR-OS-ESP32/releases/download/x/recovery.manifest\n"      /* not https */
        "0.8|https://evil.example/recovery.manifest\n"                                                   /* not ours */
        "0.7|https://github.com/PastorCatto/PURR-OS-ESP32/releases/download/\n"                          /* the prefix alone */
        "a b|https://raw.githubusercontent.com/PastorCatto/x\n"                                          /* a space in the version */
        "|https://raw.githubusercontent.com/PastorCatto/x\n"
        "1.0|https://raw.githubusercontent.com/PastorCatto/PURR-OS-ESP32/x/recovery.manifest";           /* no newline at the end */
    purr_legacy_t out[PURR_LEGACY_MAX];
    int n = purr_legacy_parse(text, sizeof(text) - 1, pre, 2, out, PURR_LEGACY_MAX);
    CHECK_EQ(n, 2);
    CHECK(strcmp(out[0].version, "1.1") == 0);
    CHECK(strstr(out[0].url, "JumpingJaguar1/recovery.manifest") != NULL);
    CHECK(strcmp(out[1].version, "1.0") == 0);
    CHECK_EQ(purr_legacy_parse(text, sizeof(text) - 1, pre, 2, out, 1), 1);
    CHECK_EQ(purr_legacy_parse(text, sizeof(text) - 1, pre, 0, out, PURR_LEGACY_MAX), 0);
    CHECK_EQ(purr_legacy_parse(NULL, 4, pre, 2, out, PURR_LEGACY_MAX), 0);

    /* lines too long for the fields are left out, and random bytes never run past the text */
    char big[600];
    memset(big, 'x', sizeof(big));
    CHECK_EQ(purr_legacy_parse(big, sizeof(big), pre, 2, out, PURR_LEGACY_MAX), 0);
    uint32_t r = 1;
    for (int round = 0; round < 2000; round++) {
        for (size_t i = 0; i < sizeof(big); i++) {
            r = r * 1103515245u + 12345u;
            big[i] = (char)((r >> 16) % 7 == 0 ? '\n' : (r >> 16) % 11 == 0 ? '|' : (r >> 16) & 0x7F);
        }
        CHECK(purr_legacy_parse(big, sizeof(big), pre, 2, out, PURR_LEGACY_MAX) <= PURR_LEGACY_MAX);
    }
}

static void picks(void)
{
    /* newer or the same: nothing to ask */
    CHECK_EQ(purr_pick_check(v("1.3.0"), v("1.3.0"), v("1.3.0"), 1, 0), PURR_PICK_OK);
    CHECK_EQ(purr_pick_check(v("1.2.0"), v("1.3.0"), v("1.2.0"), 1, 1), PURR_PICK_OK);
    CHECK_EQ(purr_pick_check(0, v("1.1"), 0, 1, 1), PURR_PICK_OK);                      /* nothing installed, no floor */
    /* older than installed but not below the floor (a bad update rolled back before it was healthy): ask */
    CHECK_EQ(purr_pick_check(v("1.3.1"), v("1.3.0"), v("1.3.0"), 1, 1), PURR_PICK_OLDER);
    CHECK_EQ(purr_pick_check(v("1.3.0"), v("1.1"), 0, 1, 0), PURR_PICK_OLDER);
    /* below the floor */
    CHECK_EQ(purr_pick_check(v("1.3.0"), v("1.1"), v("1.3.0"), 1, 0), PURR_PICK_WEAKEN);
    CHECK_EQ(purr_pick_check(v("1.3.0"), v("1.1"), v("1.3.0"), 0, 0), PURR_PICK_OLDER);   /* developer mode: warns, does not refuse */
    CHECK_EQ(purr_pick_check(v("1.3.0"), v("1.1"), v("1.3.0"), 1, 1), PURR_PICK_HARDENED);
    CHECK_EQ(purr_pick_check(v("1.3.0"), v("1.1"), v("1.3.0"), 0, 1), PURR_PICK_HARDENED);
    /* a version that does not parse is treated as older: never installed without a question, never below a floor */
    CHECK_EQ(purr_pick_check(v("1.3.0"), 0, 0, 1, 0), PURR_PICK_OLDER);
    CHECK_EQ(purr_pick_check(v("1.3.0"), 0, v("1.3.0"), 1, 1), PURR_PICK_HARDENED);
}

int main(void)
{
    channels();
    legacy();
    picks();
    TK_DONE("channel");
}
