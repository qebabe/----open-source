#pragma once

/**
 * @file st7789_display.h
 * @brief 不依赖第三方屏幕库的 Arduino SPI ST7789 分条驱动。
 *
 * 上层仍通过回调逐条生成RGB565像素，接口思想与IDF版保持一致。
 */

#include <Arduino.h>

#include "board_config.h"

/**
 * @brief 上层UI分条渲染回调的函数指针类型。
 * @param pixels 容纳 `LCD_WIDTH * line_count` 个RGB565像素的输出缓冲。
 * @param y_start 分条在整屏中的起始行。
 * @param line_count 本次实际需要生成的行数。
 * @param user_context 由调用者传入的不透明上下文。
 */
using StripRenderer = void (*)(uint16_t *pixels,
                               int y_start,
                               int line_count,
                               void *user_context);

class St7789Display {
public:
    /**
     * @brief 配置GPIO与SPI，复位ST7789并进入16位横屏显示模式。
     * @return 初始化命令发送完成后返回 `true`。
     */
    bool begin();

    /**
     * @brief 从顶到底逐条调用UI回调，再同步把像素发送到屏幕。
     * @param renderer 不能为空的分条像素生成函数。
     * @param user_context 原样传给每次 `renderer` 调用的上下文。
     * @return 对象已初始化且回调有效时返回 `true`。
     */
    bool render(StripRenderer renderer, void *user_context);

private:
    /**
     * @brief 在独立SPI事务中发送一个ST7789命令和可选参数。
     * @note 发命令时DC为低，发参数时DC为高。
     */
    void send_command(uint8_t command,
                      const uint8_t *parameters = nullptr,
                      size_t parameter_count = 0);
    /**
     * @brief 在已开始的SPI事务内设置列/行窗口，并进入显存写模式。
     * @note `x_end`/`y_end` 采用C/C++常用的排除式边界，发给屏幕时要减1。
     */
    void set_address_window(int x_start, int y_start, int x_end, int y_end);

    /* Arduino版使用一块同步分条缓冲；IDF版使用两块异步DMA缓冲。 */
    uint16_t strip_buffer_[LCD_WIDTH * LCD_STRIP_LINES] = {0};
    bool initialized_ = false;
};

/**
 * @brief 把RGB888转换成适合SPI字节流的大端RGB565。
 * @return 可直接写入像素缓冲的16位值。
 */
uint16_t st7789_rgb565(uint8_t red, uint8_t green, uint8_t blue);
