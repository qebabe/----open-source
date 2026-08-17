#pragma once

/**
 * @file mpu6050.h
 * @brief Arduino Wire 版 MPU6050 驱动公开类型和函数。
 */

#include <Arduino.h>

/**
 * @brief MPU6050 驱动在多次调用之间必须保留的状态。
 *
 * Arduino `Wire` 不为每个从机创建句柄，所以这个结构保存设备地址、
 * 初始化标志以及校准得到的三轴陀螺零偏。
 */
struct Mpu6050Handle {
    /** 七位 I2C 地址，GY-521 在 AD0 为低时通常是0x68。 */
    uint8_t address = 0;
    /** 只有身份校验和所有寄存器配置成功后才为 true。 */
    bool initialized = false;
    /** 静止校准得到的三轴零偏，单位为度/秒。 */
    float gyro_bias_dps_x = 0.0f;
    float gyro_bias_dps_y = 0.0f;
    float gyro_bias_dps_z = 0.0f;
};

/**
 * @brief 一次突发读取产生的完整样本。
 *
 * 同时保留原始整数与物理量，方便初学者对照数据手册和调试。
 */
struct Mpu6050Sample {
    /** 加速度、温度和陀螺仪的原始16位补码。 */
    int16_t accel_raw_x = 0;
    int16_t accel_raw_y = 0;
    int16_t accel_raw_z = 0;
    int16_t temperature_raw = 0;
    int16_t gyro_raw_x = 0;
    int16_t gyro_raw_y = 0;
    int16_t gyro_raw_z = 0;

    /** 换算后的加速度（g）、温度（℃）和角速度（°/s）。 */
    float accel_g_x = 0.0f;
    float accel_g_y = 0.0f;
    float accel_g_z = 0.0f;
    float temperature_c = 0.0f;
    float gyro_dps_x = 0.0f;
    float gyro_dps_y = 0.0f;
    float gyro_dps_z = 0.0f;
};

/**
 * @brief 检查芯片身份，唤醒传感器并配置量程、滤波和样本率。
 * @param sensor 调用者持有的驱动状态。
 * @param address 七位I2C地址。
 * @return 全部成功返回 `true`。
 */
bool mpu6050_init(Mpu6050Handle &sensor, uint8_t address);

/**
 * @brief 读取一帧连续14字节，拆包并换算成物理单位。
 */
bool mpu6050_read_sample(Mpu6050Handle &sensor, Mpu6050Sample &sample);

/**
 * @brief 在模块静止时统计陀螺仪零偏，并拒绝校准期间的移动数据。
 * @param sensor 成功后会写入三轴零偏的驱动状态。
 * @param sample_count 样本数，至少为2。
 * @param sample_interval_ms 样本间隔毫秒数。
 * @return 数据完整且标准差不超限时返回 `true`。
 * @note 只需静止，不需要放在已知水平面。
 */
bool mpu6050_calibrate_gyro(Mpu6050Handle &sensor,
                            uint16_t sample_count,
                            uint32_t sample_interval_ms);
