#pragma once

/**
 * @file level_ui.h
 * @brief 教学版电子水平尺的最小用户界面接口。
 *
 * app_main 以100Hz发布最新角度；界面任务低频读取快照并刷新 ST7789。
 * UI 只画一个圆框和圆内角度，便于初学者理解最基本的数据传递与像素绘制。
 */

#include "esp_err.h"

#include "st7789_display.h"

/**
 * @brief 创建并启动水平仪显示任务。
 * @param display 已由 st7789_display_init() 初始化的屏幕对象。
 * @return 创建成功返回 ESP_OK；重复启动返回 ESP_ERR_INVALID_STATE。
 */
esp_err_t level_ui_start(st7789_display_t *display);

/**
 * @brief 在测量尚未就绪时显示简短启动状态。
 * @param status 最多11个 ASCII 字符，例如 `I2C`、`HOLD:3`、`CAL`。
 *
 * @note 当前小字库只覆盖数字和常用大写字母，所以屏幕状态使用
 *       简短 ASCII；串口仍保留完整中文说明。
 */
void level_ui_show_startup_status(const char *status);

/**
 * @brief 更新界面使用的带符号角度快照。
 * @param longitudinal_angle_deg 带符号纵向倾角，单位为度。
 */
void level_ui_update(float longitudinal_angle_deg);
