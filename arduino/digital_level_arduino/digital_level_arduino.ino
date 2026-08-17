/**
 * @file digital_level_arduino.ino
 * @brief Arduino版教学入口，对应ESP-IDF版的 main/app_main.c。
 *
 * 两套实现使用相同的硬件参数、MPU6050寄存器配置、静止校准、互补滤波和
 * 最小圆形界面。区别主要在框架接口：Arduino使用setup()/loop()、Wire和SPI，
 * IDF使用app_main()、显式驱动句柄、esp_lcd和DMA完成回调。
 */

#include <Arduino.h>

#include "board_config.h"
#include "board_i2c.h"
#include "i2c_scanner.h"
#include "level_estimator.h"
#include "level_ui.h"
#include "mpu6050.h"
#include "st7789_display.h"

namespace {
/* 这些对象必须跨越setup()和loop()长期存在，不能创建为setup()局部变量。 */
Mpu6050Handle mpu6050;
LevelEstimator estimator;
St7789Display display;

/* system_ready=false时loop()只等待，避免初始化失败后继续访问无效外设。 */
bool system_ready = false;
/* 两个32位微秒时间戳分别用于真实dt和无累计漂移的10ms截止时间调度。 */
uint32_t previous_sample_us = 0;
uint32_t next_sample_us = 0;
/* 100Hz主循环每累计50个有效样本输出一次串口摘要。 */
unsigned int log_divider = 0;

/**
 * @brief 发布屏幕错误码并输出中文排查提示。
 * @param screen_status 圆内显示的短ASCII错误码。
 * @param message 串口打印的具体失败原因。
 */
void report_fatal_error(const char *screen_status, const char *message)
{
    level_ui_show_startup_status(screen_status);
    Serial.printf("[digital_level] 致命错误: %s\n", message);
    Serial.println("[digital_level] 请排查后按开发板复位键重试");
}
}

/**
 * @brief Arduino单次启动入口，按依赖顺序初始化屏幕、总线和传感器。
 *
 * Arduino-ESP32核心会自动创建运行环境并调用setup()，用户不需要编写main()。
 * 屏幕最先启动，使I2C自检和静止校准阶段都能显示当前状态。
 */
void setup()
{
    /* 稍等300ms让USB CDC或串口监视器有机会连接，避免丢失第一批日志。 */
    Serial.begin(115200);
    delay(300);
    Serial.println();
    Serial.println("[digital_level] ESP32-C3 Arduino电子水平仪教学版启动");

    if (!display.begin()) {
        Serial.println("[digital_level] ST7789初始化失败");
        return;
    }
    if (!level_ui_start(display)) {
        Serial.println("[digital_level] 显示任务创建失败");
        return;
    }

    level_ui_show_startup_status("I2C");
    if (!board_i2c_init()) {
        report_fatal_error("ERR:I2C", "I2C总线初始化失败");
        return;
    }
    if (!i2c_scan_and_identify()) {
        report_fatal_error("ERR:MPU", "未确认到MPU6050");
        return;
    }

    level_ui_show_startup_status("MPU");
    if (!mpu6050_init(mpu6050, MPU6050_I2C_ADDRESS)) {
        report_fatal_error("ERR:MPU", "MPU6050驱动初始化失败");
        return;
    }

    /*
     * 校准只估计陀螺仪静止零偏，不要求设备处于水平面，也不会自动校准
     * 加速度计或外壳安装偏差。倒计时期间必须保持整个模块静止。
     */
    char countdown_status[12];
    for (int countdown = 3; countdown > 0; --countdown) {
        snprintf(countdown_status, sizeof(countdown_status), "HOLD:%d", countdown);
        level_ui_show_startup_status(countdown_status);
        Serial.printf("[digital_level] 保持静止，%d秒后开始陀螺仪校准\n", countdown);
        delay(1000);
    }

    /*
     * Arduino版驱动用bool表达校准结果，无法像IDF的esp_err_t细分“移动”和
     * “读取失败”。教学版统一按可恢复校准失败处理，显示MOVE并在2秒后重试。
     */
    while (true) {
        level_ui_show_startup_status("CAL");
        if (mpu6050_calibrate_gyro(mpu6050, 300, 10)) {
            break;
        }
        level_ui_show_startup_status("MOVE");
        Serial.println("[digital_level] 校准失败，保持静止并在2秒后重试");
        delay(2000);
    }

    level_estimator_reset(estimator);
    /* 校准结束后重新建立时间基准，不能把数秒校准时间当成第一帧dt。 */
    previous_sample_us = micros();
    next_sample_us = previous_sample_us;
    system_ready = true;
    Serial.println("[digital_level] 开始100Hz绝对倾角测量");
}

/**
 * @brief Arduino循环入口，按10ms截止时间推进采样、滤波、显示和日志。
 */
void loop()
{
    if (!system_ready) {
        /* 初始化失败后仍主动让出CPU，显示任务可以持续显示错误码。 */
        delay(1000);
        return;
    }

    /* micros()约71分钟回绕；有符号差值判断和无符号减法都能跨回绕工作。 */
    uint32_t now_us = micros();
    if (static_cast<int32_t>(now_us - next_sample_us) < 0) {
        delay(1);
        return;
    }
    /* 从旧截止时间累加而不是使用now+10ms，避免每轮执行耗时形成累计漂移。 */
    next_sample_us += 10000U;

    float delta_time_s = static_cast<uint32_t>(now_us - previous_sample_us) /
                         1000000.0f;
    previous_sample_us = now_us;

    Mpu6050Sample sample;
    if (!mpu6050_read_sample(mpu6050, sample)) {
        Serial.println("[digital_level] MPU6050读取失败");
        return;
    }
    if (!level_estimator_update(estimator, sample, delta_time_s)) {
        Serial.printf("[digital_level] 滤波更新拒绝异常dt=%.4fs\n", delta_time_s);
        /* 严重超时后从当前时刻重建截止时间，防止连续追赶已经错过的周期。 */
        next_sample_us = now_us + 10000U;
        return;
    }

    float angle_deg = estimator.longitudinal_angle_deg -
                      LEVEL_INSTALLATION_OFFSET_DEG;
    level_ui_update(angle_deg);

    if (++log_divider >= 50) {
        log_divider = 0;
        Serial.printf("[digital_level] 角度=%+7.2f°，加速度模长=%.3fg\n",
                      angle_deg,
                      estimator.accel_norm_g);
    }
}
