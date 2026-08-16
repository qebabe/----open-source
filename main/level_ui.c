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

/* ESP_LOGx 输出时使用的模块标签，便于从串口日志中定位到界面模块。 */
static const char *TAG = "level_ui";

/*
 * 界面任务每100ms刷新一次，也就是约10FPS。角度估算仍在100Hz任务中进行，
 * 因此降低显示帧率只影响视觉流畅度，不会降低传感器采样频率。
 */
#define UI_REFRESH_PERIOD_MS 100
/* ESP-IDF 中 xTaskCreate() 的栈大小单位是字节，不是 FreeRTOS 的栈元素数。 */
#define UI_TASK_STACK_SIZE   3072
/* UI优先级低于 board_config.h 中的传感器任务，避免绘图阻塞实时采样。 */
#define UI_TASK_PRIORITY     2
/* 圆框半径和线宽使用逻辑屏幕像素，圆心始终位于320×240画布中心。 */
#define UI_CIRCLE_RADIUS     92
#define UI_CIRCLE_THICKNESS  4

/** @brief 传感器任务发布、显示任务读取的最小界面快照。 */
typedef struct {
    /** false 显示启动状态；true 显示最新角度。 */
    bool ready;
    /** 启动和故障阶段的短ASCII文字，末尾始终保留一个字符串终止符。 */
    char startup_status[12];
    /** 已扣除安装偏差的带符号纵向角，单位为度。 */
    float angle_deg;
} level_ui_state_t;

/** @brief 描述当前DMA分条在逻辑整屏中的像素缓冲和纵向范围。 */
typedef struct {
    /** 指向一块可由SPI DMA发送的RGB565像素数组。 */
    uint16_t *pixels;
    /** 当前分条在整屏中的第一行，使用0开始的逻辑坐标。 */
    int y_start;
    /** 当前分条包含的行数，通常等于 BOARD_LCD_STRIP_LINES。 */
    int line_count;
} strip_canvas_t;

/*
 * s_ui_state 被100Hz传感器任务和10FPS显示任务共享。自旋锁只保护一次很短的
 * 结构体读写，真正耗时的像素绘制必须在退出临界区后进行。
 */
static level_ui_state_t s_ui_state;
static portMUX_TYPE s_ui_state_lock = portMUX_INITIALIZER_UNLOCKED;
/* 防止重复创建两个显示任务；静态存储期变量上电时自动初始化为false。 */
static bool s_ui_started;

/**
 * @brief 在当前分条中写入一个逻辑屏幕像素。
 * @param canvas 当前分条画布，必须持有有效像素缓冲。
 * @param x 逻辑整屏X坐标，范围0～319。
 * @param y 逻辑整屏Y坐标，范围0～239。
 * @param color 已转成屏幕字节序的RGB565颜色。
 *
 * @note 图元可以放心传入当前分条之外的坐标；本函数会统一裁剪。这样每个
 *       圆形和文字函数都不需要重复计算分条内存偏移，也不会写出缓冲区边界。
 */
static void set_pixel(strip_canvas_t *canvas, int x, int y, uint16_t color)
{
    /* X越出整屏，或Y不属于当前分条时直接忽略该像素。 */
    if (x < 0 || x >= BOARD_LCD_WIDTH ||
        y < canvas->y_start || y >= canvas->y_start + canvas->line_count) {
        return;
    }

    /* 像素缓冲从当前分条的第一行开始，所以Y要先减去y_start。 */
    canvas->pixels[(y - canvas->y_start) * BOARD_LCD_WIDTH + x] = color;
}

/**
 * @brief 用单一颜色清空当前分条。
 * @param canvas 当前分条画布。
 * @param color 填充颜色，必须已经过 st7789_display_rgb565() 转换。
 */
static void fill_strip(strip_canvas_t *canvas, uint16_t color)
{
    /* 分条像素数等于屏幕宽度乘本次行数，不会访问另一块DMA缓冲。 */
    size_t pixel_count = BOARD_LCD_WIDTH * canvas->line_count;
    for (size_t index = 0; index < pixel_count; ++index) {
        canvas->pixels[index] = color;
    }
}

/**
 * @brief 用内外两个同心圆之间的区域绘制圆形边框。
 * @param canvas 当前分条画布。
 * @param center_x 圆心X坐标。
 * @param center_y 圆心Y坐标。
 * @param radius 外圆半径，单位像素。
 * @param thickness 从外圆向内扩展的线宽，单位像素。
 * @param color 圆框颜色。
 *
 * 对每个候选点计算 `dx² + dy²`，只有结果位于内外半径平方之间才着色。
 * 比较平方值可以避免逐像素调用 sqrt()，更适合单核嵌入式处理器。
 */
static void draw_circle_outline(strip_canvas_t *canvas,
                                int center_x,
                                int center_y,
                                int radius,
                                int thickness,
                                uint16_t color)
{
    /* 先算好固定平方值，内层循环只需要整数乘法和比较。 */
    int outer_squared = radius * radius;
    int inner_radius = radius - thickness;
    int inner_squared = inner_radius * inner_radius;
    int y_end = canvas->y_start + canvas->line_count;

    /* Y只遍历当前分条；X只遍历圆的包围盒，减少无意义的整屏扫描。 */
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
 * @param character 需要查询的ASCII字符。
 * @return 指向5列只读点阵数据的指针；字库未包含的字符返回空白字形。
 *
 * 例如某列的最低位为1，表示这一列第0行需要点亮。教学版只保留启动状态和
 * 角度数值实际用到的字符，能直观看出“小字库换取更少Flash”的取舍。
 */
static const uint8_t *get_glyph(char character)
{
    /* 数字连续存放，可以直接用 character - '0' 得到0～9数组下标。 */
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

    /* 数字走数组快速路径，其余符号和大写字母使用switch映射。 */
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

/**
 * @brief 把一个5×7字形按整数倍放大后绘制到分条画布。
 * @param canvas 当前分条画布。
 * @param x 字符左上角X坐标。
 * @param y 字符左上角Y坐标。
 * @param character 要绘制的ASCII字符。
 * @param scale 每个点阵像素在横纵方向放大的倍数。
 * @param color 字符颜色。
 */
static void draw_character(strip_canvas_t *canvas,
                           int x,
                           int y,
                           char character,
                           int scale,
                           uint16_t color)
{
    const uint8_t *glyph = get_glyph(character);
    /* 外两层遍历原始5列×7行点阵，只有置位的点才继续展开成色块。 */
    for (int column = 0; column < 5; ++column) {
        for (int row = 0; row < 7; ++row) {
            if ((glyph[column] & (1U << row)) == 0) {
                continue;
            }
            /* 一个原始点扩展为 scale×scale 个屏幕像素，实现最近邻放大。 */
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

/**
 * @brief 计算一段等宽5×7文字放大后的像素宽度。
 * @param text 以 `\0` 结束的ASCII字符串。
 * @param scale 字形放大倍数。
 * @return 整段文字宽度；空字符串返回0。
 *
 * 每个字符占5列，字符之间留1列，最后一个字符后不需要额外间隔。
 */
static int text_width(const char *text, int scale)
{
    size_t length = strlen(text);
    return length == 0 ? 0 : (int)(length * 6 - 1) * scale;
}

/**
 * @brief 从指定左上角连续绘制一段等宽ASCII文字。
 * @param canvas 当前分条画布。
 * @param x 整段文字左上角X坐标。
 * @param y 整段文字左上角Y坐标。
 * @param text 以 `\0` 结束的字符串。
 * @param scale 字形放大倍数。
 * @param color 文字颜色。
 */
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

/**
 * @brief 为 ST7789 底层请求的一个分条生成圆框和文字像素。
 * @param pixels 底层提供的DMA像素缓冲。
 * @param y_start 当前分条在整屏中的起始行。
 * @param line_count 当前分条包含的行数。
 * @param user_context 指向本帧只读 level_ui_state_t 快照。
 *
 * st7789_display_render() 会从屏幕顶部到底部多次调用本函数。每次都根据同一份
 * 状态快照生成不同Y范围，组合后形成完整一帧，避免分条之间读到不同角度。
 */
static void render_level_strip(uint16_t *pixels,
                               int y_start,
                               int line_count,
                               void *user_context)
{
    /* void* 由显示接口原样传回，在这里恢复为本模块的只读状态类型。 */
    const level_ui_state_t *state = user_context;
    strip_canvas_t canvas = {
        .pixels = pixels,
        .y_start = y_start,
        .line_count = line_count,
    };

    /* 颜色每帧只转换一次，图元函数直接复用已符合屏幕字节序的16位值。 */
    uint16_t black = st7789_display_rgb565(0, 0, 0);
    uint16_t cyan = st7789_display_rgb565(40, 190, 220);
    uint16_t white = st7789_display_rgb565(245, 245, 245);
    int center_x = BOARD_LCD_WIDTH / 2;
    int center_y = BOARD_LCD_HEIGHT / 2;

    /* 图层顺序固定为：背景 -> 圆框 -> 文字 -> 度数符号。 */
    fill_strip(&canvas, black);
    draw_circle_outline(&canvas, center_x, center_y,
                        UI_CIRCLE_RADIUS, UI_CIRCLE_THICKNESS, cyan);

    /* 传感器未就绪时显示启动状态；就绪后固定显示一位小数和显式正负号。 */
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

    /* 根据真实字符串宽度计算左上角，使不同位数的角度都以屏幕中心对齐。 */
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

/**
 * @brief 独立FreeRTOS显示任务，周期性复制状态并刷新整屏。
 * @param argument level_ui_start() 传入、在整个运行期有效的屏幕对象。
 *
 * 状态复制放在临界区内，整屏绘制放在临界区外。这样100Hz传感器任务最多只需
 * 等待一次小结构体复制，不会被SPI传输和逐像素绘图长时间阻塞。
 */
static void level_ui_task(void *argument)
{
    st7789_display_t *display = argument;

    while (true) {
        /* 每帧先取得一致快照，后续所有分条都只读取这份局部变量。 */
        level_ui_state_t state;
        taskENTER_CRITICAL(&s_ui_state_lock);
        state = s_ui_state;
        taskEXIT_CRITICAL(&s_ui_state_lock);

        /* 底层负责分条调度和DMA同步，上层回调只负责生成像素。 */
        esp_err_t err = st7789_display_render(display, render_level_strip, &state);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "界面刷新失败: %s", esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(1000));
        } else {
            /* 刷新成功后主动让出CPU；传感器任务可在此期间按100Hz运行。 */
            vTaskDelay(pdMS_TO_TICKS(UI_REFRESH_PERIOD_MS));
        }
    }
}

/**
 * @brief 清空共享状态并创建唯一的显示任务。
 * @param display 已由 st7789_display_init() 初始化的屏幕对象。
 * @return 成功返回 ESP_OK；参数错误、重复启动或内存不足时返回对应错误码。
 */
esp_err_t level_ui_start(st7789_display_t *display)
{
    /* panel_handle 是底层初始化完成的关键标志，不能只检查外层指针。 */
    if (display == NULL || display->panel_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_ui_started) {
        return ESP_ERR_INVALID_STATE;
    }

    /* 清零后ready=false，第一帧会显示默认START，而不是未初始化的角度。 */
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

    /* 只有任务创建成功后才置位，失败时允许调用者排查后再次尝试。 */
    s_ui_started = true;
    ESP_LOGI(TAG, "教学版圆形角度界面已启动");
    return ESP_OK;
}

/**
 * @brief 发布启动或故障阶段的短文字，并暂时关闭角度显示。
 * @param status 以 `\0` 结束的ASCII字符串；NULL会被安全忽略。
 */
void level_ui_show_startup_status(const char *status)
{
    if (status == NULL) {
        return;
    }

    /* strncpy可能不写终止符，因此复制后显式把最后一字节设为\0。 */
    taskENTER_CRITICAL(&s_ui_state_lock);
    s_ui_state.ready = false;
    strncpy(s_ui_state.startup_status, status,
            sizeof(s_ui_state.startup_status) - 1);
    s_ui_state.startup_status[sizeof(s_ui_state.startup_status) - 1] = '\0';
    taskEXIT_CRITICAL(&s_ui_state_lock);
}

/**
 * @brief 发布最新带符号角度，并将界面切换到测量状态。
 * @param longitudinal_angle_deg 已完成滤波和安装偏差修正的角度，单位为度。
 */
void level_ui_update(float longitudinal_angle_deg)
{
    /* 角度和ready在同一个临界区更新，显示任务不会看到“新状态配旧数值”。 */
    taskENTER_CRITICAL(&s_ui_state_lock);
    s_ui_state.ready = true;
    s_ui_state.angle_deg = longitudinal_angle_deg;
    taskEXIT_CRITICAL(&s_ui_state_lock);
}
