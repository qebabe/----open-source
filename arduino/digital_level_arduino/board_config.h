#pragma once

/**
 * @file board_config.h
 * @brief Arduino 版统一硬件配置。
 *
 * 本文件与 ESP-IDF 版 main/board_config.h 保持相同参数。更换开发板或接线时，
 * 应优先修改这里，不要把引脚数字散落到各个 .cpp 文件。
 */

#include <Arduino.h>

/* ST7789 四线 SPI。屏幕只写不读，所以没有 MISO。 */
constexpr int LCD_PIN_SCLK = 4;
constexpr int LCD_PIN_MOSI = 6;
constexpr int LCD_PIN_CS = 7;
constexpr int LCD_PIN_DC = 3;
constexpr int LCD_PIN_RST = 10;
constexpr int LCD_WIDTH = 320;
constexpr int LCD_HEIGHT = 240;
constexpr int LCD_STRIP_LINES = 20;
constexpr uint32_t LCD_SPI_FREQUENCY_HZ = 40000000;

/* 当前屏幕实机验证过的横屏方向：MX | MV。 */
constexpr uint8_t LCD_MADCTL = 0x60;

/* MPU6050 I2C。AD0保持低电平时地址为0x68。 */
constexpr int I2C_PIN_SDA = 8;
constexpr int I2C_PIN_SCL = 9;
constexpr uint8_t MPU6050_I2C_ADDRESS = 0x68;
constexpr uint32_t I2C_FREQUENCY_HZ = 400000;

/*
 * 实物中 GY-521 的 +Y 轴沿尺身长边，屏幕平面内转动绕 Z 轴发生。
 * 宏参数 sample 只会在展开处求值一次，写法与 IDF 版保持一一对应。
 * 更换安装方向时，必须通过多姿态实测修改这里，不能只看某一个角度是否合理。
 */
#define LEVEL_LONGITUDINAL_ACCEL(sample) ((sample).accel_g_y)
#define LEVEL_ROTATION_GYRO(sample)       ((sample).gyro_dps_z)

/* 陀螺短期预测方向不对时，在确认轴选择正确后把 +1 改为 -1。 */
constexpr float LEVEL_GYRO_SIGN = 1.0f;

/* 教学版不做按键和NVS校准，180°掉头测得的安装偏差需要手动填写。 */
constexpr float LEVEL_INSTALLATION_OFFSET_DEG = 0.0f;
