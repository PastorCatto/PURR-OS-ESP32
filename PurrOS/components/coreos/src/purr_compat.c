/* purr_compat: see purr_compat.h. */
#include "purr_compat.h"
#include <stdio.h>
#include <string.h>
#include "purr_runtime.h"

static uint32_t s_abi[4];
static struct { char name[16]; uint32_t min_version, count; } s_note[PURR_COMPAT_NOTES];
static uint32_t s_note_lost;                           /* asks that did not fit in the table */

int purr_compat_app(const purr_app_table_t *t1, purr_compat_app_t *out)
{
    if (!t1 || !out) {
        return -1;
    }
    uint32_t abi = t1->abi_version;
    if (abi < PURR_COMPAT_APP_ABI_FLOOR || abi > PURR_APP_ABI_VERSION_3) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->abi = (uint8_t)abi;
    if (abi == PURR_APP_ABI_VERSION_3) {
        out->t3 = (const purr_app_table3_t *)t1;
        out->t2 = out->t3->base;                       /* the v2 part: the lifecycle goes on as for any v2 app */
    } else if (abi == PURR_APP_ABI_VERSION_2) {
        out->t2 = *(const purr_app_table2_t *)t1;
    } else {
        out->t2.base = *t1;                            /* ABI 1: create and destroy only, runs to completion on its own task */
        out->t2.kind = PURR_APP_KIND_COMMAND_LINE;
        out->t2.memory_needed = PURR_COMPAT_V1_MEMORY;
    }
    s_abi[abi]++;
    return 0;
}

void purr_compat_note_catcall(const char *name, uint32_t min_version)
{
    if (!name) {
        return;
    }
    for (int i = 0; i < PURR_COMPAT_NOTES; i++) {
        if (s_note[i].count && s_note[i].min_version == min_version && strncmp(s_note[i].name, name, sizeof(s_note[i].name) - 1) == 0) {
            s_note[i].count++;
            return;
        }
    }
    for (int i = 0; i < PURR_COMPAT_NOTES; i++) {
        if (s_note[i].count == 0) {
            snprintf(s_note[i].name, sizeof(s_note[i].name), "%.*s", (int)sizeof(s_note[i].name) - 1, name);
            s_note[i].min_version = min_version;
            s_note[i].count = 1;
            return;
        }
    }
    s_note_lost++;
}

uint32_t purr_compat_abi_count(uint8_t abi)
{
    return abi >= 1 && abi <= 3 ? s_abi[abi] : 0;
}

size_t purr_compat_report(char *buf, size_t cap)
{
    if (!buf || cap == 0) {
        return 0;
    }
    size_t n = 0;
    buf[0] = 0;
#define ADD(...) do { if (n < cap) { int w = snprintf(buf + n, cap - n, __VA_ARGS__); if (w > 0) n = (n + (size_t)w < cap) ? n + (size_t)w : cap - 1; } } while (0)
    for (int a = 1; a <= 3; a++) {
        if (s_abi[a]) {
            ADD("app ABI %d: %u app(s)%s\n", a, (unsigned)s_abi[a], a < 3 ? " (older)" : "");
        }
    }
    for (int i = 0; i < PURR_COMPAT_NOTES; i++) {
        if (s_note[i].count) {
            ADD("catcall %s v%u: asked %u time(s)\n", s_note[i].name, (unsigned)s_note[i].min_version, (unsigned)s_note[i].count);
        }
    }
    if (s_note_lost) {
        ADD("(%u catcall ask(s) not counted: table full)\n", (unsigned)s_note_lost);
    }
#undef ADD
    return n;
}

void purr_compat_reset(void)
{
    memset(s_abi, 0, sizeof(s_abi));
    memset(s_note, 0, sizeof(s_note));
    s_note_lost = 0;
}
