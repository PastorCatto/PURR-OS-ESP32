/*
 * purr_testdbg.c: full debug access over USB for TEST builds only (owner's allowance, 2026-12-18).
 *
 * A line console on the USB serial port (the same wire as the log) that needs no sign-in and has READ AND WRITE reach: memory, files, tasks, any shell
 * command. It exists so Claude can look at a device on the bench (free RAM, boot timing, what a file holds) instead of guessing from the boot log.
 *
 * IT MUST NEVER SHIP. It is compiled only when CONFIG_PURR_TEST_DEBUG is on (off by default, in no sdkconfig defaults file), the image carries the marker
 * string below, and `purrstrap coreos package-component` and tools/release/make_release_json.py refuse any image or file that contains it. The device
 * logs a TEST BUILD warning at every start. Do not enable it on a build for a DEV_LOCKED device.
 *
 * Commands (one per line, numbers decimal or 0x): help, mem, tasks, ls PATH, cat PATH, hex PATH, put PATH TEXT, putx PATH HEX, rm PATH, mkdir PATH, mv A B,
 * peek ADDR N, poke ADDR HEX, sh LINE (runs a shell command), reset.
 */
#include "sdkconfig.h"

#if CONFIG_PURR_TEST_DEBUG

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "commands.h"
#include "purr_cli.h"
#include "purr_kernel_table.h"

const char purr_test_debug_marker[] __attribute__((used)) = "PURR-TEST-DEBUG-BUILD-NEVER-SHIP";

static void out(const char *s)
{
    write(fileno(stdout), s, strlen(s));
}

static void outf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void outf(const char *fmt, ...)
{
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(b) - 1) {
        n = sizeof(b) - 1;
    }
    write(fileno(stdout), b, (size_t)n);
}

static void cli_put(void *ctx, char c)
{
    (void)ctx;
    write(fileno(stdout), &c, 1);
    if (c == '\n') {
        write(fileno(stdout), "\r", 1);
    }
}

static int hexval(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static void list_cb(void *ctx, const char *name, int is_dir, uint32_t size)
{
    (void)ctx;
    outf("%s%s  %u\r\n", name, is_dir ? "/" : "", (unsigned)size);
}

typedef struct {
    int hex;
    uint32_t total;
} cat_t;

static int cat_cb(void *ctx, const void *data, uint32_t len)
{
    cat_t *c = ctx;
    const uint8_t *p = data;
    for (uint32_t i = 0; i < len && c->total < 4096; i++, c->total++) {
        if (c->hex) {
            outf("%02x", p[i]);
        } else {
            char ch = (char)p[i];
            cli_put(NULL, (ch >= 32 && ch < 127) || ch == '\n' ? ch : '.');
        }
    }
    return 0;
}

static void tasks(void)
{
    static TaskStatus_t st[40];
    UBaseType_t n = uxTaskGetSystemState(st, 40, NULL);
    for (UBaseType_t i = 0; i < n; i++) {
        outf("%-14s prio %2u stack-left %5u\r\n", st[i].pcTaskName, (unsigned)st[i].uxCurrentPriority, (unsigned)st[i].usStackHighWaterMark * 4u);
    }
}

static void run(char *line)
{
    char *a[4] = {0};
    int n = 0;
    char *p = line;
    while (n < 3 && *p) {                                /* the first three words; the rest of the line stays in a[3] */
        while (*p == ' ') {
            p++;
        }
        if (!*p) {
            break;
        }
        a[n++] = p;
        while (*p && *p != ' ') {
            p++;
        }
        if (*p) {
            *p++ = '\0';
        }
    }
    while (*p == ' ') {
        p++;
    }
    a[3] = p;
    const purr_kernel_table_t *k = purr_kernel_table();
    const char *c = a[0];
    if (c == NULL) {
        return;
    }
    if (!strcmp(c, "help")) {
        out("mem tasks ls cat hex put putx rm mkdir mv peek poke sh reset\r\n");
    } else if (!strcmp(c, "mem")) {
        outf("internal free %u largest %u min-ever %u | psram free %u\r\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    } else if (!strcmp(c, "tasks")) {
        tasks();
    } else if (!strcmp(c, "ls") && a[1]) {
        outf("= %d\r\n", k->fs_list(a[1], list_cb, NULL));
    } else if ((!strcmp(c, "cat") || !strcmp(c, "hex")) && a[1]) {
        cat_t ct = {.hex = c[0] == 'h'};
        int e = k->fs_read(a[1], cat_cb, &ct);
        outf("\r\n= %d (%u bytes shown)\r\n", e, (unsigned)ct.total);
    } else if (!strcmp(c, "put") && a[1]) {
        const char *t = a[2] ? a[2] : "";
        char buf[160];
        snprintf(buf, sizeof(buf), "%s%s%s", t, a[3][0] ? " " : "", a[3]);
        outf("= %d\r\n", k->fs_write(a[1], buf, (uint32_t)strlen(buf)));
    } else if (!strcmp(c, "putx") && a[1] && a[2]) {
        uint8_t buf[80];
        uint32_t m = 0;
        for (const char *h = a[2]; h[0] && h[1] && m < sizeof(buf); h += 2, m++) {
            int hi = hexval(h[0]), lo = hexval(h[1]);
            if (hi < 0 || lo < 0) {
                break;
            }
            buf[m] = (uint8_t)(hi * 16 + lo);
        }
        outf("= %d (%u bytes)\r\n", k->fs_write(a[1], buf, m), (unsigned)m);
    } else if (!strcmp(c, "rm") && a[1]) {
        outf("= %d\r\n", k->fs_remove(a[1]));
    } else if (!strcmp(c, "mkdir") && a[1]) {
        outf("= %d\r\n", k->fs_mkdir(a[1]));
    } else if (!strcmp(c, "mv") && a[1] && a[2]) {
        outf("= %d\r\n", k->fs_rename(a[1], a[2]));
    } else if (!strcmp(c, "peek") && a[1]) {
        const uint8_t *m = (const uint8_t *)(uintptr_t)strtoul(a[1], NULL, 0);
        int cnt = a[2] ? (int)strtoul(a[2], NULL, 0) : 16;
        for (int i = 0; i < cnt && i < 256; i++) {
            outf("%02x", m[i]);
        }
        out("\r\n");
    } else if (!strcmp(c, "poke") && a[1] && a[2]) {
        uint8_t *m = (uint8_t *)(uintptr_t)strtoul(a[1], NULL, 0);
        int w = 0;
        for (const char *h = a[2]; h[0] && h[1]; h += 2, w++) {
            m[w] = (uint8_t)(hexval(h[0]) * 16 + hexval(h[1]));
        }
        outf("wrote %d\r\n", w);
    } else if (!strcmp(c, "sh")) {
        static purr_cli_t cli;
        int cn;
        const purr_cmd_t *cmds = purr_commands(&cn);
        purr_cli_init(&cli, cmds, cn, cli_put, NULL, "");
        char cmd[160];
        snprintf(cmd, sizeof(cmd), "%s%s%s%s%s", a[1] ? a[1] : "", a[2] ? " " : "", a[2] ? a[2] : "", a[3][0] ? " " : "", a[3]);
        outf("= %d\r\n", purr_cli_run(&cli, cmd));
    } else if (!strcmp(c, "reset")) {
        out("resetting\r\n");
        esp_restart();
    } else {
        outf("? %s (help)\r\n", c);
    }
}

static void testdbg_task(void *arg)
{
    (void)arg;
    out("\r\nTESTDBG ready\r\n> ");
    char line[200];
    int n = 0;
    for (;;) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(fileno(stdin), &r);
        struct timeval tv = {.tv_sec = 0, .tv_usec = 100000};
        char ch;
        if (select(fileno(stdin) + 1, &r, NULL, NULL, &tv) <= 0 || read(fileno(stdin), &ch, 1) != 1) {
            vTaskDelay(pdMS_TO_TICKS(20));                  /* the serial driver's select does not always block: always yield */
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            if (n > 0) {
                line[n] = '\0';
                out("\r\n");
                run(line);
                n = 0;
            }
            out("> ");
        } else if (n < (int)sizeof(line) - 1 && ch >= 32 && ch < 127) {
            line[n++] = ch;
        }
    }
}

void purr_testdbg_start(void)
{
    ESP_LOGW("testdbg", "TEST BUILD: full debug access over USB is ON. This image must never be released. [%s]", purr_test_debug_marker);   /* the use keeps the marker in the image */
    xTaskCreate(testdbg_task, "testdbg", 4096, NULL, 2, NULL);
}

#endif
