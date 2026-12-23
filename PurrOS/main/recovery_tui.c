/* recovery_tui.c - KittenOS's recovery screens as the text UI (plan1.md D26): purr_kitten.c over the same jobs recovery_app.c runs. Built instead of the LVGL app
 * when PURR_TUI_RECOVERY is on; the job bodies below are copies of recovery_app.c's, to be folded into one file when the LVGL app goes. */
#include "recovery_app.h"

#include "sdkconfig.h"

#if CONFIG_PURR_PROFILE_RECOVERY && CONFIG_PURR_BOARD_COLOR_LCD && CONFIG_PURR_TUI_RECOVERY

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "login.h"
#include "oobe_job.h"
#include "purr_abi.h"
#include "purr_cfg.h"
#include "purr_cfgstore.h"
#include "purr_kernel.h"
#include "purr_kitten.h"
#include "purr_reason.h"
#include "purr_recovery_src.h"
#include "purr_trust_os.h"
#include "purr_tui_dev.h"
#include "purr_users.h"

static const char *TAG = "recovery-tui";

static oobe_job_t *s_job;
static uint16_t s_reasons;
static int s_open;                          /* damaged system, or no accounts: reinstalling and erasing need no password */
static int s_source;

static int set_flags(uint32_t set)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return -1;
    }
    cfg.flags |= set;
    return purr_cfg_store(&fl, &cfg);
}

static int wipe_partition(oobe_job_t *job, const char *label, esp_partition_subtype_t sub, int from, int to)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, sub, label);
    if (p == NULL) {
        return -1;
    }
    const uint32_t step = 0x10000;
    for (uint32_t off = 0; off < p->size; off += step) {
        uint32_t n = p->size - off < step ? p->size - off : step;
        if (esp_partition_erase_range(p, off, (n + 0xFFF) & ~0xFFFu) != ESP_OK) {
            return -1;
        }
        oobe_job_report(job, NULL, from + (int)((uint64_t)(to - from) * (off + n) / p->size));
    }
    return 0;
}

static int job_reinstall(oobe_job_t *job, void *arg)
{
    int erase = (int)(intptr_t)arg;
    if (erase) {
        oobe_job_report(job, "Erasing everything...", 0);
        if (wipe_partition(job, "root", (esp_partition_subtype_t)0x83, 0, 900) != 0) {
            oobe_job_abort(job, "Couldn't erase the storage. Nothing was reinstalled.");
        }
    }
    oobe_job_report(job, "Getting ready to reinstall...", 950);
    if (set_flags(PURR_CFGF_BAD_KERNEL | PURR_CFGF_BAD_KITTENOS | PURR_CFGF_FORCE_LOADER | PURR_CFGF_AUTO_REINSTALL | (erase ? PURR_CFGF_FRESH : 0)) != 0) {
        oobe_job_abort(job, "Couldn't ask for the reinstall.");
    }
    oobe_job_report(job, "Restarting...", 1000);
    return 0;
}

static int job_weaken(oobe_job_t *job, void *arg)
{
    int wipe = (int)(intptr_t)arg;
    if (wipe) {
        oobe_job_report(job, "Erasing your data first...", 0);
        if (wipe_partition(job, "root", (esp_partition_subtype_t)0x83, 0, 900) != 0) {
            oobe_job_abort(job, "Couldn't erase the storage, so security was not changed.");
        }
        wipe_partition(job, "netrec", (esp_partition_subtype_t)0x41, 900, 950);
        set_flags(PURR_CFGF_FRESH);
    }
    oobe_job_report(job, "Changing security...", 950);
    int r = purr_secure_set_dev(1);
    if (r == -2) {
        oobe_job_abort(job, "This device's signed policy doesn't allow that.");
    }
    if (r != 0) {
        oobe_job_abort(job, "Couldn't change the security setting.");
    }
    oobe_job_report(job, "Restarting...", 1000);
    return 0;
}

static int job_restore_security(oobe_job_t *job, void *arg)
{
    (void)arg;
    if (purr_secure_set_dev(0) != 0) {
        oobe_job_abort(job, "Couldn't change the security setting.");
    }
    oobe_job_report(job, "Restarting...", 1000);
    return 0;
}

static void restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(2500));
    esp_restart();
}

/* ---- the screens' calls */

static const char *k_reason(void *c)
{
    static char text[48];
    const char *lines[1];
    (void)c;
    if (s_reasons != 0 && purr_reason_lines(s_reasons, lines, 1) > 0) {
        snprintf(text, sizeof(text), "%s", lines[0]);
        return text;
    }
    return NULL;
}
static int k_gate_open(void *c) { (void)c; return s_open; }
static int k_check_admin(void *c, const char *user, const char *pass)
{
    (void)c;
    uint32_t wait = 0;
    return purr_login_elevate(user, pass, &wait) == PURR_LOGIN_OK ? 0 : 1;      /* a PBKDF2 hash: the screen waits a moment */
}
static int k_hardened(void *c) { (void)c; return purr_secure_dev_locked(); }
static int k_dev_mode(void *c)
{
    purr_secure_status_t st;
    (void)c;
    purr_secure_status(&st);
    return st.dev_now;
}
static int k_get_source(void *c) { (void)c; return s_source; }
static void k_set_source(void *c, int s) { (void)c; s_source = s; }                     /* remembered for this session; the install path does not read it yet */
static int k_dev_allowed(void *c) { (void)c; return 0; }
/* The update channels (purr_channel.h): stable always, beta and edge with developer mode. The row's number is the channel's. */
static int k_versions(void *c, char (*out)[24], int max, int *cur)
{
    (void)c;
    int dev = purr_recovery_channel_dev(), n = 0;
    for (int ch = PURR_CHANNEL_STABLE; ch < PURR_CHANNEL_COUNT && n < max; ch++) {
        if (purr_channel_allowed(ch, dev)) {
            snprintf(out[n++], 24, "Latest %s", purr_channel_name(ch));
        }
    }
    *cur = purr_recovery_channel();
    return n;
}
static void k_set_version(void *c, int i) { (void)c; purr_recovery_set_channel(i); }
static int k_sd_list(void *c, const char *path, purr_kt_dirent_t *out, int max) { (void)c; (void)path; (void)out; (void)max; return -1; }   /* no SD driver yet */
static int k_log_line(void *c, int i, char *out, size_t cap)
{
    (void)c;
    if (i != 0) {
        return 0;
    }
    snprintf(out, cap, "The recovery log is on the serial port.");
    return 1;
}
static int k_job_start(void *c, purr_kt_job_t kind)
{
    (void)c;
    switch (kind) {
    case PURR_KT_JOB_REINSTALL_KEEP:
    case PURR_KT_JOB_REPAIR: return oobe_job_start_stack(s_job, job_reinstall, (void *)(intptr_t)0, OOBE_STACK_SMALL);   /* repair is a reinstall that keeps the files, for now */
    case PURR_KT_JOB_WIPE: return oobe_job_start_stack(s_job, job_reinstall, (void *)(intptr_t)1, OOBE_STACK_SMALL);
    case PURR_KT_JOB_DEV_ON_WIPE: return oobe_job_start_stack(s_job, job_weaken, (void *)(intptr_t)1, OOBE_STACK_SMALL);
    case PURR_KT_JOB_DEV_ON_KEEP: return oobe_job_start_stack(s_job, job_weaken, (void *)(intptr_t)0, OOBE_STACK_SMALL);
    case PURR_KT_JOB_DEV_OFF: return oobe_job_start_stack(s_job, job_restore_security, NULL, OOBE_STACK_SMALL);
    }
    return -1;
}
static int k_job_poll(void *c, purr_kt_job_t kind, char *msg, size_t cap, int *pm)
{
    (void)c;
    (void)kind;
    return oobe_job_poll(s_job, msg, cap, pm);
}
static void k_reboot(void *c)
{
    (void)c;
    xTaskCreatePinnedToCore(restart_task, "restart", 2048, NULL, 3, NULL, 0);
}

static const purr_kitten_ops_t k_ops = {k_reason, k_gate_open, k_check_admin, k_hardened, k_dev_mode, k_get_source, k_set_source, k_dev_allowed, k_versions,
                                        k_set_version, k_sd_list, k_log_line, k_job_start, k_job_poll, k_reboot};

/* The Wi-Fi pages: KittenOS has no Wi-Fi jobs of its own in this image, so they start nothing (Broken Kitty, the loader, owns the network restore). */
static const char *n_reason(void *c) { (void)c; return NULL; }
static int n_wired(void *c) { (void)c; return 0; }
static void n_sd(void *c, purr_bk_sd_t *o) { (void)c; memset(o, 0, sizeof(*o)); }
static purr_bk_lock_t n_lock(void *c) { (void)c; return PURR_BK_LOCK_NONE; }
static int n_scan(void *c, purr_bk_ap_t *o, int max) { (void)c; (void)o; (void)max; return 0; }
static int n_start(void *c, purr_bk_job_t k, const char *a, const char *b) { (void)c; (void)k; (void)a; (void)b; return -1; }
static int n_poll(void *c, purr_bk_job_t k, char *m, size_t cap, int *pm) { (void)c; (void)k; (void)m; (void)cap; (void)pm; return 1; }
static void n_none(void *c) { (void)c; }
static const purr_bk_ops_t k_net_ops = {n_reason, n_wired, n_sd, n_lock, n_scan, n_start, n_poll, n_none, n_none};

static purr_kitten_t s_kt;

static void kt_draw(void *c, purr_tui_t *t) { purr_kitten_draw(c, t); }
static void kt_event(void *c, const purr_tui_event_t *ev) { purr_kitten_event(c, ev); }
static void kt_tick(void *c, uint32_t dt) { purr_kitten_tick(c, dt); }

static void kt_task(void *arg)
{
    (void)arg;
    static const purr_tui_dev_screen_t scr = {kt_draw, kt_event, kt_tick, NULL, &s_kt};
    purr_tui_dev_run(&scr);
    vTaskDelete(NULL);
}

int recovery_app_start(void)
{
    purr_handoff_t hand;
    s_reasons = purr_kernel_handoff(&hand) == 0 ? hand.recovery_reasons : 0;
    s_job = oobe_job_new();
    s_open = recovery_gate_open_for(s_reasons) || !purr_login_has_accounts();
    purr_login_kitten();
    if (purr_tui_dev_open(0) != 0) {
        return -1;
    }
    purr_kitten_init(&s_kt, &k_ops, &s_kt, &k_net_ops, &s_kt, &purr_bk_style_dos, purr_tui_dev_cols(), purr_tui_dev_rows(), purr_tui_dev_small());
    ESP_LOGI(TAG, "KittenOS recovery (text UI): reasons 0x%x, erase gate %s", (unsigned)s_reasons, s_open ? "open" : "closed");
    if (xTaskCreatePinnedToCore(kt_task, "kt-ui", 8192, NULL, 4, NULL, 1) != pdPASS) {
        return -1;
    }
    oobe_job_host_run();                    /* the main task runs the install-sized jobs */
}

#endif
