#pragma once

/**
 * @file mpu6050.h
 * @brief MPU6050 I2C 驱动的公开数据类型和函数。
 *
 * 驱动层负责寄存器通信与单位换算，不负责决定“是否水平”。调用关系是：
 * app_main -> mpu6050_read_sample -> level_estimator_update。
 */

#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

/** MPU6050 设备实例；应用层创建一个结构体并在整个运行期间保存。 */
typedef struct {
    /** ESP-IDF 新版 I2C 主机驱动分配的设备句柄。 */
    i2c_master_dev_handle_t device_handle;
    /** 七位 I2C 地址，当前硬件为0x68。 */
    uint8_t address;
    /** 开机静止校准得到的三轴陀螺仪零偏，单位°/s。 */
    float gyro_bias_dps_x;
    float gyro_bias_dps_y;
    float gyro_bias_dps_z;
} mpu6050_handle_t;

/**
 * 一次14字节突发读取得到的数据。
 * raw 字段保留芯片原始16位值；浮点字段已经换算成 g、°C 和 °/s。
 */
typedef struct {
    int16_t accel_raw_x;
    int16_t accel_raw_y;
    int16_t accel_raw_z;
    int16_t temperature_raw;
    int16_t gyro_raw_x;
    int16_t gyro_raw_y;
    int16_t gyro_raw_z;

    float accel_g_x;
    float accel_g_y;
    float accel_g_z;
    float temperature_c;
    float gyro_dps_x;
    float gyro_dps_y;
    float gyro_dps_z;
} mpu6050_sample_t;

/**
 * @brief 初始化 MPU6050。
 *
 * 配置为±2g、±250°/s、44Hz DLPF 和 100Hz 寄存器更新率。
 *
 * @param sensor 调用者提供且已清零的设备实例。
 * @param bus_handle board_i2c_get_bus() 返回的总线句柄。
 * @param address 七位设备地址，本项目传入0x68。
 * @return 身份检查和寄存器配置都成功时返回 ESP_OK。
 */
esp_err_t mpu6050_init(mpu6050_handle_t *sensor,
                       i2c_master_bus_handle_t bus_handle,
                       uint8_t address);

/**
 * @brief 从 0x3B 开始一次读取14字节，保证各轴来自同一帧。
 * @param sensor 已初始化设备。
 * @param sample 输出数据结构。
 */
esp_err_t mpu6050_read_sample(mpu6050_handle_t *sensor, mpu6050_sample_t *sample);

/**
 * @brief 在传感器静止时采集样本，计算并应用三轴陀螺仪零偏。
 *
 * 如果采集期间的陀螺仪标准差过大，将拒绝本次校准。
 * @param sample_count 校准样本数，至少为2。
 * @param sample_interval_ms 相邻样本间隔，单位毫秒。
 */
esp_err_t mpu6050_calibrate_gyro(mpu6050_handle_t *sensor,
                                 uint16_t sample_count,
                                 uint32_t sample_interval_ms);
