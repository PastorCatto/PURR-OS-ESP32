/* purr_catrt_audio.c - see purr_catrt_audio.h. A thin lease in front of the audio driver class (purr_audio_ops_t): the OS decides who may play and who may record; the driver
 * (a signed module: Modules/drivers/es8311_module.c) only moves the sound. One stream at a time. The codec's supply and amplifier are on only while a stream is open. */
#include "purr_catrt_audio.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "purr_app_abi.h"
#include "purr_audit.h"
#include "purr_audit_plat.h"
#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_catrt_power.h"
#include "purr_driver.h"
#include "purr_driver_class.h"
#include "purr_perm.h"

static const char *TAG = "audio";

#define DIR_NONE 0
#define DIR_PLAY 1
#define DIR_REC  2
#define MAX_FRAMES  8192          /* per call: 32 KB of stereo */
#define MAX_WAIT_MS 250           /* a blocked call never holds the lease longer than this, so a close from another task waits at most that */

static SemaphoreHandle_t s_mu;    /* the lease and the driver call in progress */
static SemaphoreHandle_t s_snap_mu;   /* guards the snapshot below, which the shell reads without waiting for s_mu */
static char s_holder[32];
static int s_dir, s_channels;
static char s_lost[32];           /* the app whose recording was ended: told on its next call */
static char s_snap_app[32];
static int s_snap_dir;
static unsigned s_rec_opened, s_rec_refused;

static const purr_audio_ops_t *audio_ops(void **h)
{
    const purr_audio_ops_t *ops = purr_class_ops(PURR_DRV_CLASS_AUDIO, h);
    return (ops != NULL && ops->version >= 1) ? ops : NULL;
}

static void lock(void) { xSemaphoreTake(s_mu, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mu); }

static void snapshot(void)
{
    xSemaphoreTake(s_snap_mu, portMAX_DELAY);
    strlcpy(s_snap_app, s_holder, sizeof(s_snap_app));
    s_snap_dir = s_dir;
    xSemaphoreGive(s_snap_mu);
}

/* Ends the stream (s_mu held). */
static void end_stream(void)
{
    void *h;
    const purr_audio_ops_t *ops = audio_ops(&h);
    if (ops != NULL && s_dir != DIR_NONE) {
        ops->close(h);
    }
    if (s_dir == DIR_REC && purr_audit_active()) {
        purr_audit_mic(purr_audit_plat_ms(), s_holder, PURR_PERM_MIC, 0, purr_audit_plat_flags(s_holder));
    }
    s_holder[0] = '\0';
    s_dir = DIR_NONE;
    snapshot();
}

void purr_catrt_audio_revoke(const char *app, int recording)
{
    if (s_mu == NULL) {
        return;
    }
    lock();
    if (strcmp(s_holder, app) == 0 && s_dir == (recording ? DIR_REC : DIR_PLAY)) {
        strlcpy(s_lost, s_holder, sizeof(s_lost));
        end_stream();
    }
    unlock();
}

static int app_in_front(const char *app)
{
    purr_catrt_slot_info_t si;
    int slot = purr_catrt_slot_of(app);
    return slot >= 0 && purr_catrt_slot_info(slot, &si) == 0 && si.foreground;
}

/* The holder is gone when its app is no longer running; a recording also ends when its app leaves the front (s_mu held). */
static void reap(void)
{
    if (s_holder[0] == '\0') {
        return;
    }
    if (purr_catrt_slot_of(s_holder) < 0) {
        ESP_LOGI(TAG, "%s stopped with the stream open: closed", s_holder);
        end_stream();
    } else if (s_dir == DIR_REC && !app_in_front(s_holder)) {
        ESP_LOGW(TAG, "%s left the front while recording: the recording is ended", s_holder);
        strlcpy(s_lost, s_holder, sizeof(s_lost));
        end_stream();
    }
}

static int gate(int perm, char *app, size_t cap)
{
    if (purr_catrt_caller(app, cap) < 0) {
        return PURR_AUDIO_BAD;
    }
    int g = purr_catrt_perm_gate(perm);
    if (g != 0) {
        return g == PURR_POWER_ASK ? PURR_AUDIO_ASK : PURR_AUDIO_DENIED;
    }
    return 0;
}

static int cc_audio_count(void)
{
    void *h;
    const purr_audio_ops_t *ops = audio_ops(&h);
    return ops != NULL && (ops->caps & PURR_AUDIO_CAP_PLAY) ? 1 : 0;
}

static int cc_mic_count(void)
{
    void *h;
    const purr_audio_ops_t *ops = audio_ops(&h);
    return ops != NULL && (ops->caps & PURR_AUDIO_CAP_CAPTURE) ? 1 : 0;
}

/* Common to both opens: the permission is already settled; take the lease and start the codec. */
static int open_stream(const char *app, int dir, uint32_t rate_hz, int channels)
{
    void *h;
    const purr_audio_ops_t *ops = audio_ops(&h);
    uint32_t cap = dir == DIR_PLAY ? PURR_AUDIO_CAP_PLAY : PURR_AUDIO_CAP_CAPTURE;
    if (ops == NULL || !(ops->caps & cap)) {
        return PURR_AUDIO_NODEVICE;
    }
    lock();
    reap();
    if (s_holder[0] != '\0') {
        int mine = strcmp(s_holder, app) == 0;
        if (!mine) {
            unlock();
            return PURR_AUDIO_BUSY;
        }
        end_stream();                                   /* the same app opening again starts afresh */
    }
    int rc = ops->open(h, cap, rate_hz, channels);
    if (rc < 0) {
        unlock();
        return PURR_AUDIO_BAD;                          /* a rate or channel count the codec cannot do, or it did not answer */
    }
    strlcpy(s_holder, app, sizeof(s_holder));
    s_dir = dir;
    s_channels = channels;
    if (strcmp(s_lost, app) == 0) {
        s_lost[0] = '\0';
    }
    snapshot();
    unlock();
    return PURR_AUDIO_OK;
}

/* ---------------------------------------------------------------- audio */

static int cc_audio_open(uint32_t rate_hz, int channels)
{
    char app[32];
    int g = gate(PURR_PERM_AUDIO, app, sizeof(app));
    if (g != 0) {
        return g;
    }
    if (channels < 1 || channels > 2) {
        return PURR_AUDIO_BAD;
    }
    return open_stream(app, DIR_PLAY, rate_hz, channels);
}

/* 0 when the caller holds a stream of this direction, else the answer to give (s_mu held). */
static int holding(const char *app, int dir)
{
    reap();
    if (s_holder[0] != '\0' && strcmp(s_holder, app) == 0 && s_dir == dir) {
        return 0;
    }
    if (strcmp(s_lost, app) == 0) {
        return PURR_AUDIO_LOST;
    }
    return s_holder[0] != '\0' && strcmp(s_holder, app) != 0 ? PURR_AUDIO_BUSY : PURR_AUDIO_LOST;
}

static int cc_audio_write(const int16_t *pcm, uint32_t frames, uint32_t timeout_ms)
{
    char app[32];
    if (purr_catrt_caller(app, sizeof(app)) < 0 || pcm == NULL || frames == 0 || frames > MAX_FRAMES) {
        return PURR_AUDIO_BAD;
    }
    lock();
    int h_ok = holding(app, DIR_PLAY);
    if (h_ok != 0) {
        unlock();
        return h_ok;
    }
    if (!purr_catrt_ptr_ok(pcm, (size_t)frames * (size_t)s_channels * 2, 0)) {
        unlock();
        return -1;
    }
    void *h;
    const purr_audio_ops_t *ops = audio_ops(&h);
    int rc = ops != NULL ? ops->write(h, pcm, frames, timeout_ms > MAX_WAIT_MS ? MAX_WAIT_MS : timeout_ms) : PURR_AUDIO_NODEVICE;
    unlock();
    return rc < 0 ? PURR_AUDIO_BAD : rc;
}

static void cc_close(void)
{
    char app[32];
    if (purr_catrt_caller(app, sizeof(app)) < 0) {
        return;
    }
    lock();
    if (s_holder[0] != '\0' && strcmp(s_holder, app) == 0) {
        end_stream();
    }
    if (strcmp(s_lost, app) == 0) {
        s_lost[0] = '\0';
    }
    unlock();
}

static int cc_audio_volume(int percent)
{
    char app[32];
    if (purr_catrt_caller(app, sizeof(app)) < 0) {
        return PURR_AUDIO_BAD;
    }
    lock();
    int r = holding(app, DIR_PLAY);
    if (r != 0) {
        unlock();
        return r;
    }
    void *h;
    const purr_audio_ops_t *ops = audio_ops(&h);
    static int s_level = 60;
    if (ops != NULL && percent >= 0) {
        if (percent > 100) {
            percent = 100;
        }
        if (ops->set_volume(h, percent) == 0) {
            s_level = percent;
        }
    }
    unlock();
    return s_level;
}

/* ---------------------------------------------------------------- mic */

static int cc_mic_open(uint32_t rate_hz, int gain_db)
{
    char app[32];
    int g = gate(PURR_PERM_MIC, app, sizeof(app));
    if (g != 0) {
        if (g == PURR_AUDIO_DENIED) {
            s_rec_refused++;
            if (purr_audit_active()) {
                purr_audit_mic(purr_audit_plat_ms(), app, PURR_PERM_MIC, -1, purr_audit_plat_flags(app));
            }
        }
        return g;
    }
    if (!app_in_front(app)) {
        s_rec_refused++;
        if (purr_audit_active()) {
            purr_audit_mic(purr_audit_plat_ms(), app, PURR_PERM_MIC, -1, purr_audit_plat_flags(app));
        }
        return PURR_AUDIO_BACKGROUND;
    }
    void *h;
    const purr_audio_ops_t *ops = audio_ops(&h);
    if (ops == NULL || !(ops->caps & PURR_AUDIO_CAP_CAPTURE)) {
        return PURR_AUDIO_NODEVICE;
    }
    if (ops->set_mic_gain != NULL) {
        ops->set_mic_gain(h, gain_db);
    }
    int rc = open_stream(app, DIR_REC, rate_hz, 1);
    if (rc == PURR_AUDIO_OK) {
        purr_catrt_perm_use(PURR_PERM_MIC);             /* a grant for one use is spent here, as the recording starts */
        s_rec_opened++;
        if (purr_audit_active()) {
            purr_audit_mic(purr_audit_plat_ms(), app, PURR_PERM_MIC, 1, purr_audit_plat_flags(app));
        }
        ESP_LOGI(TAG, "%s is recording at %u Hz", app, (unsigned)rate_hz);
    }
    return rc;
}

static int cc_mic_read(int16_t *pcm, uint32_t frames, uint32_t timeout_ms)
{
    char app[32];
    if (purr_catrt_caller(app, sizeof(app)) < 0 || pcm == NULL || frames == 0 || frames > MAX_FRAMES) {
        return PURR_AUDIO_BAD;
    }
    if (!purr_catrt_ptr_ok(pcm, (size_t)frames * 2, 1)) {
        return -1;
    }
    lock();
    int h_ok = holding(app, DIR_REC);
    if (h_ok != 0) {
        unlock();
        return h_ok;
    }
    void *h;
    const purr_audio_ops_t *ops = audio_ops(&h);
    int rc = ops != NULL ? ops->read(h, pcm, frames, timeout_ms > MAX_WAIT_MS ? MAX_WAIT_MS : timeout_ms) : PURR_AUDIO_NODEVICE;
    unlock();
    return rc < 0 ? PURR_AUDIO_BAD : rc;
}

static const purr_cc_audio_t s_cc_audio = {.version = 1, .count = cc_audio_count, .open = cc_audio_open, .write = cc_audio_write, .close = cc_close,
                                           .volume = cc_audio_volume};
static const purr_cc_mic_t s_cc_mic = {.version = 1, .count = cc_mic_count, .open = cc_mic_open, .read = cc_mic_read, .close = cc_close};

void purr_catrt_audio_init(void)
{
    if (s_mu == NULL) {
        s_mu = xSemaphoreCreateMutex();
        s_snap_mu = xSemaphoreCreateMutex();
    }
    purr_catrt_set_audio(&s_cc_audio);
    purr_catrt_set_mic(&s_cc_mic);
}

int purr_mic_dev_active(char *app, unsigned cap)
{
    if (s_snap_mu == NULL) {
        return 0;
    }
    xSemaphoreTake(s_snap_mu, portMAX_DELAY);
    int on = s_snap_dir == DIR_REC;
    if (on && app != NULL && cap > 0) {
        strlcpy(app, s_snap_app, cap);
    }
    xSemaphoreGive(s_snap_mu);
    return on;
}

int purr_audio_dev_busy(void)
{
    if (s_snap_mu == NULL) {
        return 0;
    }
    xSemaphoreTake(s_snap_mu, portMAX_DELAY);
    int on = s_snap_dir != DIR_NONE;
    xSemaphoreGive(s_snap_mu);
    return on;
}

void purr_mic_dev_stats(unsigned *opened, unsigned *refused)
{
    if (opened != NULL) {
        *opened = s_rec_opened;
    }
    if (refused != NULL) {
        *refused = s_rec_refused;
    }
}
