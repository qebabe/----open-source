/**
 * @file level_estimator.c
 * @brief 用互补滤波融合重力倾角与陀螺仪角速度。
 *
 * 加速度计长期稳定、但运动时会受线性加速度干扰；陀螺仪短期平滑、但积分会
 * 漂移。互补滤波让两者各自发挥优势。该算法输出尺身长轴相对水平面的绝对
 * 倾角，不会把“开机姿态”错误地当成0°。
 */

#include "level_estimator.h"

#include <math.h>
#include <stddef.h>

#include "board_config.h"

/* atan2f 返回弧度，乘 RAD_TO_DEG 转为用户更熟悉的角度。 */
#define RAD_TO_DEG                    57.2957795f
/* 时间常数越大越信任陀螺仪，越小越快回归加速度重力角。 */
#define COMPLEMENTARY_FILTER_TAU_S    0.5f
/* 只有加速度模长接近1g时，才认为加速度主要来自重力。 */
#define ACCEL_NORM_MIN_G              0.70f
#define ACCEL_NORM_MAX_G              1.30f
#define MAX_VALID_DELTA_TIME_S        0.10f

/**
 * @brief 将长轴倾角限制在本教学项目显示的-90°～+90°范围。
 * @param angle_deg 待限制的角度。
 * @return 范围内保持原值，越界时返回对应边界。
 */
static float clamp_longitudinal_angle(float angle_deg)
{
    /* 本项目只表达 -90° 到 +90°，限制快速翻动时的积分越界。 */
    if (angle_deg > 90.0f) {
        return 90.0f;
    }
    if (angle_deg < -90.0f) {
        return -90.0f;
    }
    return angle_deg;
}

/**
 * @brief 清除滤波历史，让下一帧用重力角建立初始基准。
 * @param estimator 需要重置的滤波器状态；`NULL` 会被安全忽略。
 */
void level_estimator_reset(level_estimator_t *estimator)
{
    if (estimator == NULL) {
        return;
    }

    estimator->initialized = false;
    estimator->longitudinal_angle_deg = 0.0f;
    estimator->accel_norm_g = 0.0f;
}

/**
 * @brief 用当前 IMU 样本和真实时间间隔更新绝对纵向倾角。
 * @param estimator 保存上一帧融合角的持久状态。
 * @param sample MPU6050 驱动输出的物理量样本。
 * @param delta_time_s 与上一帧之间的真实秒数，有效范围为(0, 0.1]。
 * @return 参数和时间合法时返回 `ESP_OK`，否则返回 `ESP_ERR_INVALID_ARG`。
 */
esp_err_t level_estimator_update(level_estimator_t *estimator,
                                 const mpu6050_sample_t *sample,
                                 float delta_time_s)
{
    if (estimator == NULL || sample == NULL ||
        delta_time_s <= 0.0f || delta_time_s > MAX_VALID_DELTA_TIME_S) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 静止时三轴向量模长约为1g，可用来判断当前重力角是否可信。 */
    estimator->accel_norm_g = sqrtf(sample->accel_g_x * sample->accel_g_x +
                                    sample->accel_g_y * sample->accel_g_y +
                                    sample->accel_g_z * sample->accel_g_z);

    /*
     * 尺身长轴在实物中对应 MPU6050 哪一轴，由 board_config.h 集中映射。
     * 横向合分量由总模长扣除长轴分量得到，因此轴向调换后算法不变。
     */
    float accel_longitudinal_g = BOARD_LEVEL_LONGITUDINAL_ACCEL((*sample));
    float transverse_squared_g = estimator->accel_norm_g * estimator->accel_norm_g -
                                 accel_longitudinal_g * accel_longitudinal_g;
    if (transverse_squared_g < 0.0f) {
        /* 浮点舍入可能产生极小负数，开方前限制0。 */
        transverse_squared_g = 0.0f;
    }
    float accel_transverse_g = sqrtf(transverse_squared_g);
    float accel_longitudinal_deg = atan2f(-accel_longitudinal_g,
                                          accel_transverse_g) * RAD_TO_DEG;

    if (!estimator->initialized) {
        estimator->longitudinal_angle_deg = accel_longitudinal_deg;
        estimator->initialized = true;
        return ESP_OK;
    }

    /* 角度预测 = 上一时刻角度 + 实物旋转轴角速度 × 时间。 */
    float gyro_longitudinal_deg = clamp_longitudinal_angle(
        estimator->longitudinal_angle_deg +
        BOARD_LEVEL_GYRO_SIGN * BOARD_LEVEL_ROTATION_GYRO((*sample)) * delta_time_s);

    if (estimator->accel_norm_g >= ACCEL_NORM_MIN_G &&
        estimator->accel_norm_g <= ACCEL_NORM_MAX_G) {
        /*
         * alpha 会根据真实 dt 自动变化：100Hz时约0.98，即每帧主要保留
         * 平滑的陀螺预测，同时用少量重力角不断消除长期漂移。
         */
        float alpha = COMPLEMENTARY_FILTER_TAU_S /
                      (COMPLEMENTARY_FILTER_TAU_S + delta_time_s);
        estimator->longitudinal_angle_deg = clamp_longitudinal_angle(
            alpha * gyro_longitudinal_deg +
            (1.0f - alpha) * accel_longitudinal_deg);
    } else {
        /* 剧烈移动时加速度不再只代表重力，短时只信任陀螺仪。 */
        estimator->longitudinal_angle_deg = gyro_longitudinal_deg;
    }

    return ESP_OK;
}
