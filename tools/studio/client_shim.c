/* client_shim.c - the Studio app's logic (PurrOS/main/studio/purr_studio_app.c) as a library a test drives with ctypes. Host test only. */
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "purr_studio_app.h"

static purr_st_app_t s_app;
static uint8_t s_in[PURR_ST_MAX_IN + 1];

void shim_init(int (*seal)(void *, const uint8_t *, size_t, uint8_t *, size_t), int (*open_)(void *, const uint8_t *, size_t, uint8_t *, size_t),
               int (*send_)(void *, const uint8_t *, size_t))
{
    purr_st_io_t io = {seal, open_, send_, NULL};
    purr_st_app_init(&s_app, &io, s_in, sizeof(s_in));
}

int shim_connected(uint32_t now) { return purr_st_app_connected(&s_app, now); }
int shim_feed(const uint8_t *d, size_t n, uint32_t now) { return purr_st_app_feed(&s_app, d, n, now); }
int shim_tick(uint32_t now) { return purr_st_app_tick(&s_app, now); }
void shim_dropped(void) { purr_st_app_dropped(&s_app, "test"); }
int shim_pull(void) { return purr_st_app_pull(&s_app); }
int shim_cancel(void) { return purr_st_app_cancel(&s_app); }
int shim_build_system(const char *board, unsigned parts, const char *version, const char *pass, const char *dev_pass)
{
    return purr_st_app_build_system(&s_app, board, parts, version, pass, dev_pass);
}
int shim_build_app(const char *app, const char *pass) { return purr_st_app_build_app(&s_app, app, pass); }

/* What the screens would show, as JSON text (the caller frees it with shim_free). */
char *shim_state(void)
{
    const purr_st_view_t *v = &s_app.view;
    const purr_st_flow_t *f = &s_app.flow;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "ready", v->ready);
    cJSON_AddNumberToObject(o, "have_status", v->have_status);
    cJSON_AddStringToObject(o, "host", v->host);
    cJSON_AddStringToObject(o, "computer", v->computer);
    cJSON_AddStringToObject(o, "branch", v->branch);
    cJSON_AddStringToObject(o, "commit", v->commit);
    cJSON_AddNumberToObject(o, "behind", v->behind);
    cJSON_AddStringToObject(o, "error", v->error);
    cJSON_AddStringToObject(o, "pulled", v->pulled);
    cJSON_AddStringToObject(o, "keys_dir", v->keys_dir);
    cJSON_AddNumberToObject(o, "prog_done", v->prog_done);
    cJSON_AddNumberToObject(o, "prog_total", v->prog_total);
    cJSON *apps = cJSON_AddArrayToObject(o, "apps"), *boards = cJSON_AddArrayToObject(o, "boards");
    for (int i = 0; i < v->n_apps; i++) {
        cJSON_AddItemToArray(apps, cJSON_CreateString(v->apps[i]));
    }
    for (int i = 0; i < v->n_boards; i++) {
        cJSON_AddItemToArray(boards, cJSON_CreateString(v->boards[i]));
    }
    cJSON *keys = cJSON_AddArrayToObject(o, "keys");
    for (int i = 0; i < v->n_keys; i++) {
        cJSON *k = cJSON_CreateObject();
        cJSON_AddStringToObject(k, "name", v->keys[i].name);
        cJSON_AddNumberToObject(k, "id", v->keys[i].id);
        cJSON_AddStringToObject(k, "role", v->keys[i].role);
        cJSON_AddItemToArray(keys, k);
    }
    cJSON *lines = cJSON_AddArrayToObject(o, "lines");
    for (int i = 0; i < v->count; i++) {
        cJSON_AddItemToArray(lines, cJSON_CreateString(purr_st_line(v, i)));
    }
    int pass_empty = 1;
    for (size_t i = 0; i < sizeof(f->pass); i++) {
        pass_empty &= f->pass[i] == 0 && f->dev_pass[i] == 0;
    }
    cJSON_AddNumberToObject(o, "dev_pass_empty", f->dev_pass[0] == 0);
    cJSON_AddNumberToObject(o, "kind", f->kind);
    cJSON_AddNumberToObject(o, "phase", f->phase);
    cJSON_AddNumberToObject(o, "busy", purr_st_app_busy(&s_app));
    cJSON_AddNumberToObject(o, "job", f->job);
    cJSON_AddStringToObject(o, "title", f->title);
    cJSON_AddStringToObject(o, "outcome", f->outcome);
    cJSON_AddNumberToObject(o, "pass_empty", pass_empty);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

void shim_free(char *s) { free(s); }
