idf_component_register(SRCS "drive_counters.c" "epd_present.c" "fast_display.c" "game_view.c" "gray_plan.c" "gray_plan_parallel.c"
    INCLUDE_DIRS "include"
    REQUIRES ssd1681_fast
    PRIV_REQUIRES esp_timer heap freertos log)
