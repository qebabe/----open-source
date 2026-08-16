/**
 * @file level_ui.c
 * @brief 教学版最小界面：黑色背景、一个圆框和圆内角度。
 *
 * 本文件不依赖 LVGL，而是直接向 ST7789 的 RGB565 分条缓冲写像素。
 * 这样可以直观看到圆、字符和 FreeRTOS 显示任务是如何组合起来的。
 */

#include "level_ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"

static const char *TAG = "level_ui";

#define UI_REFRESH_PERIOD_MS 100
#define UI_TASK_STACK_SIZE   3072
#define UI_TASK_PRIORITY     2
#define UI_CIRCLE_RADIUS     92
#define UI_CIRCLE_THICKNESS  4

typedef struct {
    bool ready;
    char startup_status[12];
    float angle_deg;
} level_ui_state_t;

typedef struct {
    uint16_t *pixels;
    int y_start;
    int line_count;
} strip_canvas_t;

static level_ui_state_t s_ui_state;
static portMUX_TYPE s_ui_state_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_ui_started;

static void set_pixel(strip_canvas_t *canvas, int x, int y, uint16_t color)
{
    if (x < 0 || x >= BOARD_LCD_WIDTH ||
        y < canvas->y_start || y >= canvas->y_start + canvas->line_count) {
        return;
    }

    canvas->pixels[(y - canvas->y_start) * BOARD_LCD_WIDTH + x] = color;
}

static void fill_strip(strip_canvas_t *canvas, uint16_t color)
{
    size_t pixel_count = BOARD_LCD_WIDTH * canvas->line_count;
    for (size_t index = 0; index < pixel_count; ++index) {
        canvas->pixels[index] = color;
    }
}

/** @brief 用平方距离画圆环，避免在逐像素循环中调用开方函数。 */
static void draw_circle_outline(strip_canvas_t *canvas,
                                int center_x,
                                int center_y,
                                int radius,
                                int thickness,
                                uint16_t color)
{
    int outer_squared = radius * radius;
    int inner_radius = radius - thickness;
    int inner_squared = inner_radius * inner_radius;
    int y_end = canvas->y_start + canvas->line_count;

    for (int y = canvas->y_start; y < y_end; ++y) {
        int delta_y = y - center_y;
        for (int x = center_x - radius; x <= center_x + radius; ++x) {
            int delta_x = x - center_x;
            int distance_squared = delta_x * delta_x + delta_y * delta_y;
            if (distance_squared <= outer_squared && distance_squared >= inner_squared) {
                set_pixel(canvas, x, y, color);
            }
        }
    }
}

/**
 * @brief 返回 5x7 点阵字形，每个字节表示一列，低7位表示像素行。
 */
static const uint8_t *get_glyph(char character)
{
    static const uint8_t digits[10][5] = {
        {0x3E, 0x51, 0x49, 0x45, 0x3E},
        {0x00, 0x42, 0x7F, 0x40, 0x00},
        {0x42, 0x61, 0x51, 0x49, 0x46},
        {0x21, 0x41, 0x45, 0x4B, 0x31},
        {0x18, 0x14, 0x12, 0x7F, 0x10},
        {0x27, 0x45, 0x45, 0x45, 0x39},
        {0x3C, 0x4A, 0x49, 0x49, 0x30},
        {0x01, 0x71, 0x09, 0x05, 0x03},
        {0x36, 0x49, 0x49, 0x49, 0x36},
        {0x06, 0x49, 0x49, 0x29, 0x1E},
    };
    static const uint8_t glyph_a[5] = {0x7E, 0x11, 0x11, 0x11, 0x7E};
    static const uint8_t glyph_c[5] = {0x3E, 0x41, 0x41, 0x41, 0x22};
    static const uint8_t glyph_d[5] = {0x7F, 0x41, 0x41, 0x22, 0x1C};
    static const uint8_t glyph_e[5] = {0x7F, 0x49, 0x49, 0x49, 0x41};
    static const uint8_t glyph_h[5] = {0x7F, 0x08, 0x08, 0x08, 0x7F};
    static const uint8_t glyph_i[5] = {0x41, 0x41, 0x7F, 0x41, 0x41};
    static const uint8_t glyph_l[5] = {0x7F, 0x40, 0x40, 0x40, 0x40};
    static const uint8_t glyph_m[5] = {0x7F, 0x02, 0x0C, 0x02, 0x7F};
    static const uint8_t glyph_o[5] = {0x3E, 0x41, 0x41, 0x41, 0x3E};
    static const uint8_t glyph_p[5] = {0x7F, 0x09, 0x09, 0x09, 0x06};
    static const uint8_t glyph_r[5] = {0x7F, 0x09, 0x19, 0x29, 0x46};
    static const uint8_t glyph_s[5] = {0x46, 0x49, 0x49, 0x49, 0x31};
    static const uint8_t glyph_t[5] = {0x01, 0x01, 0x7F, 0x01, 0x01};
    static const uint8_t glyph_v[5] = {0x1F, 0x20, 0x40, 0x20, 0x1F};
    static const uint8_t glyph_plus[5] = {0x08, 0x08, 0x3E, 0x08, 0x08};
    static const uint8_t glyph_minus[5] = {0x08, 0x08, 0x08, 0x08, 0x08};
    static const uint8_t glyph_dot[5] = {0x00, 0x60, 0x60, 0x00, 0x00};
    static const uint8_t glyph_colon[5] = {0x00, 0x36, 0x36, 0x00, 0x00};
    static const uint8_t glyph_blank[5] = {0};

    if (character >= '0' && character <= '9') {
        return digits[character - '0'];
    }

    switch (character) {
    case 'A': return glyph_a;
    case 'C': return glyph_c;
    case 'D': return glyph_d;
    case 'E': return glyph_e;
    case 'H': return glyph_h;
    case 'I': return glyph_i;
    case 'L': return glyph_l;
    case 'M': return glyph_m;
    case 'O': return glyph_o;
    case 'P': return glyph_p;
    case 'R': return glyph_r;
    case 'S': return glyph_s;
    case 'T': return glyph_t;
    case 'V': return glyph_v;
    case '+': return glyph_plus;
    case '-': return glyph_minus;
    case '.': return glyph_dot;
    case ':': return glyph_colon;
    default: return glyph_blank;
    }
}

static void draw_character(strip_canvas_t *canvas,
                           int x,
                           int y,
                           char character,
                           int scale,
                           uint16_t color)
{
    const uint8_t *glyph = get_glyph(character);
    for (int column = 0; column < 5; ++column) {
        for (int row = 0; row < 7; ++row) {
            if ((glyph[column] & (1U << row)) == 0) {
                continue;
            }
            for (int offset_y = 0; offset_y < scale; ++offset_y) {
                for (int offset_x = 0; offset_x < scale; ++offset_x) {
                    set_pixel(canvas,
                              x + column * scale + offset_x,
                              y + row * scale + offset_y,
                              color);
                }
            }
        }
    }
}

static int text_width(const char *text, int scale)
{
    size_t length = strlen(text);
    return length == 0 ? 0 : (int)(length * 6 - 1) * scale;
}

static void draw_text(strip_canvas_t *canvas,
                      int x,
                      int y,
                      const char *text,
                      int scale,
                      uint16_t color)
{
    for (size_t index = 0; text[index] != '\0'; ++index) {
        draw_character(canvas, x + (int)index * 6 * scale, y,
                       text[index], scale, color);
    }
}

static void render_level_strip(uint16_t *pixels,
                               int y_start,
                               int line_count,
                               void *user_context)
{
    const level_ui_state_t *state = user_context;
    strip_canvas_t canvas = {
        .pixels = pixels,
        .y_start = y_start,
        .line_count = line_count,
    };

    uint16_t black = st7789_display_rgb565(0, 0, 0);
    uint16_t cyan = st7789_display_rgb565(40, 190, 220);
    uint16_t white = st7789_display_rgb565(245, 245, 245);
    int center_x = BOARD_LCD_WIDTH / 2;
    int center_y = BOARD_LCD_HEIGHT / 2;

    fill_strip(&canvas, black);
    draw_circle_outline(&canvas, center_x, center_y,
                        UI_CIRCLE_RADIUS, UI_CIRCLE_THICKNESS, cyan);

    char text[12];
    int scale;
    if (state->ready) {
        snprintf(text, sizeof(text), "%+.1f", state->angle_deg);
        scale = 4;
    } else {
        snprintf(text, sizeof(text), "%s",
                 state->startup_status[0] != '\0' ? state->startup_status : "START");
        scale = 3;
    }

    int width = text_width(text, scale);
    int text_x = center_x - width / 2;
    int text_y = center_y - (7 * scale) / 2;
    draw_text(&canvas, text_x, text_y, text, scale, white);

    /* 测量值右上角的小圆点表示度数符号，不增加其他状态或装饰。 */
    if (state->ready) {
        draw_circle_outline(&canvas,
                            text_x + width + 7,
                            text_y + 3,
                            4,
                            2,
                            white);
    }
}

static void level_ui_task(void *argument)
{
    st7789_display_t *display = argument;

    while (true) {
        level_ui_state_t state;
        taskENTER_CRITICAL(&s_ui_state_lock);
        state = s_ui_state;
        taskEXIT_CRITICAL(&s_ui_state_lock);

        esp_err_t err = st7789_display_render(display, render_level_strip, &state);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "界面刷新失败: %s", esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(1000));
        } else {
            vTaskDelay(pdMS_TO_TICKS(UI_REFRESH_PERIOD_MS));
        }
    }
}

esp_err_t level_ui_start(st7789_display_t *display)
{
    if (display == NULL || display->panel_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_ui_started) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(&s_ui_state, 0, sizeof(s_ui_state));
    BaseType_t result = xTaskCreate(level_ui_task,
                                    "level_ui",
                                    UI_TASK_STACK_SIZE,
                                    display,
                                    UI_TASK_PRIORITY,
                                    NULL);
    if (result != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    s_ui_started = true;
    ESP_LOGI(TAG, "教学版圆形角度界面已启动");
    return ESP_OK;
}

void level_ui_show_startup_status(const char *status)
{
    if (status == NULL) {
        return;
    }

    taskENTER_CRITICAL(&s_ui_state_lock);
    s_ui_state.ready = false;
    strncpy(s_ui_state.startup_status, status,
            sizeof(s_ui_state.startup_status) - 1);
    s_ui_state.startup_status[sizeof(s_ui_state.startup_status) - 1] = '\0';
    taskEXIT_CRITICAL(&s_ui_state_lock);
}

void level_ui_update(float longitudinal_angle_deg)
{
    taskENTER_CRITICAL(&s_ui_state_lock);
    s_ui_state.ready = true;
    s_ui_state.angle_deg = longitudinal_angle_deg;
    taskEXIT_CRITICAL(&s_ui_state_lock);
}
