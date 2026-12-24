/* What an app may reach on the file system, whatever it has been granted (purr_fsscope.c). */
#include <string.h>

#include "purr_fsscope.h"
#include "testkit.h"

#define DENY PURR_FSSCOPE_DENY
#define HOME PURR_FSSCOPE_HOME
#define SYS  PURR_FSSCOPE_SYSTEM

static void test_paths(void)
{
    CHECK_EQ(purr_fsscope_path_ok("/"), 1);
    CHECK_EQ(purr_fsscope_path_ok("/a"), 1);
    CHECK_EQ(purr_fsscope_path_ok("/a/b.c/.d"), 1);
    CHECK_EQ(purr_fsscope_path_ok(NULL), 0);
    CHECK_EQ(purr_fsscope_path_ok(""), 0);
    CHECK_EQ(purr_fsscope_path_ok("a/b"), 0);
    CHECK_EQ(purr_fsscope_path_ok("//etc"), 0);
    CHECK_EQ(purr_fsscope_path_ok("/a//b"), 0);
    CHECK_EQ(purr_fsscope_path_ok("/a/"), 0);
    CHECK_EQ(purr_fsscope_path_ok("/a/./b"), 0);
    CHECK_EQ(purr_fsscope_path_ok("/a/../b"), 0);
    CHECK_EQ(purr_fsscope_path_ok("/.."), 0);
    CHECK_EQ(purr_fsscope_path_ok("/a\\b"), 0);
    CHECK_EQ(purr_fsscope_path_ok("/a\nb"), 0);                /* a name with a newline cannot exist through here */
    CHECK_EQ(purr_fsscope_path_ok("/a\x7f"), 0);
    char longp[200];
    memset(longp, 'a', sizeof(longp));
    longp[0] = '/';
    longp[PURR_FSSCOPE_PATH_MAX] = '\0';
    CHECK_EQ(purr_fsscope_path_ok(longp), 1);
    longp[PURR_FSSCOPE_PATH_MAX] = 'a';
    longp[PURR_FSSCOPE_PATH_MAX + 1] = '\0';
    CHECK_EQ(purr_fsscope_path_ok(longp), 0);
}

/* the SD card: its own class, read and write, and an app's own folder there needs nothing */
static void test_card(void)
{
    CHECK_EQ(purr_fsscope_need("/sd", "al", 0), PURR_FSSCOPE_CARD);
    CHECK_EQ(purr_fsscope_need("/sd", "al", 1), DENY);                          /* the card itself is never moved or removed */
    CHECK_EQ(purr_fsscope_need("/sd/purr/doom/doom1.wad", "al", 1), PURR_FSSCOPE_CARD);
    CHECK_EQ(purr_fsscope_need("/sd/notes.txt", "al", 0), PURR_FSSCOPE_CARD);
    CHECK_EQ(purr_fsscope_need("/sdcard/x", "al", 1), DENY);                    /* only /sd is the card */
    CHECK_EQ(purr_fsscope_need("/sd/../etc/shadow", "al", 0), DENY);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom/save.dsg", "doom"), 1);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/maps/x", "doom"), 0);
    CHECK_EQ(purr_fsscope_visible("/", "sd", "al"), 1);
}

static void test_home(void)
{
    CHECK_EQ(purr_fsscope_need("/home/al", "al", 0), HOME);
    CHECK_EQ(purr_fsscope_need("/home/al", "al", 1), DENY);                    /* the home itself is never renamed or removed */
    CHECK_EQ(purr_fsscope_need("/home/al/Pictures", "al", 0), HOME);
    CHECK_EQ(purr_fsscope_need("/home/al/Pictures/cat.jpg", "al", 1), HOME);
    CHECK_EQ(purr_fsscope_need("/home/al/notes.txt", "al", 1), HOME);

    /* another user's home, and a name that only starts like the user's */
    CHECK_EQ(purr_fsscope_need("/home/bo/notes.txt", "al", 0), DENY);
    CHECK_EQ(purr_fsscope_need("/home/alice/notes.txt", "al", 0), DENY);
    CHECK_EQ(purr_fsscope_need("/home/al/x", "alice", 0), DENY);
    CHECK_EQ(purr_fsscope_need("/home/al/x", "", 0), DENY);
    CHECK_EQ(purr_fsscope_need("/home/al/x", NULL, 0), DENY);
    CHECK_EQ(purr_fsscope_need("/home/al/b", "al/b", 0), DENY);

    /* other apps' data, messages, contacts, permissions and hidden settings: closed, to read and to write */
    static const char *const closed[] = {
        "/home/al/appdata", "/home/al/appdata/meshtastic", "/home/al/appdata/meshtastic/node.key",
        "/home/al/messages", "/home/al/messages/t1", "/home/al/messages.limit", "/home/al/contacts.txt", "/home/al/contacts.txt.bak",
        "/home/al/permissions.conf", "/home/al/permissions.conf.bak", "/home/al/.config", "/home/al/.config/lock.pin", "/home/al/.store-seeded",
    };
    for (size_t i = 0; i < sizeof(closed) / sizeof(closed[0]); i++) {
        CHECK_EQ(purr_fsscope_need(closed[i], "al", 0), DENY);
        CHECK_EQ(purr_fsscope_need(closed[i], "al", 1), DENY);
    }
    /* installed packages: look, do not touch */
    CHECK_EQ(purr_fsscope_need("/home/al/apps/x/package.cat", "al", 0), HOME);
    CHECK_EQ(purr_fsscope_need("/home/al/apps/x/package.cat", "al", 1), DENY);
    CHECK_EQ(purr_fsscope_need("/home/al/devapps/x", "al", 1), DENY);
    CHECK_EQ(purr_fsscope_need("/home/al/apps", "al", 1), DENY);
    /* names that only look like the closed ones */
    CHECK_EQ(purr_fsscope_need("/home/al/appdata2", "al", 1), HOME);
    CHECK_EQ(purr_fsscope_need("/home/al/contacts.txtx", "al", 1), HOME);
    CHECK_EQ(purr_fsscope_need("/home/al/Documents/permissions.conf", "al", 1), HOME);    /* only the one in the home is the system's */
    CHECK_EQ(purr_fsscope_need("/home/al/Documents/.hidden", "al", 1), HOME);
}

static void test_system(void)
{
    CHECK_EQ(purr_fsscope_need("/", "al", 0), SYS);
    CHECK_EQ(purr_fsscope_need("/home", "al", 0), SYS);
    CHECK_EQ(purr_fsscope_need("/home", "al", 1), DENY);
    CHECK_EQ(purr_fsscope_need("/etc/system.conf", "al", 0), SYS);
    CHECK_EQ(purr_fsscope_need("/etc/passwd", "al", 0), SYS);
    CHECK_EQ(purr_fsscope_need("/boot/drivers/x", "al", 0), SYS);
    CHECK_EQ(purr_fsscope_need("/etc/system.conf", "al", 1), DENY);                  /* never written by an app */
    CHECK_EQ(purr_fsscope_need("/boot/kernel.kitt", "al", 1), DENY);
    CHECK_EQ(purr_fsscope_need("/apps/x/package.cat", "al", 1), DENY);
    static const char *const secret[] = {"/etc/shadow", "/etc/shadow.bak", "/etc/wifi", "/etc/wifi.bak", "/var/state", "/var/state/notes.bin"};
    for (size_t i = 0; i < sizeof(secret) / sizeof(secret[0]); i++) {
        CHECK_EQ(purr_fsscope_need(secret[i], "al", 0), DENY);
    }
    CHECK_EQ(purr_fsscope_need("/etc/../etc/shadow", "al", 0), DENY);                /* unclean is denied, not normalised */
    CHECK_EQ(purr_fsscope_need("/etc//shadow", "al", 0), DENY);
    CHECK_EQ(purr_fsscope_need("/varx/state", "al", 0), SYS);
    CHECK_EQ(purr_fsscope_need("/homework", "al", 0), SYS);
    CHECK_EQ(purr_fsscope_need("/homework", "al", 1), DENY);
}

static void test_listing(void)
{
    CHECK_EQ(purr_fsscope_visible("/home/al", "Pictures", "al"), 1);
    CHECK_EQ(purr_fsscope_visible("/home/al", "apps", "al"), 1);
    CHECK_EQ(purr_fsscope_visible("/home/al", "appdata", "al"), 0);
    CHECK_EQ(purr_fsscope_visible("/home/al", ".config", "al"), 0);
    CHECK_EQ(purr_fsscope_visible("/home/al", "contacts.txt", "al"), 0);
    CHECK_EQ(purr_fsscope_visible("/home", "al", "al"), 1);
    CHECK_EQ(purr_fsscope_visible("/home", "bo", "al"), 0);
    CHECK_EQ(purr_fsscope_visible("/", "etc", "al"), 1);
    CHECK_EQ(purr_fsscope_visible("/etc", "shadow", "al"), 0);
    CHECK_EQ(purr_fsscope_visible("/etc", "passwd", "al"), 1);
    CHECK_EQ(purr_fsscope_visible("/etc", "a/b", "al"), 0);
    CHECK_EQ(purr_fsscope_visible(NULL, "x", "al"), 0);
    CHECK_EQ(purr_fsscope_visible("/etc", NULL, "al"), 0);
}

static void test_app_sd(void)
{
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom", "doom"), 1);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom/doom1.wad", "doom"), 1);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom/sub/a.txt", "doom"), 1);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom2/doom1.wad", "doom"), 0);     /* another app's folder, not a prefix match */
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/other/x", "doom"), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr", "doom"), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/doom1.wad", "doom"), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/Doom/x", "doom"), 0);              /* only the exact spelling */
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom/../other/x", "doom"), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom/.. /x", "doom"), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom/x.", "doom"), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom/a ", "doom"), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom/.hidden", "doom"), 1);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom./x", "doom."), 0);             /* FAT drops a trailing dot: this is the doom folder */
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom /x", "doom "), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/MESHTA~1/x", "MESHTA~1"), 0);       /* a FAT short name of another folder */
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/my-game_2/x", "my-game_2"), 1);
    CHECK_EQ(purr_fsscope_app_sd("/home/al/x", "doom"), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr//x", ""), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/a/b/x", "a/b"), 0);
    CHECK_EQ(purr_fsscope_app_sd(NULL, "doom"), 0);
    CHECK_EQ(purr_fsscope_app_sd("/sd/purr/doom/x", NULL), 0);
}

int main(void)
{
    test_paths();
    test_card();
    test_home();
    test_system();
    test_listing();
    test_app_sd();
    TK_DONE("test_fsscope");
}
