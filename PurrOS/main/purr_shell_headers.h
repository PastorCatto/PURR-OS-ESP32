/*
 * purr_shell_headers.h - every header a loadable shell is compiled against that the export list (purr_shell_exports.def) and the layout list
 * (purr_shell_layout.def) need to be able to name things: the kernel's table (purr_shell_abi.c) and a shell's entry file include this one, so the two see the same declarations.
 * It is the include list of the Windows 10 Mobile shell.
 */
#ifndef PURR_SHELL_HEADERS_H
#define PURR_SHELL_HEADERS_H

#include "purr_brand.h"
#include "esp_attr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "sdkconfig.h"

#include "commands.h"
#include "login.h"
#include "purr_appmgr.h"
#include "purr_battery.h"
#include "purr_catrt.h"
#include "purr_catrt_game.h"
#include "purr_catrt_ui.h"
#include "purr_console.h"
#include "purr_kernel.h"
#include "purr_settings.h"
#include "purr_ui_config.h"
#include "purr_lvgl.h"
#include "purr_ui_assets.h"
#include "purr_power_plat.h"
#include "purr_ui_service.h"
#include "purr_notify.h"
#include "purr_shell.h"
#include "purr_ui_core.h"
#include "purr_wallpaper.h"
#include "purr_resetnote_os.h"
#include "purr_sysupdate.h"
#include "purr_ui_theme.h"
#include "purr_link.h"
#include "purr_net.h"
#include "purr_vm.h"
#include "purr_px_pair.h"
#include <ctype.h>
#include <strings.h>
#include "esp_timer.h"
#include "esp_wifi.h"
#include "purr_form.h"
#include "purr_fs.h"
#include "purr_radio_bars.h"
#include "purr_rdterm.h"
#include "purr_rdview.h"
#include "purr_statusicons.h"
#include "purr_store.h"
#include "purr_ui_appscreen.h"
#include "purr_ui_keys.h"
#include "purr_ui_widgets.h"
#include "purr_uidesc.h"
#include "purr_rdclient.h"

#endif /* PURR_SHELL_HEADERS_H */
