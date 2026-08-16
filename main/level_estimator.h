#pragma once

/**
 * @file level_estimator.h
 * @brief 将 MPU6050 原始物理量融合成稳定纵向倾角。
 *
 * 该模块只负责数学算法，不直接访问 I2C、屏幕或 GPIO。这种“驱动与算法
 * 分离”的结构便于单独测试，也方便以后把 MPU6050 换成其他 IMU。
 */

#include <stdbool.h>

#include "esp_err.h"

#include "mpu6050.h"

/** 互补滤波器需要跨采样周期保存的状态。 */
typedef struct {
    /** false 表示还没有第一帧，第一帧将直接采用重力角初始化。 */
    bool initialized;
    /** 当前融合后的带符号纵向角，范围限制在 -90° 到 +90°。 */
    float longitudinal_angle_deg;
    /** 最近样本的三轴加速度模长，用于判断是否存在明显运动加速度。 */
    float accel_norm_g;
} level_estimator_t;

/** @brief 清空滤波器状态；传入 NULL 时安全返回。 */
void level_estimator_reset(level_estimator_t *estimator);

/**
 * @brief 使用加速度倾角和陀螺仪角速度更新互补滤波器。
 *
 * @param delta_time_s 两次样本间隔，单位为秒。
 * @param estimator 调用者持有的滤波状态。
 * @param sample MPU6050 驱动已换算为物理单位的一帧数据。
 * @return 参数和时间间隔有效时返回 ESP_OK。
 */
esp_err_t level_estimator_update(level_estimator_t *estimator,
                                 const mpu6050_sample_t *sample,
                                 float delta_time_s);
