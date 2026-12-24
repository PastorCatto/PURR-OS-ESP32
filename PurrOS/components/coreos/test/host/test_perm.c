#include <string.h>

#include "purr_perm.h"
#include "testkit.h"

static void test_decide(void)
{
    purr_perm_t t;
    memset(&t, 0, sizeof(t));
    CHECK_EQ(purr_perm_decide(&t, "beacon", PURR_PERM_WAKE_ALARM, 0), PURR_PERM_PROMPT);
    CHECK_EQ(purr_perm_decide(&t, "beacon", PURR_PERM_WAKE_ALARM, 1), PURR_PERM_YES);     /* privileged: never asked */
    CHECK_EQ(purr_perm_decide(&t, "beacon", 99, 1), PURR_PERM_NO);                         /* unknown fails closed */
    CHECK_EQ(purr_perm_decide(&t, "beacon", -1, 0), PURR_PERM_NO);

    purr_perm_set(&t, "beacon", PURR_PERM_WAKE_ALARM, PURR_PERM_ALWAYS);
    CHECK_EQ(purr_perm_decide(&t, "beacon", PURR_PERM_WAKE_ALARM, 0), PURR_PERM_YES);
    CHECK_EQ(purr_perm_decide(&t, "beacon", PURR_PERM_KEEP_AWAKE, 0), PURR_PERM_PROMPT);  /* per permission */
    CHECK_EQ(purr_perm_decide(&t, "other", PURR_PERM_WAKE_ALARM, 0), PURR_PERM_PROMPT);   /* per app */

    purr_perm_set(&t, "beacon", PURR_PERM_WAKE_ALARM, PURR_PERM_NEVER);
    CHECK_EQ(purr_perm_decide(&t, "beacon", PURR_PERM_WAKE_ALARM, 0), PURR_PERM_NO);
    CHECK_EQ(purr_perm_decide(&t, "beacon", PURR_PERM_WAKE_ALARM, 1), PURR_PERM_YES);     /* privileged ignores it */
}

static void test_once_and_denials(void)
{
    purr_perm_t t;
    memset(&t, 0, sizeof(t));
    purr_perm_set(&t, "a", PURR_PERM_KEEP_AWAKE, PURR_PERM_ONCE);
    CHECK_EQ(purr_perm_decide(&t, "a", PURR_PERM_KEEP_AWAKE, 0), PURR_PERM_YES);
    purr_perm_app_stopped(&t, "a");
    CHECK_EQ(purr_perm_decide(&t, "a", PURR_PERM_KEEP_AWAKE, 0), PURR_PERM_PROMPT);      /* asks again next run */

    CHECK_EQ(purr_perm_deny(&t, "a", PURR_PERM_KEEP_AWAKE), 1);
    CHECK_EQ(purr_perm_deny(&t, "a", PURR_PERM_KEEP_AWAKE), 2);
    CHECK_EQ(purr_perm_denials(&t, "a", PURR_PERM_KEEP_AWAKE), PURR_PERM_DENIALS_BEFORE_NEVER);
    purr_perm_set(&t, "a", PURR_PERM_KEEP_AWAKE, PURR_PERM_ALWAYS);
    CHECK_EQ(purr_perm_denials(&t, "a", PURR_PERM_KEEP_AWAKE), 0);                       /* a yes clears the count */
    purr_perm_deny(&t, "a", PURR_PERM_KEEP_AWAKE);
    purr_perm_app_stopped(&t, "a");
    CHECK_EQ(purr_perm_denials(&t, "a", PURR_PERM_KEEP_AWAKE), 0);
    CHECK_EQ(purr_perm_state(&t, "a", PURR_PERM_KEEP_AWAKE), PURR_PERM_ALWAYS);          /* saved grants stay */
}

static void test_file_round_trip(void)
{
    purr_perm_t t, u;
    char buf[512];
    memset(&t, 0, sizeof(t));
    memset(&u, 0, sizeof(u));
    purr_perm_set(&t, "beacon", PURR_PERM_WAKE_ALARM, PURR_PERM_ALWAYS);
    purr_perm_set(&t, "beacon", PURR_PERM_KEEP_AWAKE, PURR_PERM_NEVER);
    purr_perm_set(&t, "chat", PURR_PERM_KEEP_AWAKE, PURR_PERM_ONCE);          /* not saved */
    purr_perm_set(&t, "mesh", PURR_PERM_WAKE_ALARM, PURR_PERM_ALWAYS);
    size_t n = purr_perm_format(&t, buf, sizeof(buf));
    CHECK(n > 0 && n == strlen(buf));
    CHECK(strstr(buf, "chat") == NULL);
    purr_perm_parse(&u, buf);
    CHECK_EQ(purr_perm_state(&u, "beacon", PURR_PERM_WAKE_ALARM), PURR_PERM_ALWAYS);
    CHECK_EQ(purr_perm_state(&u, "beacon", PURR_PERM_KEEP_AWAKE), PURR_PERM_NEVER);
    CHECK_EQ(purr_perm_state(&u, "mesh", PURR_PERM_WAKE_ALARM), PURR_PERM_ALWAYS);
    CHECK_EQ(purr_perm_state(&u, "chat", PURR_PERM_KEEP_AWAKE), PURR_PERM_ASK);

    /* A cramped buffer yields whole lines only. */
    char small[40];
    n = purr_perm_format(&t, small, sizeof(small));
    CHECK(n == strlen(small));
    CHECK(n == 0 || small[n - 1] == '\n');
}

static void test_parse_hostile(void)
{
    purr_perm_t t;
    memset(&t, 0, sizeof(t));
    purr_perm_parse(&t, "garbage\n:=\nx:y=z\nok:keep-awake=maybe\n# c:keep-awake=always\n"
                        "sp ace:keep-awake=always\n\nreal:wake-alarm=always\r\nno newline:keep-awake=never");
    CHECK_EQ(t.count, 1);                                                      /* only "real" parsed */
    CHECK_EQ(purr_perm_state(&t, "real", PURR_PERM_WAKE_ALARM), PURR_PERM_ALWAYS);
    purr_perm_parse(&t, NULL);

    char big[200];
    memset(big, 'a', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    purr_perm_parse(&t, big);                                                  /* over-long line ignored */
    CHECK_EQ(t.count, 1);
    CHECK_EQ(purr_perm_set(&t, big, PURR_PERM_KEEP_AWAKE, PURR_PERM_ALWAYS), -1);
    CHECK_EQ(purr_perm_set(&t, "", PURR_PERM_KEEP_AWAKE, PURR_PERM_ALWAYS), -1);
    CHECK_EQ(purr_perm_set(&t, "x", PURR_PERM_COUNT, PURR_PERM_ALWAYS), -1);          /* one past the last is refused */
    CHECK_EQ(purr_perm_set(&t, "x", PURR_PERM_KEEP_AWAKE, 9), -1);
}

static void test_full_forget_reset(void)
{
    purr_perm_t t;
    char name[16];
    memset(&t, 0, sizeof(t));
    for (int i = 0; i < PURR_PERM_MAX_APPS; i++) {
        snprintf(name, sizeof(name), "app%d", i);
        CHECK_EQ(purr_perm_set(&t, name, PURR_PERM_KEEP_AWAKE, PURR_PERM_ALWAYS), 0);
    }
    CHECK_EQ(purr_perm_set(&t, "one-too-many", PURR_PERM_KEEP_AWAKE, PURR_PERM_ALWAYS), -1);
    CHECK_EQ(purr_perm_decide(&t, "one-too-many", PURR_PERM_KEEP_AWAKE, 0), PURR_PERM_PROMPT);   /* full: still asks */

    purr_perm_forget(&t, "app3");
    CHECK_EQ(t.count, PURR_PERM_MAX_APPS - 1);
    CHECK_EQ(purr_perm_state(&t, "app3", PURR_PERM_KEEP_AWAKE), PURR_PERM_ASK);
    CHECK_EQ(purr_perm_state(&t, "app15", PURR_PERM_KEEP_AWAKE), PURR_PERM_ALWAYS);              /* moved, not lost */
    CHECK_EQ(purr_perm_set(&t, "one-too-many", PURR_PERM_KEEP_AWAKE, PURR_PERM_ALWAYS), 0);

    purr_perm_reset(&t, "app15");
    CHECK_EQ(purr_perm_state(&t, "app15", PURR_PERM_KEEP_AWAKE), PURR_PERM_ASK);
    CHECK(purr_perm_by_name("keep-awake") == PURR_PERM_KEEP_AWAKE && purr_perm_by_name("wifi") == -1);
}

static void test_messaging_permissions(void)
{
    CHECK(purr_perm_by_name("messaging") == PURR_PERM_MESSAGING && purr_perm_by_name("contacts") == PURR_PERM_CONTACTS && purr_perm_by_name("radio") == PURR_PERM_RADIO);
    CHECK(purr_perm_describe(PURR_PERM_MESSAGING) != NULL && purr_perm_describe(PURR_PERM_RADIO) != NULL);
    CHECK(purr_perm_by_name("audio") == PURR_PERM_AUDIO && purr_perm_describe(PURR_PERM_AUDIO) != NULL && PURR_PERM_AUDIO == 9);
    CHECK(purr_perm_by_name("link") == PURR_PERM_LINK && purr_perm_describe(PURR_PERM_LINK) != NULL && PURR_PERM_LINK == 10);
    purr_perm_t t;
    memset(&t, 0, sizeof(t));
    CHECK_EQ(purr_perm_decide(&t, "messages", PURR_PERM_MESSAGING, 0), PURR_PERM_PROMPT);       /* asked at first use */
    purr_perm_set(&t, "messages", PURR_PERM_MESSAGING, PURR_PERM_ALWAYS);
    purr_perm_set(&t, "messages", PURR_PERM_CONTACTS, PURR_PERM_NEVER);
    CHECK_EQ(purr_perm_decide(&t, "messages", PURR_PERM_MESSAGING, 0), PURR_PERM_YES);
    CHECK_EQ(purr_perm_decide(&t, "messages", PURR_PERM_CONTACTS, 0), PURR_PERM_NO);
    char text[256];
    purr_perm_format(&t, text, sizeof(text));
    purr_perm_t t2;
    memset(&t2, 0, sizeof(t2));
    purr_perm_parse(&t2, text);
    CHECK_EQ(purr_perm_state(&t2, "messages", PURR_PERM_MESSAGING), PURR_PERM_ALWAYS);        /* saved and read back by name */
    CHECK_EQ(purr_perm_state(&t2, "messages", PURR_PERM_CONTACTS), PURR_PERM_NEVER);
}

static void test_mic_and_hardened(void)
{
    purr_perm_t t;
    memset(&t, 0, sizeof(t));
    CHECK_EQ(PURR_PERM_COUNT, 15);
    CHECK_EQ(purr_perm_by_name("sd-card"), PURR_PERM_SD_CARD);
    CHECK_EQ(purr_perm_policy(PURR_PERM_SD_CARD, 1), purr_perm_policy(PURR_PERM_SYSTEM_FILES, 1));   /* asked each session when hardened */
    CHECK_EQ(purr_perm_by_name("mic"), PURR_PERM_MIC);
    CHECK_EQ(strcmp(purr_perm_name(PURR_PERM_MIC), "mic"), 0);
    CHECK(purr_perm_describe(PURR_PERM_MIC) != NULL);
    /* audio (playback) never implies the microphone */
    purr_perm_set(&t, "rec", PURR_PERM_AUDIO, PURR_PERM_ALWAYS);
    CHECK_EQ(purr_perm_decide(&t, "rec", PURR_PERM_AUDIO, 0), PURR_PERM_YES);
    CHECK_EQ(purr_perm_decide(&t, "rec", PURR_PERM_MIC, 0), PURR_PERM_PROMPT);

    /* a normal device: policy save for everything, mic included */
    CHECK_EQ(purr_perm_policy(PURR_PERM_MIC, 0), PURR_PERM_POL_SAVE);
    purr_perm_set(&t, "rec", PURR_PERM_MIC, PURR_PERM_ALWAYS);
    CHECK_EQ(purr_perm_decide(&t, "rec", PURR_PERM_MIC, 0), PURR_PERM_YES);

    /* a hardened device: the mic is granted for one use only, whatever was said before */
    purr_perm_set_hardened(&t, 1);
    CHECK_EQ(purr_perm_policy(PURR_PERM_MIC, 1), PURR_PERM_POL_EVERY_USE);
    CHECK_EQ(purr_perm_decide(&t, "rec", PURR_PERM_MIC, 0), PURR_PERM_PROMPT);      /* the saved "always" from before is not honoured */
    purr_perm_set(&t, "rec", PURR_PERM_MIC, PURR_PERM_ALWAYS);                      /* "allow always" becomes this one use */
    CHECK_EQ(purr_perm_state(&t, "rec", PURR_PERM_MIC), PURR_PERM_USE);
    CHECK_EQ(purr_perm_decide(&t, "rec", PURR_PERM_MIC, 0), PURR_PERM_YES);
    purr_perm_use(&t, "rec", PURR_PERM_MIC);                                        /* the use happened */
    CHECK_EQ(purr_perm_decide(&t, "rec", PURR_PERM_MIC, 0), PURR_PERM_PROMPT);
    purr_perm_set(&t, "rec", PURR_PERM_MIC, PURR_PERM_ONCE);
    purr_perm_app_stopped(&t, "rec");                                               /* a stopped app loses an unspent use too */
    CHECK_EQ(purr_perm_decide(&t, "rec", PURR_PERM_MIC, 0), PURR_PERM_PROMPT);
    purr_perm_set(&t, "rec", PURR_PERM_MIC, PURR_PERM_NEVER);                       /* a refusal is kept */
    CHECK_EQ(purr_perm_decide(&t, "rec", PURR_PERM_MIC, 0), PURR_PERM_NO);
    CHECK_EQ(purr_perm_decide(&t, "rec", PURR_PERM_MIC, 1), PURR_PERM_YES);         /* a privileged app is the system's own */

    /* a hardened device: the powerful permissions last until the restart, not beyond */
    CHECK_EQ(purr_perm_policy(PURR_PERM_INSTALL_APPS, 1), PURR_PERM_POL_SESSION);
    CHECK_EQ(purr_perm_policy(PURR_PERM_MESSAGING, 1), PURR_PERM_POL_SAVE);
    purr_perm_set(&t, "store", PURR_PERM_INSTALL_APPS, PURR_PERM_ALWAYS);
    CHECK_EQ(purr_perm_state(&t, "store", PURR_PERM_INSTALL_APPS), PURR_PERM_SESSION);
    CHECK_EQ(purr_perm_decide(&t, "store", PURR_PERM_INSTALL_APPS, 0), PURR_PERM_YES);
    purr_perm_app_stopped(&t, "store");                                             /* it survives the app stopping ... */
    CHECK_EQ(purr_perm_decide(&t, "store", PURR_PERM_INSTALL_APPS, 0), PURR_PERM_YES);
    purr_perm_set(&t, "store", PURR_PERM_MESSAGING, PURR_PERM_ALWAYS);              /* and the others are saved as before */
    char out[512];
    purr_perm_format(&t, out, sizeof(out));
    CHECK(strstr(out, "store:messaging=always") != NULL);
    CHECK(strstr(out, "install-apps") == NULL);                                     /* ... but is never written to the file */
    CHECK(strstr(out, ":mic=always") == NULL);

    /* a file written before the lock cannot give a hardened device a saved microphone or session permission */
    purr_perm_t u;
    memset(&u, 0, sizeof(u));
    purr_perm_set_hardened(&u, 1);
    purr_perm_parse(&u, "rec:mic=always\nstore:install-apps=always\nstore:messaging=always\nrec:mic=never\n");
    CHECK_EQ(purr_perm_state(&u, "rec", PURR_PERM_MIC), PURR_PERM_NEVER);           /* a saved refusal still holds */
    CHECK_EQ(purr_perm_state(&u, "store", PURR_PERM_INSTALL_APPS), PURR_PERM_ASK);
    CHECK_EQ(purr_perm_state(&u, "store", PURR_PERM_MESSAGING), PURR_PERM_ALWAYS);
}

/* network and location (plan1.md D18, plan6.md): their names, and what a package's declaration allows */
static void test_declared(void)
{
    purr_perm_t t;
    memset(&t, 0, sizeof(t));
    CHECK(purr_perm_by_name("network") == PURR_PERM_NETWORK && PURR_PERM_NETWORK == 12);
    CHECK(purr_perm_by_name("location") == PURR_PERM_LOCATION && PURR_PERM_LOCATION == 13);
    CHECK(purr_perm_describe(PURR_PERM_NETWORK) != NULL && purr_perm_describe(PURR_PERM_LOCATION) != NULL);
    CHECK_EQ(purr_perm_policy(PURR_PERM_NETWORK, 1), PURR_PERM_POL_SAVE);
    CHECK_EQ(purr_perm_policy(PURR_PERM_LOCATION, 1), PURR_PERM_POL_SAVE);

    /* a package that declares: what it did not declare is refused without a prompt, whatever the person once said */
    uint32_t store = 1u << PURR_PERM_INSTALL_APPS | 1u << PURR_PERM_NETWORK;
    CHECK_EQ(purr_perm_check(&t, "store", PURR_PERM_NETWORK, 0, 1, store), PURR_PERM_PROMPT);
    CHECK_EQ(purr_perm_check(&t, "store", PURR_PERM_LOCATION, 0, 1, store), PURR_PERM_NO);
    CHECK_EQ(purr_perm_check(&t, "store", PURR_PERM_MIC, 0, 1, store), PURR_PERM_NO);
    purr_perm_set(&t, "store", PURR_PERM_LOCATION, PURR_PERM_ALWAYS);                  /* a grant kept from an older package ... */
    CHECK_EQ(purr_perm_check(&t, "store", PURR_PERM_LOCATION, 0, 1, store), PURR_PERM_NO);   /* ... is not honoured when the new one stops declaring it */
    purr_perm_set(&t, "store", PURR_PERM_NETWORK, PURR_PERM_ALWAYS);
    CHECK_EQ(purr_perm_check(&t, "store", PURR_PERM_NETWORK, 0, 1, store), PURR_PERM_YES);
    purr_perm_set(&t, "store", PURR_PERM_NETWORK, PURR_PERM_NEVER);
    CHECK_EQ(purr_perm_check(&t, "store", PURR_PERM_NETWORK, 0, 1, store), PURR_PERM_NO);
    CHECK_EQ(purr_perm_check(&t, "quiet", PURR_PERM_NETWORK, 0, 1, 0), PURR_PERM_NO);   /* declares nothing at all */

    /* a package from before declarations is asked, never given */
    CHECK_EQ(purr_perm_check(&t, "old", PURR_PERM_NETWORK, 0, 0, 0), PURR_PERM_PROMPT);
    CHECK_EQ(purr_perm_check(&t, "old", PURR_PERM_LOCATION, 0, 0, 0), PURR_PERM_PROMPT);

    CHECK_EQ(purr_perm_check(&t, "sys", PURR_PERM_LOCATION, 1, 1, 0), PURR_PERM_YES);   /* the system's own */
    CHECK_EQ(purr_perm_check(&t, "x", 40, 1, 1, 0xFFFFFFFFu), PURR_PERM_NO);
    CHECK_EQ(purr_perm_check(&t, "x", -1, 0, 1, 0xFFFFFFFFu), PURR_PERM_NO);
}

int main(void)
{
    test_declared();
    test_decide();
    test_mic_and_hardened();
    test_once_and_denials();
    test_file_round_trip();
    test_parse_hostile();
    test_full_forget_reset();
    test_messaging_permissions();
    TK_DONE("test_perm");
}
