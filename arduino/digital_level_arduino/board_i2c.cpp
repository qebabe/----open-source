/**
 * @file board_i2c.cpp
 * @brief 使用 Arduino Wire 创建 MPU6050 所需的 I2C 总线。
 *
 * Arduino 的 Wire 是全局对象，不像 IDF 版显式返回 bus_handle。因此本模块只
 * 负责统一初始化，扫描器和 MPU6050 驱动随后共同使用同一个 Wire 对象。
 */

#include "board_i2c.h"

#include <Arduino.h>
#include <Wire.h>

#include "board_config.h"

namespace {
/** 记录 `Wire.begin()` 是否已成功，仅在本实现文件内可见。 */
bool initialized = false;
}

/**
 * @brief 用板级常量初始化 Arduino 全局 `Wire` 对象。
 * @return 成功或已初始化返回 `true`，底层总线创建失败返回 `false`。
 */
bool board_i2c_init()
{
    if (initialized) {
        /* 避免二次调用 Wire.begin() 改变正在使用的总线状态。 */
        return true;
    }

    /*
     * ESP32 版 Wire.begin() 允许显式给出 SDA、SCL 和时钟频率；
     * 这与经典 Arduino Uno 使用固定 I2C 引脚的情况不同。
     */
    if (!Wire.begin(I2C_PIN_SDA, I2C_PIN_SCL, I2C_FREQUENCY_HZ)) {
        Serial.println("[board_i2c] I2C总线初始化失败");
        return false;
    }

    initialized = true;
    Serial.printf("[board_i2c] I2C初始化成功: SDA=GPIO%d, SCL=GPIO%d, %luHz\n",
                  I2C_PIN_SDA,
                  I2C_PIN_SCL,
                  static_cast<unsigned long>(I2C_FREQUENCY_HZ));
    return true;
}
