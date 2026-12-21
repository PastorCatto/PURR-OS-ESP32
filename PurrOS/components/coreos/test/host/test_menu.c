#include "purr_menu.h"
#include "testkit.h"

static const purr_menu_part_t two[] = {{"ota_0", 1}, {"ota_1", 1}};
static const purr_menu_part_t mixed[] = {{"nvs", 0}, {"ota_0", 1}, {"junk", 0}, {"ota_1", 1}};
static const purr_menu_part_t none[] = {{"ota_0", 0}, {"ota_1", 0}};

static void test_entries(void)
{
    purr_menu_t m;
    purr_menu_init(&m, mixed, 4, -1);
    CHECK_EQ(m.count, 2);                 /* only the bootable ones, in order */
    CHECK_EQ(m.entries[0].part, 1);
    CHECK_EQ(m.entries[1].part, 3);
    CHECK_EQ(m.selected, 0);
    CHECK_EQ(m.no_boot_options, 0);

    purr_menu_init(&m, mixed, 4, 3);      /* preferred slot is selected first */
    CHECK_EQ(m.selected, 1);
    purr_menu_init(&m, mixed, 4, 2);      /* preferred but not bootable: ignored */
    CHECK_EQ(m.selected, 0);

    purr_menu_part_t many[12];
    for (int i = 0; i < 12; i++) {
        many[i] = (purr_menu_part_t){"x", 1};
    }
    purr_menu_init(&m, many, 12, -1);
    CHECK_EQ(m.count, PURR_MENU_MAX_ENTRIES);
}

static void test_countdown(void)
{
    purr_menu_t m;
    purr_menu_init(&m, two, 2, 1);
    CHECK_EQ(purr_menu_seconds_left(&m), 20);
    CHECK_EQ(purr_menu_step(&m, 1000, PURR_KEY_NONE).action, PURR_MENU_ACT_NONE);
    CHECK_EQ(purr_menu_seconds_left(&m), 19);
    CHECK_EQ(purr_menu_step(&m, 18999, PURR_KEY_NONE).action, PURR_MENU_ACT_NONE);
    purr_menu_result_t r = purr_menu_step(&m, 1, PURR_KEY_NONE);
    CHECK_EQ(r.action, PURR_MENU_ACT_BOOT);
    CHECK_EQ(r.index, 1);                 /* the preferred one */
}

static void test_custom_timeout(void)
{
    purr_menu_t m;
    purr_menu_init(&m, two, 2, 1);
    CHECK_EQ(m.timeout_ms, PURR_MENU_TIMEOUT_MS);
    m.timeout_ms = 3000;                         /* the old bootloader's three seconds */
    CHECK_EQ(purr_menu_seconds_left(&m), 3);
    CHECK_EQ(purr_menu_step(&m, 2999, PURR_KEY_NONE).action, PURR_MENU_ACT_NONE);
    CHECK_EQ(purr_menu_step(&m, 1, PURR_KEY_NONE).action, PURR_MENU_ACT_BOOT);
}

static void test_restart_entry(void)
{
    purr_menu_t m;
    purr_menu_init(&m, two, 2, 0);
    purr_menu_add_restart(&m);
    CHECK_EQ(m.count, 3);
    purr_menu_step(&m, 10, PURR_KEY_DOWN);
    purr_menu_step(&m, 10, PURR_KEY_DOWN);
    CHECK_EQ(purr_menu_step(&m, 10, PURR_KEY_ENTER).action, PURR_MENU_ACT_RESTART);
}

static void test_loader_entry(void)
{
    purr_menu_t m;
    purr_menu_init(&m, two, 2, 0);
    purr_menu_add_restart(&m);
    purr_menu_add_loader(&m);
    CHECK_EQ(m.count, 4);                         /* kernel, KittenOS, Restart, then the loader at the bottom */
    CHECK_EQ(m.entries[3].part, -1);
    CHECK(m.entries[3].label[0] == 'B' && m.entries[3].label[7] == 'K');
    purr_menu_add_loader(&m);
    CHECK_EQ(m.count, 4);                         /* not twice */
    CHECK_EQ(m.default_sel, 0);                   /* never the default */
    CHECK_EQ(purr_menu_step(&m, 20000, PURR_KEY_NONE).action, PURR_MENU_ACT_BOOT);   /* left alone, the default boots, never the loader */
    purr_menu_init(&m, two, 2, 0);
    purr_menu_add_loader(&m);
    CHECK_EQ(m.count, 3);                         /* no Restart on the normal menu: the loader is just last */
    purr_menu_step(&m, 10, PURR_KEY_DOWN);
    purr_menu_step(&m, 10, PURR_KEY_DOWN);
    CHECK_EQ(purr_menu_step(&m, 10, PURR_KEY_ENTER).action, PURR_MENU_ACT_INTERNET_RECOVERY);
    purr_menu_init(&m, two, 0, 0);                /* nothing to boot: the only entry is the loader already */
    purr_menu_add_loader(&m);
    CHECK_EQ(m.count, 1);
}

static void test_keys(void)
{
    purr_menu_t m;
    purr_menu_init(&m, two, 2, 0);
    purr_menu_step(&m, 100, PURR_KEY_DOWN);
    CHECK_EQ(m.selected, 1);
    CHECK_EQ(purr_menu_seconds_left(&m), 20);   /* a key starts the idle timer over; it does not stop it */
    CHECK_EQ(purr_menu_step(&m, 19899, PURR_KEY_NONE).action, PURR_MENU_ACT_NONE);   /* 100 ms already passed with the key */
    purr_menu_result_t idle = purr_menu_step(&m, 1, PURR_KEY_NONE);
    CHECK_EQ(idle.action, PURR_MENU_ACT_BOOT);  /* left alone: the DEFAULT starts, not the entry last highlighted */
    CHECK_EQ(idle.index, 0);
    purr_menu_init(&m, two, 2, 0);
    purr_menu_step(&m, 100, PURR_KEY_DOWN);
    purr_menu_step(&m, 10, PURR_KEY_DOWN);      /* clamps at the end */
    CHECK_EQ(m.selected, 1);
    purr_menu_step(&m, 10, PURR_KEY_UP);
    purr_menu_step(&m, 10, PURR_KEY_UP);        /* and at the start */
    CHECK_EQ(m.selected, 0);
    purr_menu_result_t r = purr_menu_step(&m, 10, PURR_KEY_ENTER);
    CHECK_EQ(r.action, PURR_MENU_ACT_BOOT);
    CHECK_EQ(r.index, 0);
}

static void test_wasd(void)
{
    CHECK_EQ(purr_key_from_char('w'), PURR_KEY_UP);
    CHECK_EQ(purr_key_from_char('W'), PURR_KEY_UP);
    CHECK_EQ(purr_key_from_char('s'), PURR_KEY_DOWN);
    CHECK_EQ(purr_key_from_char('S'), PURR_KEY_DOWN);
    CHECK_EQ(purr_key_from_char('d'), PURR_KEY_ENTER);
    CHECK_EQ(purr_key_from_char('\r'), PURR_KEY_ENTER);
    CHECK_EQ(purr_key_from_char('\n'), PURR_KEY_ENTER);
    CHECK_EQ(purr_key_from_char('x'), PURR_KEY_NONE);
    CHECK_EQ(purr_key_from_char('\0'), PURR_KEY_NONE);
}

static void test_nothing_to_boot(void)
{
    purr_menu_t m;
    purr_menu_init(&m, none, 2, -1);
    CHECK_EQ(m.no_boot_options, 1);
    CHECK_EQ(m.count, 1);
    CHECK_EQ(purr_menu_visible(&m), 0);
    CHECK_EQ(m.counting, 1);                    /* Broken Kitty starts by itself: nothing else can */

    /* Hidden for two seconds, and keys are ignored meanwhile. */
    CHECK_EQ(purr_menu_step(&m, 1000, PURR_KEY_ENTER).action, PURR_MENU_ACT_NONE);
    CHECK_EQ(purr_menu_visible(&m), 0);
    CHECK_EQ(purr_menu_step(&m, 999, PURR_KEY_NONE).action, PURR_MENU_ACT_NONE);
    CHECK_EQ(purr_menu_visible(&m), 0);
    CHECK_EQ(purr_menu_step(&m, 1, PURR_KEY_NONE).action, PURR_MENU_ACT_NONE);
    CHECK_EQ(purr_menu_visible(&m), 1);

    /* Shown with a 5 s countdown; a key press starts it over, and Enter starts it at once. */
    CHECK_EQ(purr_menu_seconds_left(&m), 5);
    CHECK_EQ(purr_menu_step(&m, 4000, PURR_KEY_NONE).action, PURR_MENU_ACT_NONE);
    CHECK_EQ(purr_menu_step(&m, 10, PURR_KEY_DOWN).action, PURR_MENU_ACT_NONE);
    CHECK_EQ(purr_menu_seconds_left(&m), 7);
    CHECK_EQ(purr_menu_step(&m, 6999, PURR_KEY_NONE).action, PURR_MENU_ACT_NONE);
    CHECK_EQ(purr_menu_step(&m, 1, PURR_KEY_NONE).action, PURR_MENU_ACT_INTERNET_RECOVERY);   /* left alone: it starts */
    purr_menu_init(&m, none, 2, -1);
    purr_menu_step(&m, 2000, PURR_KEY_NONE);
    CHECK_EQ(purr_menu_step(&m, 10, PURR_KEY_ENTER).action, PURR_MENU_ACT_INTERNET_RECOVERY);

    /* No partitions at all is the same case. */
    purr_menu_init(&m, none, 0, -1);
    CHECK_EQ(m.no_boot_options, 1);
}

int main(void)
{
    test_entries();
    test_countdown();
    test_keys();
    test_restart_entry();
    test_custom_timeout();
    test_wasd();
    test_nothing_to_boot();
    test_loader_entry();
    TK_DONE("test_menu");
}
