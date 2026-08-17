#pragma once

/**
 * @file level_ui.h
 * @brief Arduino版最小圆形角度界面，与IDF版公开接口保持对应。
 */

#include "st7789_display.h"

/**
 * @brief 创建约10FPS的独立FreeRTOS显示任务。
 * @param display 已调用begin()且生命期覆盖整个程序运行期的屏幕对象。
 * @return 创建成功返回true；重复启动或任务创建失败返回false。
 */
bool level_ui_start(St7789Display &display);

/**
 * @brief 发布启动或故障阶段的短ASCII文字。
 * @param status 最多11个字符，例如I2C、HOLD:3、CAL、ERR:MPU。
 */
void level_ui_show_startup_status(const char *status);

/**
 * @brief 发布已经滤波并扣除安装偏差的带符号角度。
 * @param longitudinal_angle_deg 最终纵向角，单位为度。
 */
void level_ui_update(float longitudinal_angle_deg);
