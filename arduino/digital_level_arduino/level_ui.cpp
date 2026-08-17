/**
 * @file level_ui.cpp
 * @brief Arduino版最小界面：黑色背景、青色圆框和白色角度。
 *
 * 本实现与IDF版使用相同的分条画布、5×7点阵和图层顺序。Arduino底层同步
 * 发送一块分条，IDF底层则用双DMA缓冲异步发送，这是两版最适合对照的部分。
 */

#include "level_ui.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

namespace {
/* 10FPS只影响显示流畅度；传感器采样仍由loop()按100Hz独立推进。 */
constexpr uint32_t UI_REFRESH_PERIOD_MS = 100;
/* Arduino-ESP32的xTaskCreate栈大小参数以字节计。 */
constexpr uint32_t UI_TASK_STACK_SIZE = 3072;
/* UI任务优先级保持较低，避免同步SPI绘图长期占用单核CPU。 */
constexpr UBaseType_t UI_TASK_PRIORITY = 2;
/* 圆框尺寸采用320×240逻辑画布像素，与IDF版保持一致。 */
constexpr int UI_CIRCLE_RADIUS = 92;
constexpr int UI_CIRCLE_THICKNESS = 4;

/** @brief 100Hz测量循环和显示任务共享的最小状态快照。 */
struct UiState {
    /** false显示启动文字，true显示angle_deg。 */
    bool ready = false;
    /** 最多11个可见ASCII字符，最后一字节保留给字符串终止符。 */
    char startup_status[12] = {0};
    /** 已完成滤波和安装偏差修正的最终角度，单位为度。 */
    float angle_deg = 0.0f;
};

/** @brief 当前同步SPI分条在整屏中的范围。 */
struct StripCanvas {
    /** 指向St7789Display持有的同步RGB565分条缓冲。 */
    uint16_t *pixels;
    /** 当前缓冲对应整屏的第一行。 */
    int y_start;
    /** 本次实际行数；屏高不能整除时最后一条可能更小。 */
    int line_count;
};

/* 两个任务共享的状态，以及只保护小结构复制的ESP32临界区锁。 */
UiState ui_state;
portMUX_TYPE ui_state_mux = portMUX_INITIALIZER_UNLOCKED;
/* 防止两个UI任务同时争用同一个SPI对象和共享状态。 */
bool ui_started = false;

/**
 * @brief 写入当前分条内的一个逻辑屏幕像素。
 * @param canvas 当前分条画布。
 * @param x 逻辑整屏X坐标，范围0～319。
 * @param y 逻辑整屏Y坐标，范围0～239。
 * @param color 已换成屏幕字节序的RGB565颜色。
 *
 * 所有图元统一经过这里做整屏与分条裁剪，避免每个图元重复计算局部下标。
 */
void set_pixel(StripCanvas &canvas, int x, int y, uint16_t color)
{
    /* Y必须落在当前分条；其他条的像素会在后续回调中处理。 */
    if (x < 0 || x >= LCD_WIDTH ||
        y < canvas.y_start || y >= canvas.y_start + canvas.line_count) {
        return;
    }
    /* 分条缓冲第0行对应整屏y_start，所以先减去纵向偏移。 */
    canvas.pixels[(y - canvas.y_start) * LCD_WIDTH + x] = color;
}

/**
 * @brief 用单一颜色覆盖当前整块分条缓冲。
 * @note 缓冲会跨帧复用，每帧先清背景才能避免旧像素形成拖影。
 */
void fill_strip(StripCanvas &canvas, uint16_t color)
{
    size_t pixel_count = LCD_WIDTH * canvas.line_count;
    for (size_t index = 0; index < pixel_count; ++index) {
        canvas.pixels[index] = color;
    }
}

/**
 * @brief 通过比较内外半径平方绘制圆形边框。
 *
 * 只有 `inner² <= dx²+dy² <= outer²` 的像素会着色。比较平方值与比较真实
 * 距离等价，却不需要在内层循环调用sqrt()，适合嵌入式逐像素绘图。
 */
void draw_circle_outline(StripCanvas &canvas,
                         int center_x,
                         int center_y,
                         int radius,
                         int thickness,
                         uint16_t color)
{
    /* 固定值提前计算，像素循环只保留整数乘法和比较。 */
    int outer_squared = radius * radius;
    int inner_radius = radius - thickness;
    int inner_squared = inner_radius * inner_radius;
    int y_end = canvas.y_start + canvas.line_count;

    for (int y = canvas.y_start; y < y_end; ++y) {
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
 * @brief 返回教学界面实际用到的5×7 ASCII点阵。
 * @param character 待查询字符。
 * @return 五列只读点阵；未知字符返回全0空白，避免越界。
 *
 * 每个字节代表一列，低7位代表7行。只保留实际字符能减少Flash占用，也让
 * 初学者清楚看到“字体”最终仍是一组像素位图。
 */
const uint8_t *get_glyph(char character)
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

/**
 * @brief 按整数倍放大并绘制一个5×7点阵字符。
 * @param scale 每个原始点扩展成的正方形边长。
 *
 * 先遍历5列×7行，只对置位点展开scale×scale色块，这就是最近邻放大。
 */
void draw_character(StripCanvas &canvas,
                    int x,
                    int y,
                    char character,
                    int scale,
                    uint16_t color)
{
    const uint8_t *glyph = get_glyph(character);
    for (int column = 0; column < 5; ++column) {
        for (int row = 0; row < 7; ++row) {
            if ((glyph[column] & (1U << row)) == 0) continue;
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
 * @brief 计算5列字形加1列间距组成的等宽字符串像素宽度。
 * @return `(字符数×6-1)×scale`；减1是去掉末字符后的多余间距。
 */
int text_width(const char *text, int scale)
{
    size_t length = strlen(text);
    return length == 0 ? 0 : static_cast<int>(length * 6 - 1) * scale;
}

/** @brief 从指定左上角按6列步长连续绘制ASCII字符串。 */
void draw_text(StripCanvas &canvas,
               int x,
               int y,
               const char *text,
               int scale,
               uint16_t color)
{
    for (size_t index = 0; text[index] != '\0'; ++index) {
        draw_character(canvas,
                       x + static_cast<int>(index) * 6 * scale,
                       y,
                       text[index],
                       scale,
                       color);
    }
}

/**
 * @brief 根据同一份状态快照生成当前Y范围内的完整图层。
 * @param pixels 屏幕驱动提供的同步分条缓冲。
 * @param y_start 当前条在整屏中的第一行。
 * @param line_count 当前条实际行数。
 * @param user_context 指向本帧只读UiState快照。
 *
 * 一帧会多次进入该回调，但所有分条共享同一快照，避免上下屏显示不同角度。
 */
void render_level_strip(uint16_t *pixels,
                        int y_start,
                        int line_count,
                        void *user_context)
{
    /* StripRenderer只能传void*，回调内部恢复成真实的只读类型。 */
    const auto *state = static_cast<const UiState *>(user_context);
    StripCanvas canvas{pixels, y_start, line_count};
    uint16_t black = st7789_rgb565(0, 0, 0);
    uint16_t cyan = st7789_rgb565(40, 190, 220);
    uint16_t white = st7789_rgb565(245, 245, 245);
    int center_x = LCD_WIDTH / 2;
    int center_y = LCD_HEIGHT / 2;

    /* 固定图层顺序：背景 -> 圆框 -> 文字 -> 度数符号。 */
    fill_strip(canvas, black);
    draw_circle_outline(canvas, center_x, center_y,
                        UI_CIRCLE_RADIUS, UI_CIRCLE_THICKNESS, cyan);

    /* 启动状态字符更多用3倍；角度用4倍并显式显示正负号。 */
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

    /* 根据当前字符串真实宽度居中，避免正负号和位数变化造成偏移。 */
    int width = text_width(text, scale);
    int text_x = center_x - width / 2;
    int text_y = center_y - (7 * scale) / 2;
    draw_text(canvas, text_x, text_y, text, scale, white);

    if (state->ready) {
        draw_circle_outline(canvas,
                            text_x + width + 7,
                            text_y + 3,
                            4,
                            2,
                            white);
    }
}

/**
 * @brief 约10FPS复制共享状态，在锁外同步生成并发送完整一帧。
 * @param argument 指向setup()阶段初始化、全局长期存在的St7789Display对象。
 *
 * 临界区只包含一次小结构复制。逐像素绘图和同步SPI发送都在锁外执行，
 * 否则100Hz loop()会被长时间阻塞，系统调度也可能受到影响。
 */
void ui_task(void *argument)
{
    auto *display = static_cast<St7789Display *>(argument);
    TickType_t previous_wake = xTaskGetTickCount();
    while (true) {
        /* 一帧只取一次状态，后续所有分条读取局部副本。 */
        UiState snapshot;
        portENTER_CRITICAL(&ui_state_mux);
        snapshot = ui_state;
        portEXIT_CRITICAL(&ui_state_mux);

        if (!display->render(render_level_strip, &snapshot)) {
            Serial.println("[level_ui] 屏幕刷新失败");
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        vTaskDelayUntil(&previous_wake, pdMS_TO_TICKS(UI_REFRESH_PERIOD_MS));
    }
}
}

/**
 * @brief 清空共享状态并创建唯一的FreeRTOS显示任务。
 * @param display 已初始化且在整个程序运行期有效的屏幕对象。
 * @return 任务创建成功返回true；重复启动或内存不足返回false。
 */
bool level_ui_start(St7789Display &display)
{
    /* 两个任务会争用同一SPI对象，所以重复调用被明确拒绝。 */
    if (ui_started) return false;

    /* 在任务开始读取前建立确定的未就绪状态，首帧会显示START。 */
    portENTER_CRITICAL(&ui_state_mux);
    ui_state = UiState{};
    portEXIT_CRITICAL(&ui_state_mux);

    /* 参数依次为入口、名称、栈字节数、对象指针、优先级和可选任务句柄。 */
    BaseType_t result = xTaskCreate(ui_task,
                                    "level_ui",
                                    UI_TASK_STACK_SIZE,
                                    &display,
                                    UI_TASK_PRIORITY,
                                    nullptr);
    if (result != pdPASS) return false;

    ui_started = true;
    Serial.println("[level_ui] 教学版圆形角度界面已启动");
    return true;
}

/**
 * @brief 发布启动/故障文字并把界面切换到未就绪状态。
 * @param status 以\0结束的ASCII字符串；nullptr会被安全忽略。
 */
void level_ui_show_startup_status(const char *status)
{
    if (status == nullptr) return;

    /* strncpy可能不写终止符，所以复制后显式封住最后一字节。 */
    portENTER_CRITICAL(&ui_state_mux);
    ui_state.ready = false;
    strncpy(ui_state.startup_status, status, sizeof(ui_state.startup_status) - 1);
    ui_state.startup_status[sizeof(ui_state.startup_status) - 1] = '\0';
    portEXIT_CRITICAL(&ui_state_mux);
}

/**
 * @brief 发布最新最终角度并切换到测量显示。
 * @param longitudinal_angle_deg 已经滤波并扣除安装偏差的角度。
 */
void level_ui_update(float longitudinal_angle_deg)
{
    /* ready与角度在同一临界区更新，UI不会看到“新状态配旧角度”。 */
    portENTER_CRITICAL(&ui_state_mux);
    ui_state.ready = true;
    ui_state.angle_deg = longitudinal_angle_deg;
    portEXIT_CRITICAL(&ui_state_mux);
}
