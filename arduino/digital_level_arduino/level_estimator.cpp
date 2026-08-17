/**
 * @file level_estimator.cpp
 * @brief 按板级轴向映射融合加速度重力角与陀螺仪积分。
 */

#include "level_estimator.h"

#include <math.h>

#include "board_config.h"

namespace {
/*
 * Arduino.h 已经把 RAD_TO_DEG 定义为宏，因此项目常量必须使用
 * 不冲突的名称。如果仍声明 `constexpr float RAD_TO_DEG`，预处理器
 * 会先把标识符替换成数字，导致 `expected unqualified-id` 编译错误。
 */
constexpr float RADIANS_TO_DEGREES = 57.2957795f;
constexpr float FILTER_TAU_S = 0.5f;
constexpr float ACCEL_NORM_MIN_G = 0.70f;
constexpr float ACCEL_NORM_MAX_G = 1.30f;
constexpr float MAX_VALID_DELTA_TIME_S = 0.10f;

/** @brief 将角度限制在教学界面表达的-90°～+90°区间。 */
float clamp_angle(float angle_deg)
{
    if (angle_deg > 90.0f) return 90.0f;
    if (angle_deg < -90.0f) return -90.0f;
    return angle_deg;
}
}

/**
 * @brief 用默认构造值整体覆盖旧状态。
 * @note `LevelEstimator{}` 会使用结构中每个字段的就地初始值，比逐字段清零更不易漏项。
 */
void level_estimator_reset(LevelEstimator &estimator)
{
    estimator = LevelEstimator{};
}

/**
 * @brief 根据当前样本推进一次互补滤波，输出不依赖开机姿态的绝对倾角。
 */
bool level_estimator_update(LevelEstimator &estimator,
                            const Mpu6050Sample &sample,
                            float delta_time_s)
{
    if (delta_time_s <= 0.0f || delta_time_s > MAX_VALID_DELTA_TIME_S) {
        return false;
    }

    /* 加速度向量模长近似1g时，才把它当作可靠的重力观测。 */
    estimator.accel_norm_g = sqrtf(sample.accel_g_x * sample.accel_g_x +
                                   sample.accel_g_y * sample.accel_g_y +
                                   sample.accel_g_z * sample.accel_g_z);

    /*
     * 长轴由board_config.h统一映射。横截面合分量通过总模长扣除长轴分量得到，
     * 因而更换安装轴时不需要重写其余两个轴的公式。
     */
    float longitudinal_g = LEVEL_LONGITUDINAL_ACCEL(sample);
    float transverse_squared_g = estimator.accel_norm_g * estimator.accel_norm_g -
                                 longitudinal_g * longitudinal_g;
    if (transverse_squared_g < 0.0f) {
        /* 浮点舍入可能产生极小负数，开方前限制为0。 */
        transverse_squared_g = 0.0f;
    }
    float transverse_g = sqrtf(transverse_squared_g);
    float accel_angle_deg = atan2f(-longitudinal_g,
                                   transverse_g) * RADIANS_TO_DEGREES;

    /* 第一帧没有历史角可供积分，必须直接使用重力角建立绝对基准。 */
    if (!estimator.initialized) {
        estimator.longitudinal_angle_deg = accel_angle_deg;
        estimator.initialized = true;
        return true;
    }

    /* 陀螺预测 = 上一帧角 + 实物旋转轴角速度 × 真实dt。 */
    float gyro_angle_deg = clamp_angle(estimator.longitudinal_angle_deg +
                                       LEVEL_GYRO_SIGN *
                                       LEVEL_ROTATION_GYRO(sample) *
                                       delta_time_s);
    if (estimator.accel_norm_g >= ACCEL_NORM_MIN_G &&
        estimator.accel_norm_g <= ACCEL_NORM_MAX_G) {
        /* alpha根据真实dt自动调整；100Hz附近主要保留平滑陀螺预测。 */
        float alpha = FILTER_TAU_S / (FILTER_TAU_S + delta_time_s);
        estimator.longitudinal_angle_deg = clamp_angle(
            alpha * gyro_angle_deg + (1.0f - alpha) * accel_angle_deg);
    } else {
        /* 剧烈线性运动时加速度不再等于重力，本帧临时只信陀螺仪。 */
        estimator.longitudinal_angle_deg = gyro_angle_deg;
    }
    return true;
}
