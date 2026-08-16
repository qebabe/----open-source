/**
 * @file mpu6050.c
 * @brief MPU6050 寄存器驱动、物理量换算与开机陀螺仪零偏校准。
 *
 * 阅读顺序建议：先看 mpu6050_init()，再看 mpu6050_read_sample()，最后看
 * mpu6050_calibrate_gyro()。所有寄存器读写都通过 ESP-IDF 5.x 的 I2C
 * Master API 完成，应用层不需要知道起始条件、ACK 等总线细节。
 */

#include "mpu6050.h"

#include <math.h>
#include <stddef.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"

#include "board_config.h"

static const char *TAG = "mpu6050";

/* 数据手册中的寄存器地址。用具名宏比直接散写0x19更容易核对含义。 */
#define MPU6050_REG_SMPLRT_DIV       0x19
#define MPU6050_REG_CONFIG           0x1A
#define MPU6050_REG_GYRO_CONFIG      0x1B
#define MPU6050_REG_ACCEL_CONFIG     0x1C
#define MPU6050_REG_ACCEL_XOUT_H     0x3B
#define MPU6050_REG_PWR_MGMT_1       0x6B
#define MPU6050_REG_WHO_AM_I         0x75

#define MPU6050_WHO_AM_I_VALUE       0x68

/* 写入寄存器的配置值。本项目选择最灵敏量程，适合水平尺的小角度测量。 */
#define MPU6050_PWR_CLKSEL_X_GYRO    0x01
#define MPU6050_DLPF_44HZ            0x03
#define MPU6050_SAMPLE_DIV_100HZ     0x09
#define MPU6050_GYRO_RANGE_250DPS    0x00
#define MPU6050_ACCEL_RANGE_2G       0x00

#define MPU6050_TRANSACTION_TIMEOUT_MS 100
/* ±2g和±250dps量程对应的数据手册灵敏度，用于 raw -> 物理单位。 */
#define MPU6050_ACCEL_LSB_PER_G      16384.0f
#define MPU6050_GYRO_LSB_PER_DPS     131.0f
#define MPU6050_GYRO_CAL_MAX_STD_DPS 0.8f

/**
 * @brief 向 MPU6050 的单个8位寄存器写入一字节。
 * @param sensor 已注册设备句柄的传感器对象。
 * @param register_address 目标寄存器地址。
 * @param value 要写入的寄存器值。
 * @return I2C 传输结果。
 */
static esp_err_t write_register(mpu6050_handle_t *sensor, uint8_t register_address, uint8_t value)
{
    /* MPU6050 写寄存器的数据帧就是“寄存器地址 + 一个字节的值”。 */
    const uint8_t write_data[] = {register_address, value};
    return i2c_master_transmit(sensor->device_handle,
                               write_data,
                               sizeof(write_data),
                               MPU6050_TRANSACTION_TIMEOUT_MS);
}

/**
 * @brief 从指定起始寄存器连续读取多个字节。
 * @param sensor 已初始化的传感器对象。
 * @param register_address 自动递增读取的起点。
 * @param data 输出缓冲区。
 * @param data_length 需要读取的字节数。
 * @return I2C 组合写读事务的结果。
 */
static esp_err_t read_registers(mpu6050_handle_t *sensor,
                                uint8_t register_address,
                                uint8_t *data,
                                size_t data_length)
{
    /* 先写读取起点，再在同一事务中读取连续字节。 */
    return i2c_master_transmit_receive(sensor->device_handle,
                                       &register_address,
                                       sizeof(register_address),
                                       data,
                                       data_length,
                                       MPU6050_TRANSACTION_TIMEOUT_MS);
}

/**
 * @brief 把 MPU6050 输出的“高字节在前”数据合成有符号16位整数。
 * @param data 指向至少两个字节，`data[0]` 为高字节。
 * @return 保留二进制补码含义的 `int16_t` 原始量。
 */
static int16_t read_be_i16(const uint8_t *data)
{
    /* MPU6050 高字节在前，而 ESP32-C3 是小端CPU，因此显式拼接最清楚。 */
    return (int16_t)(((uint16_t)data[0] << 8) | data[1]);
}

/**
 * @brief 唤醒 MPU6050，并设定44Hz DLPF、100Hz样本率和最灵敏量程。
 * @param sensor 已在 I2C 总线上注册的传感器对象。
 * @return 所有寄存器都写入成功时返回 `ESP_OK`，否则立即返回首个错误。
 */
static esp_err_t configure_sensor(mpu6050_handle_t *sensor)
{
    /* PWR_MGMT_1 写1：唤醒芯片，并选择X轴陀螺仪PLL作为内部时钟。 */
    esp_err_t err = write_register(sensor, MPU6050_REG_PWR_MGMT_1, MPU6050_PWR_CLKSEL_X_GYRO);
    if (err != ESP_OK) {
        return err;
    }

    /* 退出睡眠后等待内部时钟和传感器稳定。 */
    vTaskDelay(pdMS_TO_TICKS(100));

    /* 依次配置低通滤波、采样分频、陀螺量程和加速度量程。 */
    err = write_register(sensor, MPU6050_REG_CONFIG, MPU6050_DLPF_44HZ);
    if (err != ESP_OK) {
        return err;
    }

    err = write_register(sensor, MPU6050_REG_SMPLRT_DIV, MPU6050_SAMPLE_DIV_100HZ);
    if (err != ESP_OK) {
        return err;
    }

    err = write_register(sensor, MPU6050_REG_GYRO_CONFIG, MPU6050_GYRO_RANGE_250DPS);
    if (err != ESP_OK) {
        return err;
    }

    return write_register(sensor, MPU6050_REG_ACCEL_CONFIG, MPU6050_ACCEL_RANGE_2G);
}

/**
 * @brief 创建 MPU6050 长期 I2C 设备句柄，校验身份并完成寄存器配置。
 * @param sensor 由调用者分配且已清零的驱动状态，成功后保存句柄和零偏。
 * @param bus_handle 已初始化的 I2C 总线。
 * @param address MPU6050 七位地址，本板默认为0x68。
 * @return 成功返回 `ESP_OK`；失败时清理已创建的设备句柄并返回原始错误。
 */
esp_err_t mpu6050_init(mpu6050_handle_t *sensor,
                       i2c_master_bus_handle_t bus_handle,
                       uint8_t address)
{
    if (sensor == NULL || bus_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (sensor->device_handle != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    /* 在已经创建的总线上注册一个长期存在的0x68设备。 */
    const i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = BOARD_I2C_FREQUENCY_HZ,
    };

    esp_err_t err = i2c_master_bus_add_device(bus_handle,
                                               &device_config,
                                               &sensor->device_handle);
    if (err != ESP_OK) {
        return err;
    }
    sensor->address = address;
    sensor->gyro_bias_dps_x = 0.0f;
    sensor->gyro_bias_dps_y = 0.0f;
    sensor->gyro_bias_dps_z = 0.0f;

    /* 即使扫描器检查过，这里仍自检一次，使驱动可以被独立复用。 */
    uint8_t who_am_i = 0;
    err = read_registers(sensor, MPU6050_REG_WHO_AM_I, &who_am_i, sizeof(who_am_i));
    if (err != ESP_OK) {
        goto init_failed;
    }
    if (who_am_i != MPU6050_WHO_AM_I_VALUE) {
        ESP_LOGE(TAG, "WHO_AM_I=0x%02X，期望值为0x68", who_am_i);
        err = ESP_ERR_INVALID_RESPONSE;
        goto init_failed;
    }

    err = configure_sensor(sensor);
    if (err != ESP_OK) {
        goto init_failed;
    }

    ESP_LOGI(TAG, "MPU6050 初始化成功: ±2g, ±250dps, 100Hz, DLPF=44Hz");
    return ESP_OK;

init_failed:
    /*
     * goto 在驱动初始化的统一错误清理中很常见：每个失败点跳到同一出口，
     * 防止漏掉句柄释放。这里不是用于普通业务流程。
     */
    ESP_LOGE(TAG, "MPU6050 初始化失败: %s", esp_err_to_name(err));
    esp_err_t remove_err = i2c_master_bus_rm_device(sensor->device_handle);
    sensor->device_handle = NULL;
    sensor->address = 0;
    sensor->gyro_bias_dps_x = 0.0f;
    sensor->gyro_bias_dps_y = 0.0f;
    sensor->gyro_bias_dps_z = 0.0f;
    return err != ESP_OK ? err : remove_err;
}

/**
 * @brief 突发读取一帧六轴和温度数据，并换算成物理单位。
 * @param sensor 已初始化且可能已保存陀螺零偏的驱动对象。
 * @param sample 输出样本，同时包含原始整数和 g/dps/摄氏度数据。
 * @return `ESP_OK` 表示14字节完整读取并换算，否则返回参数或 I2C 错误。
 */
esp_err_t mpu6050_read_sample(mpu6050_handle_t *sensor, mpu6050_sample_t *sample)
{
    if (sensor == NULL || sensor->device_handle == NULL || sample == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * 从0x3B一次读取14字节：Accel XYZ(6) + Temp(2) + Gyro XYZ(6)。
     * 一次突发读取能保证各轴来自同一采样时刻，也减少I2C事务开销。
     */
    uint8_t raw_data[14] = {0};
    esp_err_t err = read_registers(sensor,
                                   MPU6050_REG_ACCEL_XOUT_H,
                                   raw_data,
                                   sizeof(raw_data));
    if (err != ESP_OK) {
        return err;
    }

    sample->accel_raw_x = read_be_i16(&raw_data[0]);
    sample->accel_raw_y = read_be_i16(&raw_data[2]);
    sample->accel_raw_z = read_be_i16(&raw_data[4]);
    sample->temperature_raw = read_be_i16(&raw_data[6]);
    sample->gyro_raw_x = read_be_i16(&raw_data[8]);
    sample->gyro_raw_y = read_be_i16(&raw_data[10]);
    sample->gyro_raw_z = read_be_i16(&raw_data[12]);

    /* 根据当前量程灵敏度换算，并从陀螺仪结果中减去开机零偏。 */
    sample->accel_g_x = sample->accel_raw_x / MPU6050_ACCEL_LSB_PER_G;
    sample->accel_g_y = sample->accel_raw_y / MPU6050_ACCEL_LSB_PER_G;
    sample->accel_g_z = sample->accel_raw_z / MPU6050_ACCEL_LSB_PER_G;
    sample->temperature_c = sample->temperature_raw / 340.0f + 36.53f;
    sample->gyro_dps_x = sample->gyro_raw_x / MPU6050_GYRO_LSB_PER_DPS - sensor->gyro_bias_dps_x;
    sample->gyro_dps_y = sample->gyro_raw_y / MPU6050_GYRO_LSB_PER_DPS - sensor->gyro_bias_dps_y;
    sample->gyro_dps_z = sample->gyro_raw_z / MPU6050_GYRO_LSB_PER_DPS - sensor->gyro_bias_dps_z;

    return ESP_OK;
}

typedef struct {
    /* Welford 在线算法只需保存均值和离差平方和，不需要缓存全部样本。 */
    float mean;
    float sum_squared_delta;
} running_variance_t;

/**
 * @brief 用 Welford 在线算法向均值和离差平方和中加入一个样本。
 * @param state 会被原地更新的统计状态。
 * @param value 新样本。
 * @param sample_index 加入新样本后的样本总数，必须从1开始。
 */
static void update_running_variance(running_variance_t *state, float value, uint16_t sample_index)
{
    /* Welford 算法数值稳定，适合边采样边计算均值与方差。 */
    float delta = value - state->mean;
    state->mean += delta / sample_index;
    float updated_delta = value - state->mean;
    state->sum_squared_delta += delta * updated_delta;
}

/**
 * @brief 将 Welford 状态转换为样本标准差。
 * @param state 已累计完成的统计状态。
 * @param sample_count 样本数，调用前保证至少为2。
 * @return 与输入样本同单位的样本标准差。
 */
static float calculate_standard_deviation(const running_variance_t *state, uint16_t sample_count)
{
    return sqrtf(state->sum_squared_delta / (sample_count - 1));
}

/**
 * @brief 在模块保持静止时估计三轴陀螺仪零偏。
 * @param sensor 已初始化的 MPU6050 对象，成功后写入三轴偏置。
 * @param sample_count 校准样本数，至少为2。
 * @param sample_interval_ms 相邻样本间隔，必须大于0。
 * @return 成功返回 `ESP_OK`；若标准差过大，返回 `ESP_ERR_INVALID_STATE`
 *         表示校准期间可能发生了移动。
 *
 * @note 这里不会把当前平面定义为0°，因此只需静止，不需已知水平面。
 */
esp_err_t mpu6050_calibrate_gyro(mpu6050_handle_t *sensor,
                                 uint16_t sample_count,
                                 uint32_t sample_interval_ms)
{
    if (sensor == NULL || sensor->device_handle == NULL ||
        sample_count < 2 || sample_interval_ms == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 校准前清零旧偏置，保证本轮采到的是未经补偿的原始角速度。 */
    sensor->gyro_bias_dps_x = 0.0f;
    sensor->gyro_bias_dps_y = 0.0f;
    sensor->gyro_bias_dps_z = 0.0f;

    running_variance_t gyro_x = {0};
    running_variance_t gyro_y = {0};
    running_variance_t gyro_z = {0};

    /* sample_index 从1开始，正好作为在线均值公式的样本总数。 */
    for (uint16_t index = 1; index <= sample_count; ++index) {
        mpu6050_sample_t sample = {0};
        esp_err_t err = mpu6050_read_sample(sensor, &sample);
        if (err != ESP_OK) {
            return err;
        }

        update_running_variance(&gyro_x, sample.gyro_dps_x, index);
        update_running_variance(&gyro_y, sample.gyro_dps_y, index);
        update_running_variance(&gyro_z, sample.gyro_dps_z, index);
        vTaskDelay(pdMS_TO_TICKS(sample_interval_ms));
    }

    float std_x = calculate_standard_deviation(&gyro_x, sample_count);
    float std_y = calculate_standard_deviation(&gyro_y, sample_count);
    float std_z = calculate_standard_deviation(&gyro_z, sample_count);
    /* 标准差过大表示校准期间被移动；拒绝结果比保存错误偏置更安全。 */
    if (std_x > MPU6050_GYRO_CAL_MAX_STD_DPS ||
        std_y > MPU6050_GYRO_CAL_MAX_STD_DPS ||
        std_z > MPU6050_GYRO_CAL_MAX_STD_DPS) {
        ESP_LOGW(TAG, "校准期间检测到移动: std=(%.3f, %.3f, %.3f)dps",
                 std_x, std_y, std_z);
        return ESP_ERR_INVALID_STATE;
    }

    sensor->gyro_bias_dps_x = gyro_x.mean;
    sensor->gyro_bias_dps_y = gyro_y.mean;
    sensor->gyro_bias_dps_z = gyro_z.mean;

    ESP_LOGI(TAG, "陀螺仪零偏校准完成: bias=(%+.4f, %+.4f, %+.4f)dps, std=(%.3f, %.3f, %.3f)dps",
             sensor->gyro_bias_dps_x,
             sensor->gyro_bias_dps_y,
             sensor->gyro_bias_dps_z,
             std_x,
             std_y,
             std_z);
    return ESP_OK;
}
