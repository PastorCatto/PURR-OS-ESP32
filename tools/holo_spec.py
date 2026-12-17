#!/usr/bin/env python3
"""holo_spec.py: the numbers of the 4.4-style shell (plan1.md D20) as data, checked against the public 4.4.4 source and written to UI/holo-444-spec.md.

    python3 tools/holo_spec.py --check      re-reads every file from its source and fails if a value is not there (needs the network)
    python3 tools/holo_spec.py --write      regenerates UI/holo-444-spec.md from the data below

Rule (owner, 2026-12-17): the numbers are read from the public source, every value names its file and tag, nothing is from memory; every picture is drawn by us
to match them. Sources: frameworks/base through raw.githubusercontent.com (aosp-mirror), Launcher3 through android.googlesource.com (base64 text), tag android-4.4.4_r2.
"""
import base64, os, re, sys, urllib.request

TAG = "android-4.4.4_r2"
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

def url(src, path):
    if src == "frameworks/base":
        return "https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/%s/%s" % (TAG, path)
    return "https://android.googlesource.com/platform/packages/apps/%s/+/refs/tags/%s/%s?format=TEXT" % (src, TAG, path)

# (source, path, [(name, value, what it is for)]); a name ending in "~" is checked with a regex in `value` instead (a style item)
D = "core/res/res/values/dimens.xml"
DATA = [
 ("frameworks/base", D, [
  ("status_bar_height", "25dip", "the status bar"),
  ("navigation_bar_height", "48dp", "the Back/Home/Recents bar, bottom"),
  ("navigation_bar_height_landscape", "48dp", "the same bar in landscape"),
  ("navigation_bar_width", "42dp", "the same bar when it sits at the side"),
  ("action_bar_default_height", "48dip", "the action (title) bar"),
  ("action_bar_icon_vertical_padding", "8dip", "space above and below an action bar icon"),
  ("action_bar_title_text_size", "18dp", "action bar title"),
  ("action_bar_subtitle_text_size", "14dp", "action bar subtitle"),
  ("action_button_min_width", "56dip", "an action bar button"),
  ("alert_dialog_title_height", "64dip", "dialog title"),
  ("alert_dialog_button_bar_height", "48dip", "dialog button row"),
  ("dialog_fixed_width_major", "320dp", "dialog width"),
  ("dialog_min_width_major", "65%", "dialog minimum width, wide screens"),
  ("dialog_min_width_minor", "95%", "dialog minimum width, narrow screens"),
  ("notification_text_size", "14dp", "notification text"),
  ("notification_title_text_size", "18dp", "notification title"),
  ("notification_subtext_size", "12dp", "notification small text"),
  ("notification_large_icon_width", "64dp", "notification large icon"),
  ("preference_item_padding_side", "8dip", "a settings row, side padding"),
  ("preference_item_padding_inner", "8dip", "a settings row, inner padding"),
  ("preference_fragment_padding_side", "16dp", "a settings screen, side padding"),
  ("preference_widget_width", "48dp", "the control at the end of a settings row"),
  ("toast_y_offset", "64dip", "a toast above the bottom"),
 ]),
 ("frameworks/base", "core/res/res/values/styles.xml", [
  ("TextAppearance.Large~", r'<style name="TextAppearance\.Large".*?<item name="android:textSize">22sp', "large text"),
  ("TextAppearance.Medium~", r'<style name="TextAppearance\.Medium".*?<item name="android:textSize">18sp', "medium text (the Holo styles inherit these)"),
  ("TextAppearance.Small~", r'<style name="TextAppearance\.Small".*?<item name="android:textSize">14sp', "small text"),
 ]),
 ("frameworks/base", "core/res/res/values/themes.xml", [
  ("listPreferredItemHeight", "64dip", "a list row (also the base theme's)"),
  ("listPreferredItemHeightSmall", "48dip", "a small list row"),
  ("listPreferredItemHeightLarge", "80dip", "a large list row"),
  ("listPreferredItemPaddingLeft", "8dip", "list row padding in Theme.Holo (the base theme has 6dip)"),
 ]),
 ("frameworks/base", "core/res/res/values/colors.xml", [
  ("holo_blue_light", "#ff33b5e5", "the accent"), ("holo_blue_dark", "#ff0099cc", "accent, dark"), ("holo_blue_bright", "#ff00ddff", "accent, bright"),
  ("holo_green_light", "#ff99cc00", ""), ("holo_green_dark", "#ff669900", ""), ("holo_red_light", "#ffff4444", ""), ("holo_red_dark", "#ffcc0000", ""),
  ("holo_orange_light", "#ffffbb33", ""), ("holo_orange_dark", "#ffff8800", ""), ("holo_purple", "#ffaa66cc", ""),
  ("holo_gray_light", "#33999999", ""), ("holo_gray_bright", "#33CCCCCC", ""),
  ("background_holo_dark", "#ff000000", "dark background"), ("background_holo_light", "#fff3f3f3", "light background"),
  ("bright_foreground_disabled_holo_dark", "#ff4c4c4c", ""), ("bright_foreground_disabled_holo_light", "#ffb2b2b2", ""),
  ("dim_foreground_holo_dark", "#bebebe", "secondary text on dark"), ("dim_foreground_holo_light", "#323232", "secondary text on light"),
  ("dim_foreground_disabled_holo_dark", "#80bebebe", ""), ("dim_foreground_disabled_holo_light", "#80323232", ""),
  ("hint_foreground_holo_dark", "#808080", "hint text"), ("highlighted_text_holo_dark", "#6633b5e5", "selected text"),
  ("link_text_holo_dark", "#5c5cff", ""), ("link_text_holo_light", "#0000ee", ""),
 ]),
 ("frameworks/base", "packages/SystemUI/res/values/dimens.xml", [
  ("status_bar_icon_drawing_size", "18dip", "a status icon"), ("status_bar_icon_drawing_alpha", "75%", "status icon opacity"), ("status_bar_icon_padding", "0dp", ""),
  ("navigation_key_width", "80dip", "one key of the navigation bar"), ("navigation_menu_key_width", "40dip", "the small menu key"),
  ("navigation_bar_deadzone_size", "12dp", ""), ("navigation_bar_deadzone_size_max", "32dp", ""),
  ("notification_min_height", "64dp", ""), ("notification_max_height", "256dp", ""), ("notification_row_min_height", "70dp", "a notification row"),
  ("notification_row_max_height", "260dp", ""), ("notification_divider_height", "3dp", ""),
  ("notification_panel_header_height", "48dp", "the shade's header"), ("close_handle_height", "36dp", "the shade's grab handle"),
  ("carrier_label_height", "24dp", ""), ("settings_panel_dragzone_min", "100dp", ""),
  ("quick_settings_cell_height", "110dp", "a quick settings tile"), ("quick_settings_cell_gap", "4dp", "gap between tiles"),
  ("qs_tile_margin_above_icon", "27dp", ""), ("qs_tile_margin_below_icon", "17dp", ""), ("qs_tile_icon_size", "32dp", ""),
  ("status_bar_recents_thumbnail_width", "164dp", "a Recents card"), ("status_bar_recents_thumbnail_height", "145dp", ""),
  ("status_bar_recents_thumbnail_bg_padding", "4dp", ""), ("status_bar_recents_app_icon_max_width", "48dp", ""),
  ("status_bar_recents_app_label_text_size", "14dip", "Recents label"),
 ]),
 ("frameworks/base", "packages/SystemUI/res/values/colors.xml", [
  ("system_bar_background_opaque", "#ff000000", "status/nav bar"), ("system_bar_background_semi_transparent", "#66000000", "translucent bars (40% black)"),
  ("notification_panel_solid_background", "#ff000000", "the shade"), ("status_bar_notification_row_background_color", "#ff090909", "a notification row"),
  ("notification_panel_scrim_color", "#B0000000", "dim behind the shade"), ("heads_up_notification_bg_pressed", "#ff33B5E5", ""),
  ("ticker_background_color", "#ff1d1d1d", ""), ("batterymeter_frame_color", "#66FFFFFF", "battery frame"), ("batterymeter_charge_color", "#FFFFFFFF", ""),
  ("status_bar_clock_color", "#FFFFFFFF", "the clock"),
 ]),
 ("Launcher3", "res/values/dimens.xml", [
  ("dynamic_grid_edge_margin", "6dp", "home screen edge"), ("dynamic_grid_search_bar_max_width", "500dp", ""), ("dynamic_grid_search_bar_height", "48dp", "search bar"),
  ("dynamic_grid_page_indicator_height", "24dp", "page dots"), ("dynamic_grid_icon_drawable_padding", "4dp", "icon to label"),
  ("dynamic_grid_all_apps_cell_padding", "18dp", "app drawer cell"), ("dynamic_grid_workspace_page_spacing", "8dp", "between home pages"),
  ("dynamic_grid_overview_min_icon_zone_height", "80dp", ""), ("dynamic_grid_overview_max_icon_zone_height", "120dp", ""),
  ("dynamic_grid_overview_bar_item_width", "48dp", ""), ("dynamic_grid_overview_bar_spacer_width", "68dp", ""),
  ("app_icon_size", "48dp", "an app icon"), ("workspace_max_gap", "16dp", ""), ("apps_customize_tab_bar_height", "52dp", "drawer tab bar"),
  ("apps_customize_page_indicator_height", "12dp", ""), ("apps_customize_page_indicator_margin", "4dp", ""), ("drop_target_drag_padding", "14dp", ""),
  ("folder_preview_padding", "4dp", ""), ("folder_name_padding", "10dp", ""), ("toolbar_button_vertical_padding", "4dip", ""), ("toolbar_button_horizontal_padding", "12dip", ""),
 ]),
 ("Launcher3", "res/values/colors.xml", [
  ("workspace_icon_text_color", "#FFF", "icon label"), ("apps_customize_icon_text_color", "#FFF", "drawer label"),
  ("workspace_all_apps_and_delete_zone_text_color", "#CCFFFFFF", ""), ("workspace_all_apps_and_delete_zone_text_shadow_color", "#A0000000", ""),
  ("outline_color", "#FFFFFFFF", ""), ("folder_items_text_color", "#FF333333", ""), ("bubble_dark_background", "#20000000", ""),
  ("info_target_hover_tint", "#DA0099CC", ""), ("delete_target_hover_tint", "#DAFF0000", ""),
 ]),
 ("Launcher3", "res/values/config.xml", [
  ("config_dynamic_grid_max_long_edge_cell_count", "6", "grid, most cells on the long edge"), ("config_dynamic_grid_max_short_edge_cell_count", "5", ""),
  ("config_dynamic_grid_min_edge_cell_count", "3", ""), ("config_workspaceUnshrinkTime", "300", "ms"), ("config_overviewTransitionTime", "250", "ms"),
  ("config_appsCustomizeZoomInTime", "350", "ms, opening the drawer"), ("config_appsCustomizeZoomOutTime", "600", "ms, closing it"),
  ("config_appsCustomizeFadeInTime", "250", "ms"), ("config_appsCustomizeFadeOutTime", "200", "ms"), ("config_appsCustomizeWorkspaceShrinkTime", "300", "ms"),
  ("config_tabTransitionDuration", "250", "ms"), ("config_folderAnimDuration", "120", "ms"), ("config_dropAnimMinDuration", "100", "ms"),
  ("config_dropAnimMaxDuration", "500", "ms"), ("config_dragFadeOutDuration", "250", "ms"),
 ]),
]

def fetch(src, path):
    raw = urllib.request.urlopen(urllib.request.Request(url(src, path), headers={"User-Agent": "holo-spec-check"}), timeout=60).read()
    text = base64.b64decode(raw).decode("utf-8", "replace") if src != "frameworks/base" else raw.decode("utf-8", "replace")
    return re.sub(r"<!--.*?-->", "", text, flags=re.S)

def check():
    bad = n = 0
    for src, path, rows in DATA:
        text = fetch(src, path)
        for name, value, _ in rows:
            n += 1
            if name.endswith("~"):
                ok = re.search(value, text, re.S) is not None
            else:
                ok = re.search(r'name="%s">%s<' % (re.escape(name), re.escape(value)), text) is not None
            if not ok:
                bad += 1
                print("NOT FOUND  %s:%s  %s = %s" % (src, path, name, value))
    print("%d values checked against %s, %d not found" % (n, TAG, bad))
    return 1 if bad else 0

HEAD = """# Numbers for the 4.4-style shell, read from the public 4.4.4 source

**Generated by `tools/holo_spec.py --write` from the data in that file; `--check` re-reads every value from the source. Edit the data, not this page.**

Rule (owner, 2026-12-17; plan1.md D20): the numbers come from the public source and each one names the file it came from; every picture is drawn by us to match them. **Nothing here is from memory.** Android Open Source Project, Apache License 2.0 (the values are facts about a layout; the notice is kept with the Froyo art in `UI/android-assets/NOTICE` and `THIRD_PARTY.md`).

Tag `%s`. `dp` is Android's density-independent pixel; our design unit is the same idea, multiplied by the UI scale (quarters, 4 to 12) in the core's metric table. A row marked *regex* is a style item checked by pattern.

"""
TAIL = """
## Not read yet / to find
- **Where the home grid and dock sizes come from:** in 4.4 they are computed in code (`Launcher3` `DeviceProfile.java`: cell and hotseat sizes per device), not in the XML above, which only has margins, durations and limits. To read next, with the layouts `launcher.xml`, `workspace_screen.xml`, `hotseat.xml`.
- **SystemUI layouts:** `status_bar.xml`, `status_bar_expanded.xml`, `quick_settings_*`, the recents layouts, the navigation bar's key layout and icons; the lock screen; the Holo control metrics that are only in drawables (switch, seekbar, spinner, button 9-patches: their pixel sizes are in the images, which we do not copy: measured on the real thing or read from the 9-patch headers).
- **Text weights and the font:** `system_fonts.xml` at this tag lists `sans-serif` first with `Roboto-Regular/Bold/Italic/BoldItalic` (and `sans-serif-light` is `Roboto-Light`); Holo text sizes are the three `TextAppearance` sizes above plus the action bar and notification sizes.
- **The boot animation** (timing and frames), the Holo transitions (durations of window and activity animations), the sounds.
- `styles_holo.xml` does not exist at this tag (404); the Holo styles are inside `styles.xml` and `themes.xml`.
"""

def write():
    out = [HEAD % TAG]
    for src, path, rows in DATA:
        out.append("## `%s`  (%s)\n\n| Name | Value | For |\n|---|---|---|" % (path, src))
        for name, value, use in rows:
            v = "*regex* `%s`" % value.replace("|", "\\|") if name.endswith("~") else "`%s`" % value
            out.append("| `%s` | %s | %s |" % (name.rstrip("~"), v, use))
        out.append("")
    out.append(TAIL)
    open(os.path.join(ROOT, "UI", "holo-444-spec.md"), "w").write("\n".join(out))
    print("wrote UI/holo-444-spec.md (%d values)" % sum(len(r) for _, _, r in DATA))

if __name__ == "__main__":
    if "--write" in sys.argv:
        write()
    sys.exit(check() if "--check" in sys.argv else 0)
