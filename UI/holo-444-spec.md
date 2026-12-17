# Numbers for the 4.4-style shell, read from the public 4.4.4 source

Rule (owner, 2026-12-17; plan1.md D20): the numbers come from the public source and are written here with the file they came from; every picture is drawn by us to match them. **Nothing here is from memory.** A value that was not found says so. Android Open Source Project, Apache License 2.0 (the values are facts about a layout; the licence and notice are kept with the Froyo art in `UI/android-assets/NOTICE` and `THIRD_PARTY.md`).

Source: mirror `aosp-mirror/platform_frameworks_base`, tag `android-4.4.4_r2`, read through `raw.githubusercontent.com` on 2026-12-17 by a fetch sub-agent (second hand: re-read a value from the file itself before relying on it for a pixel decision). `dp` here is Android's density-independent pixel; our design unit is the same idea, multiplied by the UI scale (quarters, 4 to 12) in the core's metric table.

## `core/res/res/values/dimens.xml`
| Name | Value | Used for |
|---|---|---|
| `status_bar_height` | `25dip` | the status bar |
| `navigation_bar_height` | `48dp` | the Back/Home/Recents bar, portrait |
| `navigation_bar_height_landscape` | `48dp` | the same bar, landscape (bar at the bottom) |
| `navigation_bar_width` | `42dp` | the same bar when it sits at the side |
| `action_bar_default_height` | `48dip` | the title/action bar |
| `action_bar_icon_vertical_padding` | `8dip` | space above and below an action bar icon |
| `dialog_min_width_major` | `65%` | a dialog's minimum width, wide screens |
| `dialog_min_width_minor` | `95%` | a dialog's minimum width, narrow screens |

Not found in this file at this tag: `action_bar_default_padding`, `list_item_padding_horizontal_material`, `text_size_small_material`, `text_size_medium_material`, `text_size_large_material`, `text_size_micro_material`, `text_size_small_holo`. The file has no `text_size_*` entries at all: **the Holo text sizes are somewhere else** (they are text appearance styles; to find).

## `core/res/res/values/colors.xml`
Palette (ARGB as written):
| Name | Value |
|---|---|
| `holo_blue_light` | `#ff33b5e5` |
| `holo_blue_dark` | `#ff0099cc` |
| `holo_blue_bright` | `#ff00ddff` |
| `holo_green_light` | `#ff99cc00` |
| `holo_green_dark` | `#ff669900` |
| `holo_red_light` | `#ffff4444` |
| `holo_red_dark` | `#ffcc0000` |
| `holo_orange_light` | `#ffffbb33` |
| `holo_orange_dark` | `#ffff8800` |
| `holo_purple` | `#ffaa66cc` |
| `holo_gray_light` | `#33999999` |
| `holo_gray_bright` | `#33CCCCCC` |

Backgrounds and text, dark and light Holo:
| Name | Value |
|---|---|
| `background_holo_dark` | `#ff000000` |
| `background_holo_light` | `#fff3f3f3` |
| `bright_foreground_holo_dark` | = `background_holo_light` (`#fff3f3f3`) |
| `bright_foreground_holo_light` | = `background_holo_dark` (`#ff000000`) |
| `bright_foreground_disabled_holo_dark` | `#ff4c4c4c` |
| `bright_foreground_disabled_holo_light` | `#ffb2b2b2` |
| `dim_foreground_holo_dark` | `#bebebe` |
| `dim_foreground_disabled_holo_dark` | `#80bebebe` |
| `dim_foreground_holo_light` | `#323232` |
| `dim_foreground_disabled_holo_light` | `#80323232` |
| `hint_foreground_holo_dark` / `_light` | `#808080` |
| `highlighted_text_holo_dark` / `_light` | `#6633b5e5` |
| `link_text_holo_dark` | `#5c5cff` |
| `link_text_holo_light` | `#0000ee` |
| `group_button_dialog_pressed_holo_dark` | `#46c5c1ff` |
| `group_button_dialog_focused_holo_dark` | `#2699cc00` |
| `group_button_dialog_pressed_holo_light` | `#ffffffff` |
| `group_button_dialog_focused_holo_light` | `#4699cc00` |

Drawables (not `<color>` tags): `screen_background_holo_dark` `#ff000000`, `screen_background_holo_light` `#fff3f3f3`, `status_bar_closed_default_background` and `status_bar_opened_default_background` both `#ff000000`. No navigation-bar colour entry exists in this file.

## Not read yet / to find
- `styles_holo.xml` returned 404 at this tag on both hosts tried (the Holo styles live in other files of `core/res/res/values/`; to locate by listing the directory).
- Text sizes and weights of the Holo text appearances; list row heights; switch, slider, spinner and dialog button metrics; the 9-patch drawable sizes.
- `packages/SystemUI` (status bar icons, quick settings, notification rows, recents), `packages/apps/Launcher3` (workspace grid, dock, app drawer), the lock screen, the boot animation's timing and frames: **none read yet**.
