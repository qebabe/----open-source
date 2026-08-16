#pragma once

/**
 * @file board_i2c.h
 * @brief 板级 I2C 总线模块的公开接口。
 *
 * .h 文件只声明“外部可以调用什么”；具体实现放在同名 .c 中。app_main 和
 * MPU6050 驱动通过这里取得同一个总线句柄，避免不同模块重复初始化硬件。
 */

#include "driver/i2c_master.h"
#include "esp_err.h"

/**
 * @brief 初始化板级 I2C 主总线。
 *
 * 当前总线上只挂载 MPU6050。把总线初始化单独封装，是为了让应用层
 * 不必关心 I2C 端口号和引脚；重复调用不会重复创建驱动。
 *
 * @return ESP_OK 表示成功；其他 esp_err_t 可用 esp_err_to_name() 转成文字。
 */
esp_err_t board_i2c_init(void);

/**
 * @brief 获取已初始化的 I2C 总线句柄。
 *
 * @return 总线句柄；尚未初始化时返回 NULL。
 */
i2c_master_bus_handle_t board_i2c_get_bus(void);
