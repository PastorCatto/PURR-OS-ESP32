idf_component_register(SRCS "src/purr_util.c" "src/purr_decision.c" "src/purr_keybag.c"
                            "src/purr_cfg.c" "src/purr_verify.c" "src/purr_menu.c"
                            "src/purr_term.c" "src/purr_cli.c" "src/purr_wifi.c" "src/purr_manifest.c" "src/purr_secdb.c" "keys/purr_default_keys.c" "src/purr_pbkdf2.c" "src/purr_users.c" "src/purr_appmgr.c" "src/purr_share.c" "src/purr_nodeupd.c" "src/purr_takeover.c" "src/purr_relocate.c" "src/purr_module.c" "src/purr_shellhdr.c" "src/purr_uidesc.c" "src/purr_keys.c" "src/purr_form.c" "src/purr_userptr.c" "src/purr_mem.c" "src/purr_audit.c" "src/purr_tui.c" "src/purr_tui_font.c" "src/purr_tui_render.c" "src/purr_tui_ui.c" "src/purr_tui_panel.c" "src/purr_bk.c" "src/purr_channel.c" "src/purr_finish.c" "src/purr_kitten.c" "src/purr_compat.c" "src/purr_appmeta.c" "src/purr_surface.c" "src/purr_swap.c" "src/purr_trailer.c" "src/purr_trust.c" "src/purr_runtime.c" "src/purr_repo.c" "src/purr_repo_trust.c" "src/purr_move.c" "src/purr_resetnote.c" "src/purr_power.c" "src/purr_perm.c" "src/purr_fsscope.c" "src/purr_msgstore.c" "src/purr_contacts.c" "src/purr_reason.c" "src/purr_hwscan.c" "src/purr_hwprofile.c" "src/purr_bootimg.c" "src/purr_statusicons.c" "src/purr_battmodel.c" "src/purr_pin.c" "src/purr_wh_layout.c" "src/purr_media.c" "src/purr_drvpart.c" "src/purr_preload.c"
                       INCLUDE_DIRS "include")

# purr_appmgr.h needs purr_fs.h, which lives in the kernel component. CoreOS runs on top of
# the kernel (the kernel starts it), so depending on the kernel's filesystem API here is the
# right way around -- but a formal REQUIRES would be circular, since kernel already REQUIRES
# coreos. Reach into its include dir directly instead, the same way the bootloader reaches
# into coreos's headers without a formal component dependency.
target_include_directories(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../kernel/include"
    "${CMAKE_CURRENT_LIST_DIR}/../littlefs")

# 2026-12-19: coreos is plain C with host tests at -O1; the device build was -Og. Compiled for size it frees flash in the kernel slot (measured in plan3.md); behaviour is the same.
target_compile_options(${COMPONENT_LIB} PRIVATE -Os)
