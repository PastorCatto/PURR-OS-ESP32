#pragma once

/* Stored as a u8 in NVS; keep the values stable. */
typedef enum {
    DISPLAY_DITHERED,
    DISPLAY_GRAYSCALE,
    DISPLAY_STANDARD,
    DISPLAY_MODE_COUNT,
} display_mode_t;

/* Only the two fast modes have user-tunable presets. */
#define DISPLAY_PRESET_MODE_COUNT 2u
