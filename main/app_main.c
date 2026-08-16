/**
 * @file app_main.c
 * @brief 教学版应用入口：初始化屏幕和传感器，然后持续计算并显示倾角。
 *
 * 本文件只负责组织模块。I2C、MPU6050、滤波算法和像素绘制分别放在独立
 * 文件中，初学者可以沿着“采样 -> 估算 -> 显示”的数据流逐层阅读。
 */

#include <stdbool.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "board_i2c.h"
#include "i2c_scanner.h"
#include "level_estimator.h"
#include "level_ui.h"
#include "mpu6050.h"
#include "st7789_display.h"

static const char *TAG = "digital_level_lesson";

/**
 * @brief 屏幕任务启动后遇到致命错误时，保持对象生命期并显示错误码。
 */
static void stay_in_fatal_state(const char *screen_status, const char *log_message)
{
    level_ui_show_startup_status(screen_status);
    ESP_LOGE(TAG, "%s；测量已停止，请检查接线后重启", log_message);

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "ESP32-C3 电子水平仪教学版启动");
    ESP_LOGI(TAG, "I2C: SDA=GPIO%d, SCL=GPIO%d",
             BOARD_I2C_PIN_SDA, BOARD_I2C_PIN_SCL);
    ESP_LOGI(TAG, "LCD: SCLK=GPIO%d, MOSI=GPIO%d, CS=GPIO%d, DC=GPIO%d, RST=GPIO%d",
             BOARD_LCD_PIN_SCLK,
             BOARD_LCD_PIN_MOSI,
             BOARD_LCD_PIN_CS,
             BOARD_LCD_PIN_DC,
             BOARD_LCD_PIN_RST);

    /* 先启动屏幕，后续自检和校准过程才能提供可见反馈。 */
    st7789_display_t display = {0};
    esp_err_t err = st7789_display_init(&display);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ST7789 启动失败: %s", esp_err_to_name(err));
        return;
    }

    vTaskPrioritySet(NULL, BOARD_SENSOR_TASK_PRIORITY);
    err = level_ui_start(&display);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "界面任务启动失败: %s", esp_err_to_name(err));
        return;
    }

    level_ui_show_startup_status("I2C");
    err = board_i2c_init();
    if (err != ESP_OK) {
        stay_in_fatal_state("ERR:I2C", "I2C 总线初始化失败");
    }

    /* 扫描总线是教学版保留的诊断步骤，量产程序通常会缩短这一流程。 */
    err = i2c_scan_and_identify(board_i2c_get_bus());
    if (err == ESP_ERR_NOT_FOUND) {
        stay_in_fatal_state("ERR:MPU", "没有识别到 MPU6050");
    } else if (err != ESP_OK) {
        stay_in_fatal_state("ERR:I2C", "I2C 扫描失败");
    }

    level_ui_show_startup_status("MPU");
    mpu6050_handle_t mpu6050 = {0};
    err = mpu6050_init(&mpu6050,
                       board_i2c_get_bus(),
                       BOARD_MPU6050_I2C_ADDRESS);
    if (err != ESP_OK) {
        stay_in_fatal_state("ERR:MPU", "MPU6050 初始化失败");
    }

    /*
     * 校准陀螺仪零偏只要求模块静止，不要求水平。移动会触发自动重试。
     * 注意：这不是加速度计校准，也不会自动修正外壳安装偏差。
     */
    while (true) {
        char countdown_status[12];
        for (int countdown = 3; countdown > 0; --countdown) {
            snprintf(countdown_status, sizeof(countdown_status), "HOLD:%d", countdown);
            level_ui_show_startup_status(countdown_status);
            ESP_LOGI(TAG, "保持静止，%d 秒后开始陀螺仪校准", countdown);
            vTaskDelay(pdMS_TO_TICKS(1000));
        }

        level_ui_show_startup_status("CAL");
        err = mpu6050_calibrate_gyro(&mpu6050, 300, 10);
        if (err == ESP_OK) {
            break;
        }
        if (err != ESP_ERR_INVALID_STATE) {
            stay_in_fatal_state("ERR:MPU", "陀螺仪校准期间读取失败");
        }

        level_ui_show_startup_status("MOVE");
        ESP_LOGW(TAG, "校准时检测到移动，2 秒后重试");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }

    level_estimator_t estimator = {0};
    level_estimator_reset(&estimator);

    int64_t previous_sample_time_us = esp_timer_get_time();
    TickType_t previous_wake_time = xTaskGetTickCount();
    unsigned int log_divider = 0;

    while (true) {
        mpu6050_sample_t sample = {0};
        err = mpu6050_read_sample(&mpu6050, &sample);
        if (err == ESP_OK) {
            int64_t current_sample_time_us = esp_timer_get_time();
            float delta_time_s =
                (current_sample_time_us - previous_sample_time_us) / 1000000.0f;
            previous_sample_time_us = current_sample_time_us;

            err = level_estimator_update(&estimator, &sample, delta_time_s);
            if (err == ESP_OK) {
                float angle_deg = estimator.longitudinal_angle_deg -
                                  BOARD_LEVEL_INSTALLATION_OFFSET_DEG;
                level_ui_update(angle_deg);

                if (++log_divider >= 50) {
                    log_divider = 0;
                    ESP_LOGI(TAG, "角度=%+7.2f°，加速度模长=%.3fg",
                             angle_deg, estimator.accel_norm_g);
                }
            }
        } else {
            ESP_LOGE(TAG, "MPU6050 数据读取失败: %s", esp_err_to_name(err));
        }

        /* 10ms 周期对应100Hz；不要用普通延时累积采样周期误差。 */
        vTaskDelayUntil(&previous_wake_time, pdMS_TO_TICKS(10));
    }
}
