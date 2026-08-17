/**
 * @file mpu6050.cpp
 * @brief MPU6050寄存器配置、14字节读取、单位换算和静止零偏校准。
 *
 * 数学和寄存器参数与ESP-IDF版一致，区别仅在I2C传输改用Arduino Wire。
 */

#include "mpu6050.h"

#include <Arduino.h>
#include <Wire.h>
#include <math.h>

namespace {
constexpr uint8_t REG_SMPLRT_DIV = 0x19;
constexpr uint8_t REG_CONFIG = 0x1A;
constexpr uint8_t REG_GYRO_CONFIG = 0x1B;
constexpr uint8_t REG_ACCEL_CONFIG = 0x1C;
constexpr uint8_t REG_ACCEL_XOUT_H = 0x3B;
constexpr uint8_t REG_PWR_MGMT_1 = 0x6B;
constexpr uint8_t REG_WHO_AM_I = 0x75;

constexpr uint8_t WHO_AM_I_VALUE = 0x68;
constexpr uint8_t PWR_CLKSEL_X_GYRO = 0x01;
constexpr uint8_t DLPF_44HZ = 0x03;
constexpr uint8_t SAMPLE_DIV_100HZ = 0x09;
constexpr uint8_t GYRO_RANGE_250DPS = 0x00;
constexpr uint8_t ACCEL_RANGE_2G = 0x00;

constexpr float ACCEL_LSB_PER_G = 16384.0f;
constexpr float GYRO_LSB_PER_DPS = 131.0f;
constexpr float GYRO_CAL_MAX_STD_DPS = 0.8f;

/**
 * @brief 向一个 MPU6050 寄存器写入单字节配置。
 * @return `endTransmission()` 返回0（从机ACK且传输完成）时为 `true`。
 */
bool write_register(const Mpu6050Handle &sensor,
                    uint8_t register_address,
                    uint8_t value)
{
    /* 一次寄存器写的帧内容是：寄存器地址，紧跟一字节数据。 */
    Wire.beginTransmission(sensor.address);
    Wire.write(register_address);
    Wire.write(value);
    return Wire.endTransmission(true) == 0;
}

/**
 * @brief 从指定起始寄存器连续读取 `length` 字节。
 * @param sensor 提供目标I2C地址的驱动状态。
 * @param register_address 起始寄存器，MPU6050会自动递增后续地址。
 * @param data 接收缓冲区。
 * @param length 期望字节数。
 * @return 发送寄存器地址、请求数据和逐字节取数全部成功时为 `true`。
 */
bool read_registers(const Mpu6050Handle &sensor,
                    uint8_t register_address,
                    uint8_t *data,
                    size_t length)
{
    Wire.beginTransmission(sensor.address);
    Wire.write(register_address);
    /* false 保留总线并发送 repeated START，这是寄存器读操作的标准时序。 */
    if (Wire.endTransmission(false) != 0) {
        return false;
    }

    /* 显式比较返回长度，避免将不完整的半帧当成有效样本。 */
    size_t received = Wire.requestFrom(sensor.address,
                                       static_cast<uint8_t>(length));
    if (received != length) {
        return false;
    }
    for (size_t index = 0; index < length; ++index) {
        if (Wire.available() < 1) {
            return false;
        }
        data[index] = static_cast<uint8_t>(Wire.read());
    }
    return true;
}

/**
 * @brief 将高字节在前的两字节数组合成有符号16位原始量。
 */
int16_t read_be_i16(const uint8_t *data)
{
    return static_cast<int16_t>((static_cast<uint16_t>(data[0]) << 8) |
                                data[1]);
}

/**
 * @brief 唤醒芯片并设定44Hz DLPF、100Hz样本率、±250dps和±2g量程。
 */
bool configure_sensor(Mpu6050Handle &sensor)
{
    if (!write_register(sensor, REG_PWR_MGMT_1, PWR_CLKSEL_X_GYRO)) {
        return false;
    }
    /* 唤醒和切换PLL后等待芯片内部时钟稳定，再连续写其他配置。 */
    delay(100);
    /* && 具有短路特性：某次写失败后，后续写入不再执行。 */
    return write_register(sensor, REG_CONFIG, DLPF_44HZ) &&
           write_register(sensor, REG_SMPLRT_DIV, SAMPLE_DIV_100HZ) &&
           write_register(sensor, REG_GYRO_CONFIG, GYRO_RANGE_250DPS) &&
           write_register(sensor, REG_ACCEL_CONFIG, ACCEL_RANGE_2G);
}

/** @brief Welford 在线方差所需的最小状态，不保存全部历史样本。 */
struct RunningVariance {
    float mean = 0.0f;
    float sum_squared_delta = 0.0f;
};

/**
 * @brief 将新样本加入 Welford 均值和离差平方和。
 * @param sample_index 加入该值后的样本总数，必须从1开始。
 */
void update_running_variance(RunningVariance &state,
                             float value,
                             uint16_t sample_index)
{
    float delta = value - state.mean;
    state.mean += delta / sample_index;
    float updated_delta = value - state.mean;
    state.sum_squared_delta += delta * updated_delta;
}

/** @brief 根据 Welford 离差平方和计算样本标准差。 */
float standard_deviation(const RunningVariance &state, uint16_t sample_count)
{
    return sqrtf(state.sum_squared_delta / (sample_count - 1));
}
}

/**
 * @brief 检查 WHO_AM_I，配置 MPU6050，并将驱动状态标记为可用。
 */
bool mpu6050_init(Mpu6050Handle &sensor, uint8_t address)
{
    if (sensor.initialized) {
        return false;
    }

    /* 先保存地址，因为后续私有读写函数都从 sensor 获取目标地址。 */
    sensor.address = address;
    uint8_t who_am_i = 0;
    /* 即使启动扫描器已检查过，驱动仍独立验证，便于在其他工程单独复用。 */
    if (!read_registers(sensor, REG_WHO_AM_I, &who_am_i, 1) ||
        who_am_i != WHO_AM_I_VALUE) {
        Serial.printf("[mpu6050] 身份检查失败: WHO_AM_I=0x%02X\n", who_am_i);
        sensor.address = 0;
        return false;
    }

    if (!configure_sensor(sensor)) {
        Serial.println("[mpu6050] 寄存器配置失败");
        sensor.address = 0;
        return false;
    }

    sensor.initialized = true;
    Serial.println("[mpu6050] 初始化成功: ±2g, ±250dps, 100Hz, DLPF=44Hz");
    return true;
}

/**
 * @brief 突发读取加速度、温度和陀螺仪，并同时填充原始量与物理量。
 */
bool mpu6050_read_sample(Mpu6050Handle &sensor, Mpu6050Sample &sample)
{
    if (!sensor.initialized) {
        return false;
    }

    /*
     * 从0x3B一次读14字节：Accel XYZ(6) + Temp(2) + Gyro XYZ(6)。
     * 突发读取比分轴读取事务更少，也能保证六轴来自同一帧。
     */
    uint8_t raw[14] = {0};
    if (!read_registers(sensor, REG_ACCEL_XOUT_H, raw, sizeof(raw))) {
        return false;
    }

    /* 每个通道占两字节，下标依照数据手册寄存器顺序递增。 */
    sample.accel_raw_x = read_be_i16(&raw[0]);
    sample.accel_raw_y = read_be_i16(&raw[2]);
    sample.accel_raw_z = read_be_i16(&raw[4]);
    sample.temperature_raw = read_be_i16(&raw[6]);
    sample.gyro_raw_x = read_be_i16(&raw[8]);
    sample.gyro_raw_y = read_be_i16(&raw[10]);
    sample.gyro_raw_z = read_be_i16(&raw[12]);

    /* 换算常数必须和 configure_sensor() 选择的量程严格对应。 */
    sample.accel_g_x = sample.accel_raw_x / ACCEL_LSB_PER_G;
    sample.accel_g_y = sample.accel_raw_y / ACCEL_LSB_PER_G;
    sample.accel_g_z = sample.accel_raw_z / ACCEL_LSB_PER_G;
    sample.temperature_c = sample.temperature_raw / 340.0f + 36.53f;
    sample.gyro_dps_x = sample.gyro_raw_x / GYRO_LSB_PER_DPS - sensor.gyro_bias_dps_x;
    sample.gyro_dps_y = sample.gyro_raw_y / GYRO_LSB_PER_DPS - sensor.gyro_bias_dps_y;
    sample.gyro_dps_z = sample.gyro_raw_z / GYRO_LSB_PER_DPS - sensor.gyro_bias_dps_z;
    return true;
}

/**
 * @brief 收集静止样本，用 Welford 统计三轴均值与标准差并保存零偏。
 */
bool mpu6050_calibrate_gyro(Mpu6050Handle &sensor,
                            uint16_t sample_count,
                            uint32_t sample_interval_ms)
{
    if (!sensor.initialized || sample_count < 2 || sample_interval_ms == 0) {
        return false;
    }

    /* 先清空旧零偏，否则 read_sample() 会把旧补偿从新数据中减去。 */
    sensor.gyro_bias_dps_x = 0.0f;
    sensor.gyro_bias_dps_y = 0.0f;
    sensor.gyro_bias_dps_z = 0.0f;
    RunningVariance gyro_x;
    RunningVariance gyro_y;
    RunningVariance gyro_z;

    /* index从1开始，可直接作为 Welford 公式中“当前样本总数”的分母。 */
    for (uint16_t index = 1; index <= sample_count; ++index) {
        Mpu6050Sample sample;
        if (!mpu6050_read_sample(sensor, sample)) {
            return false;
        }
        update_running_variance(gyro_x, sample.gyro_dps_x, index);
        update_running_variance(gyro_y, sample.gyro_dps_y, index);
        update_running_variance(gyro_z, sample.gyro_dps_z, index);
        /* 校准发生在 setup 阶段，此时尚未进入100Hz实时循环。 */
        delay(sample_interval_ms);
    }

    float std_x = standard_deviation(gyro_x, sample_count);
    float std_y = standard_deviation(gyro_y, sample_count);
    float std_z = standard_deviation(gyro_z, sample_count);
    /* 标准差大代表期间发生了转动；拒绝坏结果比强行保存更安全。 */
    if (std_x > GYRO_CAL_MAX_STD_DPS ||
        std_y > GYRO_CAL_MAX_STD_DPS ||
        std_z > GYRO_CAL_MAX_STD_DPS) {
        Serial.printf("[mpu6050] 校准期间检测到移动: std=(%.3f, %.3f, %.3f)dps\n",
                      std_x, std_y, std_z);
        return false;
    }

    sensor.gyro_bias_dps_x = gyro_x.mean;
    sensor.gyro_bias_dps_y = gyro_y.mean;
    sensor.gyro_bias_dps_z = gyro_z.mean;
    Serial.printf("[mpu6050] 零偏完成: bias=(%+.4f,%+.4f,%+.4f)dps\n",
                  sensor.gyro_bias_dps_x,
                  sensor.gyro_bias_dps_y,
                  sensor.gyro_bias_dps_z);
    return true;
}
