#pragma once

/**
 * @file st7789_display.h
 * @brief ST7789 SPI 屏幕底层驱动及分条渲染接口。
 *
 * 本层只关心“把像素送到屏幕”，不关心水平仪画什么。level_ui.c 通过
 * st7789_strip_renderer_t 回调逐条生成像素，两层因此可以独立演进。
 */

#include <stdint.h>

#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

typedef struct {
    /** ESP-IDF esp_lcd 的 SPI IO 与面板句柄。 */
    esp_lcd_panel_io_handle_t io_handle;
    esp_lcd_panel_handle_t panel_handle;
    /** DMA完成回调释放的计数信号量。 */
    SemaphoreHandle_t transfer_done;
    /** 两块可被 SPI DMA 直接访问的20行像素缓冲。 */
    uint16_t *strip_buffers[2];
} st7789_display_t;

/**
 * @brief 分条渲染回调类型，y_start 和 line_count 使用屏幕绝对坐标。
 * @param pixels 调用者需要填满的 RGB565 缓冲区。
 * @param user_context 由 st7789_display_render() 原样传回的上下文。
 */
typedef void (*st7789_strip_renderer_t)(uint16_t *pixels,
                                       int y_start,
                                       int line_count,
                                       void *user_context);

/** @brief 初始化320x240横屏 ST7789、SPI总线、DMA缓冲和同步对象。 */
esp_err_t st7789_display_init(st7789_display_t *display);

/**
 * @brief 使用双DMA分条缓冲刷新整屏，重叠渲染和SPI传输。
 * @param renderer 负责为每一条生成像素的回调函数。
 * @param user_context 传给回调的自定义上下文。
 */
esp_err_t st7789_display_render(st7789_display_t *display,
                                st7789_strip_renderer_t renderer,
                                void *user_context);

/** @brief 将三个8位 RGB 分量转换为 ST7789 使用的大端 RGB565。 */
uint16_t st7789_display_rgb565(uint8_t red, uint8_t green, uint8_t blue);
