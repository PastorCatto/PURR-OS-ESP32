/* The Terminal's plain-C core (purr_rdterm.h): the shell frames, the scrollback screen and the local commands. */
#include <stdio.h>
#include <string.h>

#include "purr_rdterm.h"
#include "testkit.h"

static int info(void *ctx, const char *key, char *out, size_t cap)
{
    (void)ctx;
    if (strcmp(key, "version") == 0) {
        snprintf(out, cap, "PURR OS Mini 1.2.0");
        return 0;
    }
    if (strcmp(key, "wifi") == 0) {
        snprintf(out, cap, "home-net");
        return 0;
    }
    return -1;
}

static void test_frames(void)
{
    uint8_t b[256];
    char u[32], p[80], t[256];
    int n = purr_rdt_login_put("admin", "s3cret pass", b, sizeof(b));
    CHECK(n > 0);
    CHECK_EQ(purr_rdt_login_get(b, n, u, sizeof(u), p, sizeof(p)), 0);
    CHECK(strcmp(u, "admin") == 0 && strcmp(p, "s3cret pass") == 0);
    CHECK_EQ(purr_rdt_login_put("", "x", b, sizeof(b)), -1);
    CHECK_EQ(purr_rdt_login_put("a", "", b, sizeof(b)), -1);
    CHECK_EQ(purr_rdt_login_put("abcdefghijklmnopqrstuvwxyz", "x", b, sizeof(b)), -1);        /* a name over 23 bytes */
    CHECK_EQ(purr_rdt_login_put("admin", "pw", b, 4), -1);                                      /* short buffer */
    n = purr_rdt_login_put("admin", "pw", b, sizeof(b));
    CHECK_EQ(purr_rdt_login_get(b, n - 1, u, sizeof(u), p, sizeof(p)), -1);                    /* cut short */
    b[1] = 200;
    CHECK_EQ(purr_rdt_login_get(b, n, u, sizeof(u), p, sizeof(p)), -1);                        /* a length that does not fit */
    n = purr_rdt_login_put("ad min", "pw", b, sizeof(b));
    CHECK_EQ(purr_rdt_login_get(b, n, u, sizeof(u), p, sizeof(p)), -1);                        /* a space in a name */

    n = purr_rdt_text_put(PURR_RDT_LINE, "ls /home", b, sizeof(b));
    CHECK_EQ(n, 9);
    CHECK_EQ(purr_rdt_text_get(PURR_RDT_LINE, b, n, t, sizeof(t)), 0);
    CHECK(strcmp(t, "ls /home") == 0);
    CHECK_EQ(purr_rdt_text_get(PURR_RDT_OUT, b, n, t, sizeof(t)), -1);                          /* the wrong kind */
    char big[300];
    memset(big, 'a', sizeof(big));
    big[250] = '\0';
    CHECK_EQ(purr_rdt_text_put(PURR_RDT_OUT, big, b, sizeof(b)), -1);                           /* more than 200 */
    uint8_t esc[] = {PURR_RDT_OUT, 'o', 0x1B, '[', '2', 'J', 'k', '\r', '\n', 0x07, 'x'};
    CHECK_EQ(purr_rdt_text_get(PURR_RDT_OUT, esc, sizeof(esc), t, sizeof(t)), 0);
    CHECK(strcmp(t, "o[2Jkx") == 0);                                                             /* escape, CR, LF and bell are gone */

    int ok = -1, rc = 0;
    n = purr_rdt_result_put(1, "welcome", b, sizeof(b));
    CHECK_EQ(purr_rdt_result_get(b, n, &ok, t, sizeof(t)), 0);
    CHECK(ok == 1 && strcmp(t, "welcome") == 0);
    b[1] = 2;
    CHECK_EQ(purr_rdt_result_get(b, n, &ok, t, sizeof(t)), -1);
    n = purr_rdt_done_put(-3, b, sizeof(b));
    CHECK_EQ(purr_rdt_done_get(b, n, &rc), 0);
    CHECK_EQ(rc, -3);
    n = purr_rdt_done_put(1000, b, sizeof(b));
    purr_rdt_done_get(b, n, &rc);
    CHECK_EQ(rc, 127);
    CHECK_EQ(purr_rdt_done_get(b, 3, &rc), -1);
}

static void test_screen(void)
{
    purr_rdt_screen_t s;
    purr_rdt_screen_init(&s);
    CHECK(strcmp(purr_rdt_screen_row(&s, 0), "") == 0);
    purr_rdt_screen_write(&s, "hello\nworld");
    CHECK(strcmp(purr_rdt_screen_row(&s, 0), "world") == 0);
    CHECK(strcmp(purr_rdt_screen_row(&s, 1), "hello") == 0);
    CHECK(strcmp(purr_rdt_screen_row(&s, 5), "") == 0);
    purr_rdt_screen_write(&s, "\x1B[31m red\r\n");
    CHECK(strcmp(purr_rdt_screen_row(&s, 1), "world[31m red") == 0);                             /* the escape byte is dropped, the rest is text */
    char longline[100];
    memset(longline, 'z', 90);
    longline[90] = '\0';
    purr_rdt_screen_write(&s, longline);
    CHECK_EQ(strlen(purr_rdt_screen_row(&s, 0)), 10);                                           /* 90 = 40 + 40 + 10: it wraps */
    CHECK_EQ(strlen(purr_rdt_screen_row(&s, 1)), 40);
    for (int i = 0; i < 200; i++) {
        purr_rdt_screen_write(&s, "line\n");
    }
    CHECK_EQ(s.count, PURR_RDT_ROWS);                                                           /* the history is bounded */
    CHECK(strcmp(purr_rdt_screen_row(&s, 1), "line") == 0);
    purr_rdt_screen_write(&s, "a\tb");
    CHECK(strcmp(purr_rdt_screen_row(&s, 0), "a b") == 0);
}

static void test_local(void)
{
    char o[256];
    CHECK_EQ(purr_rdt_local("help", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_DONE);
    CHECK(strstr(o, "connect") != NULL);
    CHECK_EQ(purr_rdt_local("  version  ", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_DONE);
    CHECK(strcmp(o, "PURR OS Mini 1.2.0\n") == 0);
    CHECK_EQ(purr_rdt_local("wifi", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_DONE);
    CHECK(strcmp(o, "home-net\n") == 0);
    CHECK_EQ(purr_rdt_local("ip", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_DONE);
    CHECK(strstr(o, "not known") != NULL);
    CHECK_EQ(purr_rdt_local("clear", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_CLEAR);
    CHECK_EQ(purr_rdt_local("connect", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_CONNECT);
    CHECK_EQ(purr_rdt_local("exit", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_EXIT);
    CHECK_EQ(purr_rdt_local("disconnect", 1, info, NULL, o, sizeof(o)), PURR_RDT_L_NOT_LOCAL);   /* with a shell open, only !commands are local */
    CHECK_EQ(purr_rdt_local("!disconnect", 1, info, NULL, o, sizeof(o)), PURR_RDT_L_DISCONNECT);
    CHECK_EQ(purr_rdt_local("ls /", 1, info, NULL, o, sizeof(o)), PURR_RDT_L_NOT_LOCAL);         /* goes to the host */
    CHECK_EQ(purr_rdt_local("!ls", 1, info, NULL, o, sizeof(o)), PURR_RDT_L_DONE);
    CHECK(strstr(o, "not a local command") != NULL);                                             /* a ! command that is not local is never sent on */
    CHECK_EQ(purr_rdt_local("ls /", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_DONE);              /* with no shell open an unknown line says so, runs nothing */
    CHECK(strstr(o, "not a local command") != NULL);
    CHECK_EQ(purr_rdt_local("version now", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_DONE);
    CHECK(strstr(o, "usage") != NULL);                                                           /* a typo never runs something else */
    CHECK_EQ(purr_rdt_local("", 0, info, NULL, o, sizeof(o)), PURR_RDT_L_DONE);
    CHECK(o[0] == '\0');
    char small[8];
    CHECK_EQ(purr_rdt_local("help", 0, info, NULL, small, sizeof(small)), PURR_RDT_L_DONE);       /* a short output buffer is cut, not overrun */
    CHECK(strlen(small) < sizeof(small));
}

int main(void)
{
    test_frames();
    test_screen();
    test_local();
    TK_DONE("test_rdterm");
}
