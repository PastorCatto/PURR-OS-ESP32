/* purr_node_update.c - a node's new system over the proximity link (plan9.md "Node updates"; the rules are purr_nodeupd.h's).
 *
 * The administrator, signed in to the node's command line, offers the package on the share channel. Its payload is written straight into the empty loader slot
 * (never the slot that is running), both signatures are checked over what is in the flash, and the node restarts into the loader slot once. The new system keeps
 * itself only when an administrator signs in to it: it then copies itself into the kernel slot. Anything else (it does not start, it hangs, nobody signs in in
 * time, power is cut) leaves the old system in the kernel slot, and the next start is the old system. */
#include "sdkconfig.h"

#if CONFIG_PURR_NODE_SERVICE_SESSION

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "commands.h"
#include "purr_abi.h"
#include "purr_cfg.h"
#include "purr_cfgstore.h"
#include "purr_crypto_mbedtls.h"
#include "purr_fs.h"
#include "purr_io.h"
#include "purr_keybag.h"
#include "purr_link.h"
#include "purr_node_update.h"
#include "purr_nodeupd.h"
#include "purr_px_pair.h"
#include "purr_share.h"
#include "purr_slot_trailer.h"
#include "purr_trust_os.h"
#include "purr_verify.h"

extern const purr_key_t purr_default_keys[];
extern const size_t purr_default_keys_count;

#if CONFIG_IDF_TARGET_ESP32S3
#define NODE_CHIP PURR_CHIP_ESP32S3
#else
#define NODE_CHIP PURR_CHIP_ESP32
#endif

/* The new system waits in the loader slot, so only a board whose image has no recovery loader takes updates this way */
#if CONFIG_PURR_BOARD_HELTEC_V3
#define SLOT_IS_FREE 1
#else
#define SLOT_IS_FREE 0
#endif

#define STATE_PATH "/etc/node-update"
#define SECTOR 4096u
#define MOVE_TRIES 3

static const char *TAG = "node-update";

static struct {
    int active;
    uint8_t peer[8];
    purr_nodeupd_rx_t rx;
    const esp_partition_t *slot;            /* the loader slot */
    uint32_t erased;                        /* bytes erased from its start */
    int checked;                            /* the headers were taken */
    int64_t last_us;
} s_rx;

static int s_trial;                         /* running on trial from the loader slot */
static esp_timer_handle_t s_trial_timer;    /* its own timer: it runs out even if the link never comes up */
static enum { TELL_NOTHING, TELL_ROLLED_BACK, TELL_KEPT } s_tell;    /* how an update ended, to be said at the next sign-in */
static char s_tell_version[PURR_VERSION_LEN + 1];
static volatile int s_working;              /* a worker checks or moves: nothing else is taken */
static uint8_t s_admin[8];                  /* who is told how the move went */

static void trial_over(void *arg)
{
    (void)arg;
    if (!s_working) {
        ESP_LOGW(TAG, "nobody signed in to this system in time: restarting into the old one");
        esp_restart();
    }
}

/* 1 when the trial's timer is running */
static int trial_arm(void)
{
    const esp_timer_create_args_t a = {.callback = trial_over, .name = "nodeupd"};
    if (s_trial_timer == NULL && esp_timer_create(&a, &s_trial_timer) != ESP_OK) {
        s_trial_timer = NULL;
        return 0;
    }
    return esp_timer_is_active(s_trial_timer) || esp_timer_start_once(s_trial_timer, (uint64_t)PURR_NODEUPD_TRIAL_MS * 1000) == ESP_OK;
}

static void trial_disarm(void)
{
    if (s_trial_timer != NULL) {
        esp_timer_stop(s_trial_timer);
    }
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static const esp_partition_t *app_slot(const char *label)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, label);
}

static int on_loader_slot(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    return run != NULL && strcmp(run->label, "loader") == 0;
}

/* ---------------------------------------------------------------- trust */

/* The keys this node trusts, and the floor of the component: an older, validly signed system is refused as the bootloader would refuse it. */
static void trust_env(purr_verify_env_t *env, purr_keybag_t *bag, uint8_t component)
{
    purr_cfg_t cfg;
    purr_flash_t fl;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    purr_cfg_t view;
    os_cfg_view(&cfg, &view);
    purr_keybag_build(bag, purr_default_keys, purr_default_keys_count, &view);
    memset(env, 0, sizeof(*env));
    env->chip_id = NODE_CHIP;
    env->bag = bag;
    env->crypto = &purr_crypto_mbedtls;
    env->enforce_floor = 1;
    for (int i = 0; i < PURR_FLOOR_SLOTS; i++) {
        if (view.floors[i].component == component) {
            env->version_floor = view.floors[i].version;
        }
    }
}

typedef struct {
    const purr_image_header_t *h;
    const esp_partition_t *p;
} over_t;

/* An image made of a header held in memory and the payload in a slot */
static int read_over(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    const over_t *o = ctx;
    uint8_t *out = buf;
    while (len > 0 && off < o->h->payload_offset) {
        *out++ = off < sizeof(*o->h) ? ((const uint8_t *)o->h)[off] : 0;
        off++;
        len--;
    }
    return len == 0 || purr_io_partition_read(o->p, off - o->h->payload_offset, out, len) == ESP_OK ? 0 : -1;
}

static int kernel_header_verifies(const purr_image_header_t *h, const esp_partition_t *payload_in)
{
    purr_keybag_t bag;
    purr_verify_env_t env;
    trust_env(&env, &bag, PURR_COMP_KERNEL);
    over_t o = {h, payload_in};
    purr_image_header_t got;
    return purr_image_verify(&env, read_over, &o, h->payload_offset + h->payload_size, &got) == PURR_V_OK;
}

static int slot_verifies(const esp_partition_t *slot, uint8_t subtype, uint8_t component)
{
    purr_keybag_t bag;
    purr_verify_env_t env;
    trust_env(&env, &bag, component);
    return purr_slot_trailer_check(&env, slot, PURR_IMG_MODULE, subtype) == PURR_V_OK;
}

/* ---------------------------------------------------------------- the state kept between starts */

/* 0 read, 1 there is none, -1 it cannot be read */
static int state_load(purr_nodeupd_state_t *s)
{
    uint8_t buf[sizeof(*s) + 2];
    uint32_t len = 0;
    int e = purr_fs_slurp(purr_login_fs(), STATE_PATH, buf, sizeof(buf), &len);
    if (e != 0) {
        return e > 0 ? 1 : -1;
    }
    if (!purr_nodeupd_state_ok(buf, len)) {
        return -1;
    }
    memcpy(s, buf, sizeof(*s));
    return 0;
}

static int state_save(const purr_nodeupd_state_t *s)
{
    return purr_fs_write(purr_login_fs(), STATE_PATH, s, sizeof(*s)) < 0 ? -1 : 0;
}

/* The next start takes the loader slot, once */
static int ask_for_loader_slot(void)
{
    purr_cfg_t cfg;
    purr_flash_t fl;
    if (purr_cfgstore_open(&fl) != 0) {
        return -1;
    }
    if (purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    cfg.flags |= PURR_CFGF_FORCE_LOADER;
    return purr_cfg_store(&fl, &cfg) != 0 ? -1 : 0;
}

/* ---------------------------------------------------------------- answering */

static int reply(const uint8_t id[8], uint8_t type, uint8_t code, const char *text)
{
    uint8_t f[96];
    int n = purr_share_reply_put(type, code, text, f, sizeof(f));
    return n > 0 && purr_link_send(id, PURR_PX_CH_SHARE, f, (size_t)n) == 0 ? 0 : -1;
}

/* From a worker task: the link may be busy for a moment */
static void reply_waiting(const uint8_t id[8], uint8_t type, uint8_t code, const char *text)
{
    for (int i = 0; i < 30; i++) {
        if (reply(id, type, code, text) == 0) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGW(TAG, "the result could not be sent: %s", text);
}

static void give_up(const char *why)
{
    ESP_LOGW(TAG, "transfer given up: %s", why);
    s_rx.active = 0;
}

/* ---------------------------------------------------------------- taking the package */

/* All of it is in the loader slot: check both signatures over the flash, sign the slot, remember the kernel header and restart into the trial */
static void verify_task(void *arg)
{
    (void)arg;
    uint8_t peer[8];
    memcpy(peer, s_rx.peer, 8);
    const esp_partition_t *slot = s_rx.slot;
    purr_image_header_t loader, kernel;
    memcpy(&loader, s_rx.rx.hdrs, sizeof(loader));
    memcpy(&kernel, s_rx.rx.hdrs + sizeof(loader), sizeof(kernel));
    const char *why = NULL;
    if (purr_io_partition_erase_range(slot, slot->size - SECTOR, SECTOR) != ESP_OK || purr_slot_trailer_write(slot, &loader) != 0) {
        why = "the loader slot could not be written";
    } else if (!slot_verifies(slot, PURR_MOD_LOADER, PURR_COMP_LOADER) || !kernel_header_verifies(&kernel, slot)) {
        why = "not signed by a key this node trusts, not for this chip, or older than it allows";
    }
    if (why == NULL) {
        purr_nodeupd_state_t st = {.magic = PURR_NODEUPD_MAGIC, .phase = PURR_NODEUPD_TRIAL};
        st.kernel = kernel;
        if (state_save(&st) != 0 || ask_for_loader_slot() != 0) {
            why = "the node could not record the update";
        }
    }
    if (why != NULL) {
        purr_io_partition_erase_range(slot, 0, SECTOR);             /* nothing may start it */
        ESP_LOGW(TAG, "refused: %s", why);
        reply_waiting(peer, PURR_SHARE_RESULT, PURR_SHARE_FAILED, why);
        s_working = 0;
        vTaskDelete(NULL);
    }
    ESP_LOGW(TAG, "version %.*s is in the loader slot: restarting to try it", (int)sizeof(kernel.version), kernel.version);
    reply_waiting(peer, PURR_SHARE_RESULT, PURR_SHARE_OK, "restarting: sign in to it within 10 minutes to keep it");
    vTaskDelay(pdMS_TO_TICKS(2000));                                /* the link sends the answer */
    esp_restart();
}

static int slot_write(uint32_t off, const uint8_t *p, uint32_t n)
{
    while (s_rx.erased < off + n) {
        if (purr_io_partition_erase_range(s_rx.slot, s_rx.erased, SECTOR) != ESP_OK) {
            return -1;
        }
        s_rx.erased += SECTOR;
    }
    return purr_io_partition_write(s_rx.slot, off, p, n) == ESP_OK ? 0 : -1;
}

static void on_offer(const uint8_t id[8], const uint8_t *msg, int len, int signed_in)
{
    purr_share_offer_t o;
    if (purr_share_offer_get(msg, len, &o) != 0) {
        return;
    }
    const esp_partition_t *slot = app_slot("loader");
    const char *why = NULL;
    uint8_t code = PURR_SHARE_REFUSED;
    if (!SLOT_IS_FREE) {
        why = "this board keeps its recovery system where an update would go";
    } else if (o.kind != PURR_SHARE_KIND_SYSTEM) {
        why = "a node takes only a system update";
    } else if (!signed_in) {
        why = "sign in as an administrator first";
    } else if (s_working || (s_rx.active && memcmp(s_rx.peer, id, 8) != 0)) {
        why = "another update is on its way";
        code = PURR_SHARE_BUSY;
    } else if (s_trial) {
        why = "a new system is being tried: connect again in a minute";
    } else if (on_loader_slot()) {
        why = "restart the node first";
    } else if (slot == NULL || app_slot("kernel") == NULL) {
        why = "this node has no second system slot";
    } else if (purr_nodeupd_rx_start(&s_rx.rx, o.size, PURR_TRAILER_MAX_IMAGE(slot->size)) != 0) {
        why = "it is not an update this node has room for";
        code = PURR_SHARE_TOO_BIG;
    } else if (purr_io_partition_erase_range(slot, slot->size - SECTOR, SECTOR) != ESP_OK) {   /* no signature stays over what is written */
        why = "the node could not write its spare slot";
    }
    if (why != NULL) {
        ESP_LOGW(TAG, "offer refused: %s", why);
        reply(id, PURR_SHARE_ANSWER, code, why);
        return;
    }
    memcpy(s_rx.peer, id, 8);
    s_rx.slot = slot;
    s_rx.erased = 0;
    s_rx.checked = 0;
    s_rx.last_us = esp_timer_get_time();
    s_rx.active = 1;
    ESP_LOGI(TAG, "receiving version %s (%u bytes)", o.version, (unsigned)o.size);
    reply(id, PURR_SHARE_ANSWER, PURR_SHARE_OK, "send it");
}

static void on_data(const uint8_t id[8], const uint8_t *msg, int len)
{
    if (len <= 5) {
        return;
    }
    const uint8_t *payload;
    uint32_t off, n;
    if (purr_nodeupd_rx_feed(&s_rx.rx, get32(msg + 1), msg + 5, (uint32_t)(len - 5), &payload, &off, &n) != 0) {
        give_up("the pieces came out of order");
        reply(id, PURR_SHARE_RESULT, PURR_SHARE_FAILED, "the pieces came out of order");
        return;
    }
    s_rx.last_us = esp_timer_get_time();
    if (n != 0 && !s_rx.checked) {                                  /* the headers are whole: decide before anything is written */
        purr_image_header_t loader, kernel;
        memcpy(&loader, s_rx.rx.hdrs, sizeof(loader));
        memcpy(&kernel, s_rx.rx.hdrs + sizeof(loader), sizeof(kernel));
        char running[PURR_VERSION_LEN + 1] = "";
        purr_image_header_t here;
        const esp_partition_t *run = esp_ota_get_running_partition();
        if (run != NULL && purr_slot_trailer_header(run, &here) == 0) {
            memcpy(running, here.version, PURR_VERSION_LEN);
        }
        const char *why = purr_nodeupd_check(&loader, &kernel, s_rx.rx.total, PURR_TRAILER_MAX_IMAGE(s_rx.slot->size), running[0] != '\0' ? running : NULL);
        if (why != NULL) {
            give_up(why);
            reply(id, PURR_SHARE_RESULT, PURR_SHARE_FAILED, why);
            return;
        }
        s_rx.checked = 1;
    }
    if (n != 0 && slot_write(off, payload, n) != 0) {
        give_up("the flash could not be written");
        reply(id, PURR_SHARE_RESULT, PURR_SHARE_FAILED, "the node could not write it");
        return;
    }
    if (purr_nodeupd_rx_complete(&s_rx.rx)) {
        s_rx.active = 0;
        s_working = 1;
        if (xTaskCreate(verify_task, "nodeupd", 8192, NULL, 4, NULL) != pdPASS) {
            s_working = 0;
            reply(id, PURR_SHARE_RESULT, PURR_SHARE_FAILED, "not enough memory to check it");
        }
    }
}

void purr_node_update_message(const uint8_t id[8], const uint8_t *msg, int len, int signed_in)
{
    if (len < 1) {
        return;
    }
    if (msg[0] == PURR_SHARE_OFFER) {
        on_offer(id, msg, len, signed_in);
        return;
    }
    if (!s_rx.active || memcmp(s_rx.peer, id, 8) != 0) {
        return;
    }
    if (!signed_in) {
        give_up("the sign-in ended");
        reply(id, PURR_SHARE_RESULT, PURR_SHARE_FAILED, "the sign-in ended");
    } else if (msg[0] == PURR_SHARE_DATA) {
        on_data(id, msg, len);
    } else if (msg[0] == PURR_SHARE_CANCEL) {
        give_up("cancelled");
    }
}

int purr_node_update_busy(void)
{
    return s_rx.active;
}

/* ---------------------------------------------------------------- the trial and the move */

/* Copy the running system into the kernel slot, its first sector last (a half written slot does not look like a system), and sign it */
static void move_task(void *arg)
{
    (void)arg;
    purr_nodeupd_state_t st;
    const esp_partition_t *from = esp_ota_get_running_partition(), *to = app_slot("kernel");
    uint8_t *buf = malloc(SECTOR);
    int ok = 0;
    if (state_load(&st) == 0 && from != NULL && to != NULL && from != to && buf != NULL && purr_slot_trailer_fits(to, st.kernel.payload_size) &&
        kernel_header_verifies(&st.kernel, from)) {
        purr_boot_session_invalidate();                 /* a warm restart must check the slot again whatever happens below */
        uint32_t size = st.kernel.payload_size;
        uint32_t round = (size + SECTOR - 1) / SECTOR * SECTOR;
        ok = 1;
        for (uint32_t off = 0; ok && off < to->size; off += 16 * SECTOR) {
            ok = purr_io_partition_erase_range(to, off, to->size - off < 16 * SECTOR ? to->size - off : 16 * SECTOR) == ESP_OK;
            vTaskDelay(1);
        }
        for (uint32_t off = SECTOR; ok && off < round; off += SECTOR) {
            uint32_t n = size - off < SECTOR ? size - off : SECTOR;
            ok = purr_io_partition_read(from, off, buf, n) == ESP_OK && purr_io_partition_write(to, off, buf, n) == ESP_OK;
            if ((off / SECTOR) % 16 == 0) {
                vTaskDelay(1);
            }
        }
        uint32_t first = size < SECTOR ? size : SECTOR;
        ok = ok && purr_io_partition_read(from, 0, buf, first) == ESP_OK && purr_io_partition_write(to, 0, buf, first) == ESP_OK &&
             purr_slot_trailer_write(to, &st.kernel) == 0 && slot_verifies(to, PURR_MOD_KERNEL, PURR_COMP_KERNEL);
    }
    free(buf);
    if (ok) {
        st.phase = PURR_NODEUPD_MOVED;
        state_save(&st);
        ESP_LOGW(TAG, "kept: moved to the kernel slot, restarting");
        /* Progress only: "kept" is for the system that starts from the kernel slot to say, at the next sign-in */
        reply_waiting(s_admin, PURR_SHARE_ANSWER, PURR_SHARE_OK, "keeping it: copied into place, restarting");
        vTaskDelay(pdMS_TO_TICKS(2000));
        esp_restart();
    }
    if (state_load(&st) == 0 && st.tries + 1 < MOVE_TRIES) {       /* the kernel slot may be half written now: the bootloader takes this one again */
        st.tries++;
        state_save(&st);
        ask_for_loader_slot();
        ESP_LOGE(TAG, "the move failed: restarting to try again");
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }
    ESP_LOGE(TAG, "the move failed: staying on this system in the loader slot");
    reply_waiting(s_admin, PURR_SHARE_RESULT, PURR_SHARE_FAILED, "it could not be copied into place: the node runs it from its spare slot");
    s_trial = 0;
    s_working = 0;
    vTaskDelete(NULL);
}


void purr_node_update_poll(const uint8_t *admin)
{
    if (s_rx.active && esp_timer_get_time() - s_rx.last_us > (int64_t)PURR_SHARE_IDLE_MS * 1000) {
        give_up("it stopped coming");
    }
    if (admin == NULL || s_working) {
        return;
    }
    if (s_tell != TELL_NOTHING) {
        char text[80];
        if (s_tell == TELL_KEPT) {
            snprintf(text, sizeof(text), "kept: it now runs %s", s_tell_version);
        } else {
            snprintf(text, sizeof(text), "%s did not hold: the node went back to the version before", s_tell_version);
        }
        if (reply(admin, PURR_SHARE_RESULT, s_tell == TELL_KEPT ? PURR_SHARE_OK : PURR_SHARE_FAILED, text) == 0) {
            s_tell = TELL_NOTHING;
            purr_fs_remove(purr_login_fs(), STATE_PATH);
        }
    } else if (s_trial) {
        ESP_LOGW(TAG, "an administrator signed in: keeping this system");
        memcpy(s_admin, admin, 8);
        s_working = 1;
        if (xTaskCreate(move_task, "nodeupd", 8192, NULL, 4, NULL) == pdPASS) {
            trial_disarm();
        } else {
            s_working = 0;
        }
    }
}

int purr_node_update_rolled_back(void)
{
    purr_nodeupd_state_t st;
    return state_load(&st) == 0 && (st.phase == PURR_NODEUPD_ROLLED_BACK || (st.phase == PURR_NODEUPD_TRIAL && !on_loader_slot()));
}
/* (a finished move whose note was lost also answers yes here: the drivers it then puts back are its own, so nothing changes) */

void purr_node_update_early(void)
{
    if (on_loader_slot()) {                             /* a trial until shown otherwise: a system that hangs while starting is left again */
        trial_arm();
    }
}

void purr_node_update_boot(void)
{
    purr_nodeupd_state_t st;
    int have = state_load(&st);
    if (have != 0) {
        const esp_partition_t *k = app_slot("kernel");
        if (have > 0 || k == NULL || !slot_verifies(k, PURR_MOD_KERNEL, PURR_COMP_KERNEL)) {
            trial_disarm();                             /* no update in hand, or nothing to go back to */
        }
        return;
    }
    const esp_partition_t *kernel = app_slot("kernel"), *loader = app_slot("loader");
    int on_loader = on_loader_slot();
    /* The whole signed header, not only the body's hash: two versions can carry the same body */
    purr_image_header_t here;
    int moved = !on_loader && kernel != NULL && purr_slot_trailer_header(kernel, &here) == 0 && memcmp(&here, &st.kernel, sizeof(here)) == 0;
    int kernel_ok = on_loader && kernel != NULL && slot_verifies(kernel, PURR_MOD_KERNEL, PURR_COMP_KERNEL);
    memcpy(s_tell_version, st.kernel.version, PURR_VERSION_LEN);
    switch (purr_nodeupd_boot(st.phase, on_loader, kernel_ok, moved)) {
    case PURR_NODEUPD_BOOT_TRIAL:
        s_trial = 1;
        ESP_LOGW(TAG, "trying version %.*s: it is kept once an administrator signs in (10 minutes)", (int)sizeof(st.kernel.version), st.kernel.version);
        if (!kernel_ok) {
            trial_disarm();                             /* with nothing to go back to, waiting is all there is to do */
        } else if (!trial_arm()) {
            esp_restart();                              /* a trial that cannot be timed is not run */
        }
        break;
    case PURR_NODEUPD_BOOT_ROLLED_BACK:
        ESP_LOGW(TAG, "version %.*s was not confirmed: the system from before is running", (int)sizeof(st.kernel.version), st.kernel.version);
        if (st.phase != PURR_NODEUPD_ROLLED_BACK) {
            if (loader != NULL && SLOT_IS_FREE) {
                purr_io_partition_erase_range(loader, 0, SECTOR);       /* what did not hold must not be started again */
            }
            st.phase = PURR_NODEUPD_ROLLED_BACK;
            state_save(&st);
        }
        s_tell = TELL_ROLLED_BACK;
        break;
    case PURR_NODEUPD_BOOT_DONE:
        ESP_LOGW(TAG, "now running version %.*s", (int)sizeof(st.kernel.version), st.kernel.version);
        if (st.phase != PURR_NODEUPD_MOVED) {
            st.phase = PURR_NODEUPD_MOVED;
            state_save(&st);
        }
        s_tell = TELL_KEPT;
        break;
    default:
        break;
    }
    if (!s_trial) {
        trial_disarm();                                 /* the spare copy, or an update that is over */
    }
}

#endif
