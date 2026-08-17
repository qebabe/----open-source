#pragma once

/**
 * @file level_estimator.h
 * @brief Arduino版互补滤波接口；轴向和数学逻辑与IDF版一致。
 */

#include "mpu6050.h"

/** @brief 互补滤波器跨样本保存的状态，由应用层持有而不是隐藏为全局单例。 */
struct LevelEstimator {
    /** 第一帧是否已用重力角建立绝对基准。 */
    bool initialized = false;
    /** 当前融合后的长轴倾角，范围-90°～+90°。 */
    float longitudinal_angle_deg = 0.0f;
    /** 最近样本的三轴加速度模长，静止时约为1g。 */
    float accel_norm_g = 0.0f;
};

/** @brief 清除历史角和初始化标志，让下一帧重新以重力定位。 */
void level_estimator_reset(LevelEstimator &estimator);

/**
 * @brief 融合当前加速度重力角与板级配置选定的旋转轴陀螺积分。
 * @param estimator 会被原地更新的滤波状态。
 * @param sample 已换算为物理单位的MPU6050样本。
 * @param delta_time_s 与前一帧的真实时间间隔。
 * @return dt在(0, 0.1]内并完成更新时返回 `true`。
 */
bool level_estimator_update(LevelEstimator &estimator,
                            const Mpu6050Sample &sample,
                            float delta_time_s);
