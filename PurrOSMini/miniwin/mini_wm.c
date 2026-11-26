/* mini_wm.c - see mini_wm.h. The user side of MiniWin: the root window's paint and message functions, the first window, and the loop that feeds it. */
#include "mini_wm.h"

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "miniwin.h"
#include "ui/ui_button.h"
#include "ui/ui_label.h"

#include <string.h>

#include "mini_board.h"

static const char *TAG = "mini-wm";

#define TASKBAR_H 26
static volatile int s_leave;
static mw_handle_t s_menu_button, s_win_hello;
static mw_ui_button_data_t s_menu_data;
static mw_ui_label_data_t s_hello_label;

void mw_debug_print_assert(bool expression, const char *function_name, int32_t line_number, const char *message)
{
    if (!expression) {
        ESP_LOGE("miniwin", "assert %s:%ld %s", function_name != NULL ? function_name : "?", (long)line_number, message != NULL ? message : "");
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();                      /* a window manager that asserts has lost its state: start over rather than hang */
    }
}

/* the desktop: the teal of the old WCE look, and the taskbar along the bottom */
void mw_user_root_paint_function(const mw_gl_draw_info_t *draw_info)
{
    mw_gl_set_solid_fill_colour(MW_HAL_LCD_DARK_CYAN);
    mw_gl_clear_pattern();
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_set_fill(MW_GL_FILL);
    mw_gl_rectangle(draw_info, 0, 0, MW_ROOT_WIDTH, MW_ROOT_HEIGHT - TASKBAR_H);
    mw_gl_set_solid_fill_colour(MW_HAL_LCD_GREY2);
    mw_gl_rectangle(draw_info, 0, MW_ROOT_HEIGHT - TASKBAR_H, MW_ROOT_WIDTH, TASKBAR_H);
}

void mw_user_root_message_function(const mw_message_t *message)
{
    if (message->message_id == MW_BUTTON_PRESSED_MESSAGE && message->sender_handle == s_menu_button) {
        s_leave = 1;
    }
}

static void hello_paint(mw_handle_t window_handle, const mw_gl_draw_info_t *draw_info)
{
    (void)window_handle;
    mw_gl_set_fill(MW_GL_FILL);
    mw_gl_set_solid_fill_colour(MW_HAL_LCD_WHITE);
    mw_gl_set_border(MW_GL_BORDER_OFF);
    mw_gl_clear_pattern();
    mw_gl_rectangle(draw_info, 0, 0, 300, 200);
}

static void hello_message(const mw_message_t *message)
{
    (void)message;
}

void mw_user_init(void)
{
    mw_util_rect_t r;
    mw_util_set_rect(&r, 20, 14, 200, 120);
    s_win_hello = mw_add_window(&r, "PURR OS Mini", hello_paint, hello_message, NULL, 0,
                                MW_WINDOW_FLAG_HAS_BORDER | MW_WINDOW_FLAG_HAS_TITLE_BAR | MW_WINDOW_FLAG_IS_VISIBLE, NULL);
    strcpy(s_hello_label.label, "MiniWin is running.");
    mw_ui_label_add_new(8, 12, 180, s_win_hello, MW_CONTROL_FLAG_IS_VISIBLE | MW_CONTROL_FLAG_IS_ENABLED, &s_hello_label);
    strcpy(s_menu_data.button_label, "Menu");
    s_menu_button = mw_ui_button_add_new(4, MW_ROOT_HEIGHT - TASKBAR_H + 2, MW_ROOT_WINDOW_HANDLE, MW_CONTROL_FLAG_IS_VISIBLE | MW_CONTROL_FLAG_IS_ENABLED, &s_menu_data);
    mw_paint_all();
}

void mini_wm_run(void)
{
    ESP_LOGI(TAG, "starting MiniWin");
    s_leave = 0;
    mw_init();
    while (!s_leave) {
        mw_process_message();
        vTaskDelay(1);
    }
    ESP_LOGI(TAG, "leaving MiniWin");
}
