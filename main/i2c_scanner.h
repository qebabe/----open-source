#pragma once

/**
 * @file i2c_scanner.h
 * @brief I2C 地址扫描和 MPU6050 身份检查接口。
 *
 * 扫描器不是水平测量所必需的驱动，而是非常实用的“上电自检”。它把硬件
 * 接线问题尽量提前暴露在串口日志中，然后真正的 mpu6050.c 再接管设备。
 */

#include "driver/i2c_master.h"
#include "esp_err.h"

/**
 * @brief 扫描 I2C 总线，并确认地址 0x68 上的设备是 MPU6050。
 *
 * 扫描结果会写入串口日志，便于初学者排查接线。只有正确识别出
 * MPU6050 才返回 ESP_OK；总线上仅出现其他设备仍会返回 ESP_ERR_NOT_FOUND。
 *
 * @param bus_handle board_i2c_init() 创建的主总线句柄。
 * @return ESP_OK 表示确认 MPU6050；ESP_ERR_NOT_FOUND 表示没有确认到目标。
 */
esp_err_t i2c_scan_and_identify(i2c_master_bus_handle_t bus_handle);
