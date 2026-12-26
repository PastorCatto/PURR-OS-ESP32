set(main_srcs "main.c" "purr_mem_plat.c" "purr_audit_plat.c" "purr_secdb_plat.c" "commands.c" "services/accounts.c" "services/bootswap.c" "services/drvguard.c" "services/netinstall.c" "recovery_loader.c" "purr_tui_dev.c" "purr_drvpart_plat.c" "recovery_screen.c" "login.c" "purr_slot_trailer.c" "purr_trust_os.c" "purr_resetnote_os.c"
              "purr_catrt.c" "purr_catrt_storage.c" "purr_settings.c" "purr_power_plat.c" "purr_catrt_power.c" "purr_catrt_audio.c" "purr_catrt_media.c" "purr_catrt_radio.c" "purr_catrt_files.c" "purr_catrt_net.c" "purr_catrt_location.c" "purr_netguard.c" "purr_battery.c" "purr_radio_bars.c" "purr_clock.c" "purr_bootupdate.c" "purr_kbdlight.c"
              "oobe_job.c" "oobe_ui.c" "recovery_app.c" "recovery_tui.c" "purr_hwscan_plat.c" "purr_hwsetup.c" "purr_netsettle.c" "purr_sysupdate.c" "oobe_firstboot.c" "purr_lan_discover.c" "purr_recovery_src.c" "purr_drvcmds.c" "purr_catrt_devices.c" "purr_store.c" "purr_builtin_apps.c" "purr_sd.c")
set(main_reqs kernel coreos littlefs esp_partition esp_system esp_timer esp_wifi
             mbedtls esp_http_client app_update heap esp_mm
             esp_driver_usb_serial_jtag vfs fatfs esp_driver_sdmmc sdmmc json)

# LVGL (purr_lvgl.c, proof-of-life chunk): color-LCD T-Deck boards only for now -- their
# 16 MB flash has room for it (purros.bin: ~1.09 -> ~1.28 MB), waveshare154's 8 MB layout
# does not (found for real: a 0x120000-byte kittenos/loader partition overflowed by
# 0x19580 bytes once LVGL became reachable through commands.c's "lvgldemo"). Fitting it
# there is its own later chunk (shrinking something else, or a leaner LVGL config), not
# something to force through now.
if(NOT CONFIG_PURR_BOARD_COLOR_LCD AND CONFIG_PURR_PROFILE_FULL)
    # boards without a colour screen: the hooks of the shell/UI/Store the shared code still names (purr_headless.c)
    list(APPEND main_srcs "purr_headless.c" "purr_link.c")
    # its card slot is on the SDMMC host, which a driver module cannot reach
    if(CONFIG_PURR_BOARD_WAVESHARE154)
        list(APPEND main_srcs "purr_sdmmc.c")
    endif()
    # the Waveshare e-paper board's home: its own screen code on the Mini's drawing code (small, no LVGL) and the two buttons
    if(CONFIG_PURR_EPD_FAST)
        list(APPEND main_srcs "purr_epd_home.c" "purr_epd_home_task.c" "../../PurrOSMini/main/mini_gfx.c" "../../PurrOSMini/main/mini_fonts.c")
    endif()
    # the node side (remote setup, the terminal and the pages a node serves) is for the server-class device only (the Heltec: CONFIG_PURR_NODE_SERVICE_SESSION); the Waveshare e-paper board
    # has no colour screen either, but it is not a node
    if(CONFIG_PURR_NODE_SERVICE_SESSION)
        list(APPEND main_srcs "purr_node_setup.c" "purr_node_term.c" "purr_node_update.c" "purr_node_views.c" "purr_node_views_ui.c" "../../Modules/vdisplay/purr_rdview.c" "../../Modules/vdisplay/purr_rdterm.c" "purr_node_logo.c" "../../Modules/proximity/purr_px_setup.c")
    endif()
endif()
# the iPod typefaces (UI/fonts/README.md): generated bitmap fonts, one file per size. Every profile with the iPod look has them (the shared screens of the setup wizard and
# Settings, purr_ui_widgets.c, name them), KittenOS and the loader included.
if(CONFIG_PURR_BOARD_COLOR_LCD AND CONFIG_PURR_SHELL_HOLO)
    # the 4.4-style shell's typeface: Roboto Regular in four sizes (purr_ui_metrics.c); a profile with the Holo look has them, the loader and KittenOS included
    file(GLOB holo_font_srcs CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/holofonts/*.c")
    list(APPEND main_srcs ${holo_font_srcs})
    if(CONFIG_PURR_UI_DENSITY16 GREATER 12)      # a dense screen (PURR Studio's): the larger faces
        file(GLOB holo_fonthd_srcs CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/holofonts_hd/*.c")
        list(APPEND main_srcs ${holo_fonthd_srcs})
    endif()
endif()
if(CONFIG_PURR_BOARD_COLOR_LCD AND CONFIG_PURR_SHELL_IPOD)
    file(GLOB ipod_font_srcs CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/ipodfonts/*.c")
    list(APPEND main_srcs ${ipod_font_srcs})
endif()
if(CONFIG_PURR_BOARD_COLOR_LCD)
    list(APPEND main_srcs "purr_node_views.c" "purr_node_views_ui.c" "purr_catrt_msg.c" "purr_catrt_link.c" "purr_catrt_settings.c" "purr_notify.c" "purr_lvgl.c" "purr_jpeg_info.c" "purr_ui_config.c" "purr_ui_assets.c" "purr_ui_service.c" "purr_ui_keys.c"
                          # the setup wizard (recovery loader and KittenOS first boot) and what it is made of: the theme and
                          # the Settings widgets, in every profile
                          "purr_ui_theme.c" "purr_ui_widgets.c" "purr_ui_metrics.c" "purr_ui_appscreen.c" "purr_testdbg.c" "purr_oobe.c" "purr_wallpaper.c")
    # The Windows 10 Mobile style shell (and the larger fonts it uses) is left out of the recovery
    # profile: KittenOS's slot is 1.5 MB and the recovery build had no room for it.
    if(NOT CONFIG_PURR_PROFILE_RECOVERY)
        # shared by every official shell: Settings, Developer Portal, task manager, permission prompt, the ui catcall windows
        list(APPEND main_srcs "purr_shell.c" "purr_shell_abi.c" "purr_ui_settings.c" "purr_repo_dev.c" "purr_rd_host.c" "purr_rd_extend.c" "purr_admin.c" "purr_ui_move.c" "purr_rdview_host.c" "../../Modules/vdisplay/purr_rdview.c" "purr_link.c" "../../Modules/vdisplay/purr_rdisp.c" "../../Modules/vdisplay/purr_rdterm.c" "../../Modules/vdisplay/purr_rdscene.c"
                              "purr_ui_devportal.c" "purr_ui_icons.c" "purr_catrt_ui.c" "purr_ui_perm.c" "purr_ui_tasks.c" "purr_systasks.c" "purr_catrt_game.c" "purr_node_term.c" "purr_share_rx.c" "purr_share_tx.c")
        # The Android style shell is built into every image: it is the one that always works. Any other shell (the Windows 10 Mobile one, purr_w10m.c) is a loadable
        # module built by `purrstrap shells build` from its own source and installed under /ui/shells/ (plan7.md); it is not part of the kernel.
        if(CONFIG_PURR_SHELL_HOLO)
            # The 4.4-style shell (plan1.md D20): the built-in shell of the T-Deck Plus and the larger boards. Its files are purr_holo*.c; purr_holo_slot.c gives the dispatcher the five
            # entry points under the built-in shell's names. The remote setup wizard the sign-in screen offers lives with the proximity code (Modules/proximity).
            list(APPEND main_srcs "purr_holo.c" "purr_holo_home.c" "purr_holo_shade.c" "purr_holo_lock.c" "purr_holo_slot.c" "purr_demo_node.c")
        elseif(CONFIG_PURR_SHELL_IPOD)
            # The iPod Video shell (plan7.md "iPod Video build"): the built-in shell of the bigger boards, in place of Froyo. The remote setup wizard and the message builders it uses
            # live with the proximity code (Modules/proximity).
            list(APPEND main_srcs "purr_ipod.c" "purr_demo_node.c" "purr_ipod_slot.c" "purr_wh_kbd.c" "purr_wh_nav.c" "purr_wh_shim.c" "../../Modules/proximity/purr_rsetup.c" "../../Modules/proximity/purr_px_setup.c" "../../Modules/vdisplay/purr_rdclient.c")
        elseif(CONFIG_PURR_SHELL_WHEEL)
            # The Click Wheel shell (plan7.md "The Click Wheel shell"): the iPod-style one, with files of its own (purr_wh*.c). It shares no source file with the Type shell
            # or the Android shell (owner's rule, 2026-11-25: the shells are never merged); only one is compiled per image.
            list(APPEND main_srcs "purr_wh.c" "purr_wh_face.c" "purr_wh_home.c" "purr_wh_lock.c" "purr_wh_slot.c")
            file(GLOB wh_font_srcs CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/whfonts/*.c")
            list(APPEND main_srcs ${wh_font_srcs})
        elseif(CONFIG_PURR_SHELL_TYPE)
            # The Type shell (plan7.md "The Type shell"): the same entry points, its own files. The Android shell's files are left out of this image, not changed.
            list(APPEND main_srcs "purr_tp.c" "purr_tp_home.c" "purr_tp_lock.c" "purr_tp_slot.c")
            # the typefaces (UI/fonts/README.md): generated bitmap fonts, one file per size
            file(GLOB tp_font_srcs CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/tpfonts/*.c")
            list(APPEND main_srcs ${tp_font_srcs})
        else()
            list(APPEND main_srcs "purr_android.c" "purr_android_home.c" "purr_android_shade.c" "purr_android_lock.c")
        endif()
    endif()
    # The d-pad navigation and the key grid (the on-screen keyboard): the Type shell uses them for every sheet, and a board with a gamepad uses them in every image
    # that has no shell above it (KittenOS's recovery app, the internet loader, the setup wizard). purr_tp_shim.c holds the weak answers for what a shell would give.
    if(CONFIG_PURR_SHELL_WHEEL)
        list(APPEND main_srcs "purr_wh_kbd.c" "purr_wh_nav.c" "purr_wh_shim.c")      # the Click Wheel's own copies: its keys and sign-in are drawn in its look
    elseif(CONFIG_PURR_SHELL_TYPE OR CONFIG_PURR_BOARD_PLAYTIME)
        list(APPEND main_srcs "purr_tp_kbd.c" "purr_tp_nav.c" "purr_tp_shim.c")
    endif()
    list(APPEND main_reqs lvgl)
endif()

if(CONFIG_PURR_BOARD_STUDIO AND CONFIG_PURR_SHELL_HOLO AND CONFIG_PURR_PROFILE_FULL)
    # PURR Studio's own app (Studio/SPEC.md): its screens, the connection to the computer's helper and the messages (tools/studio/test_studio_client.py)
    list(APPEND main_srcs "studio/purr_studio_wire.c" "studio/purr_studio_app.c" "studio/purr_studio.c" "studio/purr_ui_studio.c")
endif()
idf_component_register(SRCS ${main_srcs} REQUIRES ${main_reqs})
# The built-in security database (purr_secdb_plat.c): inside the signed kernel, so it is trusted as much as the code.
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/secdb/default.secdb" TEXT)
# The git id of a beta build (Kconfig PURR_BETA_BUILD): the short commit id, with -dirty for uncommitted changes. PURR_GIT_ID in the environment wins (a source
# copy with no .git); with neither it stays empty and the build says "unknown".
if(CONFIG_PURR_BETA_BUILD)
    set(purr_git_id "$ENV{PURR_GIT_ID}")
    if("${purr_git_id}" STREQUAL "")
        execute_process(COMMAND git rev-parse --short=8 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR} OUTPUT_VARIABLE purr_git_id OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR} OUTPUT_VARIABLE purr_git_dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT "${purr_git_id}" STREQUAL "" AND NOT "${purr_git_dirty}" STREQUAL "")
            set(purr_git_id "${purr_git_id}-dirty")
        endif()
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE PURR_GIT_ID="${purr_git_id}")
endif()
# Size optimisation (-Os) makes GCC's flow analysis see every snprintf of a long string into a short field as a possible truncation. In this code a truncating snprintf is the
# intended behaviour (names, paths and labels are cut to their field), so the warning stays but is not an error (plan1.md D25). New code should still prefer "%.*s".
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error=format-truncation)
# the folder of main itself is on the include path, so the files in its sub-folders (services/, later platform/, ui/, ...) include its headers the same way main's own files do
target_include_directories(${COMPONENT_LIB} PRIVATE ${CMAKE_CURRENT_LIST_DIR})
# The boot animation of this OS (the fastboot look, recovery_screen.c): a header made by `purrstrap bootpkg anim --gif file.gif`, named in the environment. Without it the
# wordmark's light sweep plays. The same image and the same signing: an animation is part of the OS that plays it.
if(DEFINED ENV{PURR_BOOT_ANIM} AND EXISTS "$ENV{PURR_BOOT_ANIM}")
    set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/recovery_screen.c" PROPERTIES COMPILE_DEFINITIONS "PKG_ANIM_HEADER=\"$ENV{PURR_BOOT_ANIM}\"")
endif()
# Signed files carried in this image for a device that has no way to fetch them yet, planted like the firmware's own drivers: the proximity link's driver (loaded after sign-in), the LoRa
# radio's driver and the Meshtastic app (planted in /apps). Messages is never carried: it is its own app, installed like any other (owner). Each is optional: with no file nothing is embedded and it comes from the driver index or the Store as usual. They are made by
# purrstrap modules build and signed with the developer key (docs: plan1.md, plan9.md); a newer one from the Store replaces the planted one.
foreach(carried proximity lora-sx126x meshtastic)
    string(TOUPPER "${carried}" carried_up)
    string(REPLACE "-" "_" carried_up "${carried_up}")
    set(carried_file "${CMAKE_CURRENT_LIST_DIR}/../../out/link/${carried}.cat")
    # A board without PSRAM (the Heltec node) carries the small-buffer build of the proximity driver, made with PURR_MODULE_CFLAGS (plan9.md "Heltec on the bench") and copied
    # under the usual name. Only that one: the full driver's buffers do not fit in internal RAM, so without it nothing is carried and the build says so.
    if(CONFIG_PURR_BOARD_STUDIO)
        # PURR Studio has no radio: it carries only its own build of the link driver (`purrstrap studio vm` makes it), never another board's.
        set(carried_file "")
        if(carried STREQUAL "proximity" AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../out/link/proximity-studio.cat")
            configure_file("${CMAKE_CURRENT_LIST_DIR}/../../out/link/proximity-studio.cat" "${CMAKE_CURRENT_BINARY_DIR}/studio/proximity.cat" COPYONLY)
            set(carried_file "${CMAKE_CURRENT_BINARY_DIR}/studio/proximity.cat")
        elseif(carried STREQUAL "proximity")
            message(WARNING "no out/link/proximity-studio.cat: this Studio cannot pair with a computer (purrstrap studio vm makes it)")
        endif()
    elseif(carried STREQUAL "proximity" AND CONFIG_PURR_EPD_FAST AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../out/link/proximity-epd.cat")
        # the e-paper board's build says what it is (tools/hw/build_board_image.sh); copied under the usual name, which the code embeds it by
        configure_file("${CMAKE_CURRENT_LIST_DIR}/../../out/link/proximity-epd.cat" "${CMAKE_CURRENT_BINARY_DIR}/epd/proximity.cat" COPYONLY)
        set(carried_file "${CMAKE_CURRENT_BINARY_DIR}/epd/proximity.cat")
    elseif(carried STREQUAL "proximity" AND NOT CONFIG_SPIRAM)
        set(carried_file "")
        if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../out/link/proximity-node.cat")
            configure_file("${CMAKE_CURRENT_LIST_DIR}/../../out/link/proximity-node.cat" "${CMAKE_CURRENT_BINARY_DIR}/node/proximity.cat" COPYONLY)
            set(carried_file "${CMAKE_CURRENT_BINARY_DIR}/node/proximity.cat")
        elseif(NOT CONFIG_PURR_PROFILE_RECOVERY)
            message(WARNING "no out/link/proximity-node.cat: this image carries no pairing driver (tools/hw/build_board_image.sh makes it)")
        endif()
    endif()
    if(NOT "${carried_file}" STREQUAL "" AND EXISTS "${carried_file}" AND NOT CONFIG_PURR_PROFILE_RECOVERY)
        target_add_binary_data(${COMPONENT_LIB} "${carried_file}" BINARY)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE PURR_EMBED_${carried_up}=1)
    endif()
endforeach()
# The full T-Deck kernel outgrew its slot (flash map v2: 0x220000) when the proximity link, the link catcall and the shell ABI grew: commands.c, the largest file, is compiled for size here (-Os over
# the project's -Og). Nothing else changes; the other boards keep their flags.
if(CONFIG_PURR_BOARD_COLOR_LCD AND CONFIG_PURR_PROFILE_FULL)
    set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/commands.c" "${CMAKE_CURRENT_LIST_DIR}/purr_ipod.c" PROPERTIES COMPILE_OPTIONS "-Os;-Wno-format-truncation")
    # the 4.4-style shell and the shared screens it brings in are compiled for size too (the kernel slot had about 2% to spare; the iPod shell was in this list for the same reason); 2026-12-19: the Store, OOBE, catcalls and the other large UI-side files joined it, to give the next feature some room
    foreach(holo_f purr_holo.c purr_holo_home.c purr_holo_shade.c purr_holo_lock.c purr_ui_settings.c purr_ui_theme.c purr_catrt_ui.c purr_ui_appscreen.c purr_ui_tasks.c purr_ui_perm.c purr_ui_devportal.c purr_ui_widgets.c
            purr_store.c purr_oobe.c purr_catrt.c purr_hwsetup.c purr_rd_host.c purr_rd_extend.c purr_builtin_apps.c purr_catrt_msg.c purr_shell_abi.c purr_drvcmds.c purr_ui_config.c purr_ui_assets.c purr_catrt_files.c purr_catrt_net.c purr_catrt_location.c purr_catrt_devices.c purr_catrt_audio.c purr_catrt_media.c purr_catrt_link.c purr_catrt_radio.c)
        if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/${holo_f}")
            set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/${holo_f}" PROPERTIES COMPILE_OPTIONS "-Os;-Wno-format-truncation")
        endif()
    endforeach()
endif()
# the loader image (minimal profile) builds the same files: the same warning is not an error there either
if(CONFIG_PURR_BOARD_COLOR_LCD AND CONFIG_PURR_PROFILE_MINIMAL)
    set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/commands.c" "${CMAKE_CURRENT_LIST_DIR}/purr_ipod.c" PROPERTIES COMPILE_OPTIONS "-Wno-format-truncation")
endif()
# the remote display core lives with the module-side code (Modules/vdisplay); it is compiled into the kernel only until the virtual display driver takes purr_rd_host.c over
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../Modules/vdisplay")
if(CONFIG_PURR_EPD_FAST)
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../PurrOSMini/main")     # mini_gfx.h and the fonts of the e-paper home
endif()
if(NOT CONFIG_PURR_PROFILE_RECOVERY)      # every full and loader image (purr_shell_abi.c is in both): purr_shell_headers.h names the pairing and remote-display headers whichever shell is built in
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../Modules/proximity")   # the node side of remote setup (purr_node_setup.c)
endif()

# The Android shell's own picture pack (UI/android-assets, the Froyo art) is built here and embedded in the full OS image, next to the code that asks for the names, so a
# kernel always carries the pictures it needs: no separate file to go missing after an update or a reset (plan7.md "The Froyo pictures travel with the kernel").
# It sits in flash and is read in place (no internal RAM, no copy). A theme's pack still goes first (purr_ui_assets.c).
if(CONFIG_PURR_PROFILE_FULL AND (CONFIG_PURR_BOARD_COLOR_LCD) AND CONFIG_PURR_SHELL_HOLO)
    # The 4.4-style shell's pictures (UI/holo-pack, made from the official 4.4.4 art by tools/holo_pack.py) travel with the kernel the same way: read in place from flash.
    set(holo_assets_dir "${CMAKE_CURRENT_LIST_DIR}/../../UI/holo-pack")
    if(CONFIG_PURR_UI_DENSITY16 GREATER 12)
        set(holo_assets_dir "${CMAKE_CURRENT_LIST_DIR}/../../UI/holo-pack-hd")     # the same pictures at 1.5 px per dp (tools/holo_pack.py --hd)
    endif()
    set(holo_pack "${CMAKE_CURRENT_BINARY_DIR}/holo_pack.bin")
    file(GLOB holo_pngs CONFIGURE_DEPENDS "${holo_assets_dir}/*.png")
    add_custom_command(OUTPUT "${holo_pack}"
        COMMAND ${PYTHON} "${CMAKE_CURRENT_LIST_DIR}/../../purrstrap/purrstrap.py" uiassets build --board tdeck_plus --assets-dir "${holo_assets_dir}" --out "${holo_pack}" --alpha
        DEPENDS ${holo_pngs} "${CMAKE_CURRENT_LIST_DIR}/../../purrstrap/scripts/uiassets.py"
        COMMENT "Packing the 4.4-style shell's pictures"
        VERBATIM)
    add_custom_target(holo_pack_target DEPENDS "${holo_pack}")
    add_dependencies(${COMPONENT_LIB} holo_pack_target)
    target_add_binary_data(${COMPONENT_LIB} "${holo_pack}" BINARY)
elseif(CONFIG_PURR_PROFILE_FULL AND (CONFIG_PURR_BOARD_COLOR_LCD) AND NOT CONFIG_PURR_SHELL_IPOD)     # the iPod Video image has no Froyo, so no Froyo pictures (155 KB)
    set(android_assets_dir "${CMAKE_CURRENT_LIST_DIR}/../../UI/android-assets")
    set(android_pack "${CMAKE_CURRENT_BINARY_DIR}/android_pack.bin")
    file(GLOB android_pngs CONFIGURE_DEPENDS "${android_assets_dir}/*.png")
    add_custom_command(OUTPUT "${android_pack}"
        COMMAND ${PYTHON} "${CMAKE_CURRENT_LIST_DIR}/../../purrstrap/purrstrap.py" uiassets build --board tdeck_plus --assets-dir "${android_assets_dir}" --out "${android_pack}" --alpha
        DEPENDS ${android_pngs} "${CMAKE_CURRENT_LIST_DIR}/../../purrstrap/scripts/uiassets.py"
        COMMENT "Packing the Android shell's pictures"
        VERBATIM)
    add_custom_target(android_pack_target DEPENDS "${android_pack}")
    add_dependencies(${COMPONENT_LIB} android_pack_target)
    target_add_binary_data(${COMPONENT_LIB} "${android_pack}" BINARY)
endif()
