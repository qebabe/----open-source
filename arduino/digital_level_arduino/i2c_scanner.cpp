/**
 * @file i2c_scanner.cpp
 * @brief 用 Wire.endTransmission() 探测地址，再读取 WHO_AM_I。
 */

#include "i2c_scanner.h"

#include <Arduino.h>
#include <Wire.h>

#include "board_config.h"

namespace {
constexpr uint8_t SCAN_FIRST_ADDRESS = 0x08;
constexpr uint8_t SCAN_LAST_ADDRESS = 0x77;
constexpr uint8_t WHO_AM_I_REGISTER = 0x75;
constexpr uint8_t WHO_AM_I_VALUE = 0x68;

/**
 * @brief 用 Arduino `Wire` 读取一个8位寄存器。
 * @param device_address 目标七位 I2C 地址。
 * @param register_address 要读取的寄存器地址。
 * @param value 引用形式的输出参数，成功后被写入寄存器值。
 * @return 写读两阶段都成功且收到一字节时返回 `true`。
 */
bool read_register(uint8_t device_address,
                   uint8_t register_address,
                   uint8_t &value)
{
    /* beginTransmission() 只在 Wire 内部建立发送缓冲，还没有立即上总线。 */
    Wire.beginTransmission(device_address);
    Wire.write(register_address);
    /* false表示发送重复起始条件，不在写寄存器地址后释放总线。 */
    if (Wire.endTransmission(false) != 0) {
        return false;
    }

    /* requestFrom() 发起读事务，返回实际收到的字节数。 */
    size_t received = Wire.requestFrom(device_address, static_cast<uint8_t>(1));
    if (received != 1 || Wire.available() < 1) {
        return false;
    }
    value = static_cast<uint8_t>(Wire.read());
    return true;
}
}

/**
 * @brief 遍历普通七位 I2C 地址，打印应答设备并进一步确认 MPU6050。
 * @return 确认到目标芯片返回 `true`，否则返回 `false`。
 */
bool i2c_scan_and_identify()
{
    bool found[128] = {false};
    unsigned int found_count = 0;

    Serial.printf("[i2c_scanner] 开始扫描0x%02X-0x%02X\n",
                  SCAN_FIRST_ADDRESS,
                  SCAN_LAST_ADDRESS);

    for (uint8_t address = SCAN_FIRST_ADDRESS;
         address <= SCAN_LAST_ADDRESS;
         ++address) {
        /* 不写任何数据，仅发出地址并观察从机是否 ACK。 */
        Wire.beginTransmission(address);
        uint8_t result = Wire.endTransmission(true);
        if (result == 0) {
            found[address] = true;
            ++found_count;
            Serial.printf("[i2c_scanner] 发现I2C设备: 0x%02X\n", address);
        } else if (result == 4) {
            Serial.printf("[i2c_scanner] 扫描0x%02X时出现未知总线错误\n", address);
        }
    }

    Serial.printf("[i2c_scanner] 扫描完成，共发现%u个设备\n", found_count);
    /* 地址存在只是第一层检查，后面还必须校验芯片身份。 */
    if (!found[MPU6050_I2C_ADDRESS]) {
        Serial.println("[i2c_scanner] 未发现MPU6050地址0x68");
        return false;
    }

    uint8_t who_am_i = 0;
    if (!read_register(MPU6050_I2C_ADDRESS, WHO_AM_I_REGISTER, who_am_i)) {
        Serial.println("[i2c_scanner] 读取WHO_AM_I失败");
        return false;
    }
    if (who_am_i != WHO_AM_I_VALUE) {
        Serial.printf("[i2c_scanner] WHO_AM_I=0x%02X，期望0x68\n", who_am_i);
        return false;
    }

    Serial.println("[i2c_scanner] 已确认MPU6050: address=0x68, WHO_AM_I=0x68");
    return true;
}
