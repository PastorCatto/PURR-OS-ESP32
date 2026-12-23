/* purr_netguard.c - see purr_netguard.h. */
#include "purr_netguard.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "purr_catrt.h"
#include "purr_catrt_power.h"
#include "purr_fetch.h"
#include "purr_perm.h"

#define JOBS 4

static const char *TAG = "netguard";

static struct {
    TaskHandle_t task;
    purr_netguard_who_t who;
} s_job[JOBS];
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

int purr_netguard_caller(purr_netguard_who_t *who)
{
    memset(who, 0, sizeof(*who));
    char name[32];
    purr_catrt_slot_info_t si;
    int slot = purr_catrt_caller(name, sizeof(name));
    if (slot < 0) {
        return -1;
    }
    snprintf(who->app, sizeof(who->app), "%s", name);
    if (purr_catrt_slot_info(slot, &si) == 0) {
        who->privileged = (uint8_t)si.privileged;
        who->declares = (uint8_t)si.declares;
        who->declared = si.declared;
    } else {
        who->declares = 1;                              /* an app we know nothing of declares nothing */
    }
    return 0;
}

void purr_netguard_begin(const purr_netguard_who_t *who)
{
    if (who == NULL || who->app[0] == '\0') {
        return;
    }
    TaskHandle_t me = xTaskGetCurrentTaskHandle();
    int taken = 0;
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < JOBS && !taken; i++) {
        if (s_job[i].task == NULL || s_job[i].task == me) {
            s_job[i].task = me;
            s_job[i].who = *who;
            taken = 1;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    if (!taken) {
        ESP_LOGE(TAG, "no room to note the job of %s", who->app);
    }
}

void purr_netguard_end(void)
{
    TaskHandle_t me = xTaskGetCurrentTaskHandle();
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < JOBS; i++) {
        if (s_job[i].task == me) {
            s_job[i].task = NULL;
        }
    }
    portEXIT_CRITICAL(&s_mux);
}

int purr_netguard_ok(void)
{
    purr_netguard_who_t who;
    int found = 0;
    TaskHandle_t me = xTaskGetCurrentTaskHandle();
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < JOBS && !found; i++) {
        if (s_job[i].task == me) {
            who = s_job[i].who;
            found = 1;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    if (!found && purr_netguard_caller(&who) != 0) {
        return !purr_catrt_on_app_task();               /* the system; an app that is closing gets nothing */
    }
    int ok = purr_catrt_perm_allowed(who.app, PURR_PERM_NETWORK, who.privileged, who.declares, who.declared);
    if (!ok) {
        ESP_LOGW(TAG, "%s: the network is not allowed", who.app);
    }
    return ok;
}

void purr_netguard_init(void)
{
    purr_fetch_set_gate(purr_netguard_ok);
}
