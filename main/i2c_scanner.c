/**
 * @file i2c_scanner.c
 * @brief 扫描标准七位 I2C 地址，并通过 WHO_AM_I 确认 MPU6050。
 *
 * “地址应答”只能说明某个器件存在，不能说明它就是期望芯片。因此扫描后还
 * 要读取身份寄存器。本文件为临时读取创建短生命周期 device_handle，读完
 * 立即移除；随后 mpu6050.c 会创建正式、长期存在的设备句柄。
 */

#include "i2c_scanner.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_log.h"

#include "board_config.h"

static const char *TAG = "i2c_scanner";

/* 0x00-0x07 与0x78-0x7F属于I2C保留地址，不参与普通设备扫描。 */
#define I2C_SCAN_FIRST_ADDRESS       0x08
#define I2C_SCAN_LAST_ADDRESS        0x77
#define I2C_TRANSACTION_TIMEOUT_MS   100

#define MPU6050_WHO_AM_I_REGISTER    0x75
#define MPU6050_WHO_AM_I_VALUE       0x68

/**
 * @brief 为扫描阶段临时注册一个 I2C 从机，读取寄存器后立即移除它。
 *
 * @param bus_handle 已初始化的板级 I2C 总线句柄。
 * @param device_address 目标七位 I2C 地址。
 * @param register_address 要读取的起始寄存器。
 * @param data 接收数据的缓冲区，必须至少容纳 `data_length` 字节。
 * @param data_length 连续读取的字节数。
 * @return 读取失败时优先返回传输错误，否则返回移除临时句柄的结果。
 *
 * @note `i2c_master_transmit_receive()` 在写寄存器地址和读数据之间
 *       使用重复起始，不会在中间释放总线。
 */
static esp_err_t read_registers(i2c_master_bus_handle_t bus_handle,
                                uint8_t device_address,
                                uint8_t register_address,
                                uint8_t *data,
                                size_t data_length)
{
    /* 扫描器只知道地址，因此临时构造一个设备配置。 */
    const i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = device_address,
        .scl_speed_hz = BOARD_I2C_FREQUENCY_HZ,
    };

    i2c_master_dev_handle_t device_handle = NULL;
    esp_err_t err = i2c_master_bus_add_device(bus_handle, &device_config, &device_handle);
    if (err != ESP_OK) {
        return err;
    }

    /*
     * transmit_receive 先写一个寄存器地址，再用重复起始条件读取数据；
     * 这是绝大多数寄存器型 I2C 传感器的标准读法。
     */
    err = i2c_master_transmit_receive(device_handle,
                                      &register_address,
                                      sizeof(register_address),
                                      data,
                                      data_length,
                                      I2C_TRANSACTION_TIMEOUT_MS);

    /* 无论读取成功与否都移除临时设备，避免句柄泄漏。 */
    esp_err_t remove_err = i2c_master_bus_rm_device(device_handle);
    return err != ESP_OK ? err : remove_err;
}

/**
 * @brief 读取 WHO_AM_I，判断指定地址是否为标准 MPU6050。
 * @param bus_handle 已初始化的 I2C 总线。
 * @param address 已在扫描中应答的七位地址。
 * @return 只有寄存器0x75成功读出0x68时才返回 `true`。
 */
static bool identify_mpu6050(i2c_master_bus_handle_t bus_handle, uint8_t address)
{
    /* WHO_AM_I 寄存器0x75的标准返回值是0x68。 */
    uint8_t who_am_i = 0;
    esp_err_t err = read_registers(bus_handle,
                                   address,
                                   MPU6050_WHO_AM_I_REGISTER,
                                   &who_am_i,
                                   sizeof(who_am_i));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "0x%02X 应答，但读取 MPU6050 WHO_AM_I 失败: %s",
                 address, esp_err_to_name(err));
        return false;
    }

    if (who_am_i == MPU6050_WHO_AM_I_VALUE) {
        ESP_LOGI(TAG, "确认 MPU6050: 地址=0x%02X, WHO_AM_I=0x%02X", address, who_am_i);
        return true;
    } else {
        ESP_LOGW(TAG, "0x%02X 的 WHO_AM_I=0x%02X，不是标准 MPU6050 返回值 0x68",
                 address, who_am_i);
        return false;
    }
}

/**
 * @brief 扫描0x08～0x77的普通七位地址，并确认0x68设备的身份。
 * @param bus_handle 由 `board_i2c_get_bus()` 取得的总线句柄。
 * @return `ESP_OK` 表示确认到 MPU6050；`ESP_ERR_NOT_FOUND` 表示未确认；
 *         其他错误表示总线层面出现异常。
 */
esp_err_t i2c_scan_and_identify(i2c_master_bus_handle_t bus_handle)
{
    if (bus_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 七位地址最多128个，用数组下标直接记录是否应答，逻辑最直观。 */
    bool found_addresses[128] = {false};
    unsigned int found_count = 0;

    ESP_LOGI(TAG, "开始扫描 I2C 地址 0x%02X-0x%02X",
             I2C_SCAN_FIRST_ADDRESS, I2C_SCAN_LAST_ADDRESS);

    for (uint8_t address = I2C_SCAN_FIRST_ADDRESS;
         address <= I2C_SCAN_LAST_ADDRESS;
         ++address) {
        /* probe 只发送地址并观察 ACK，不读写器件寄存器。 */
        esp_err_t err = i2c_master_probe(bus_handle, address, I2C_TRANSACTION_TIMEOUT_MS);
        if (err == ESP_OK) {
            found_addresses[address] = true;
            ++found_count;
            ESP_LOGI(TAG, "发现 I2C 设备: 0x%02X", address);
        } else if (err == ESP_ERR_TIMEOUT) {
            ESP_LOGE(TAG, "I2C 总线超时，请检查 SDA/SCL、共地、供电和上拉电阻");
            return err;
        } else if (err != ESP_ERR_NOT_FOUND) {
            ESP_LOGW(TAG, "扫描地址 0x%02X 时返回: %s", address, esp_err_to_name(err));
        }
    }

    ESP_LOGI(TAG, "I2C 扫描完成，共发现 %u 个设备", found_count);

    /* 发现0x68还不够，必须继续通过身份寄存器确认。 */
    bool mpu6050_confirmed = false;
    if (found_addresses[BOARD_MPU6050_I2C_ADDRESS]) {
        mpu6050_confirmed = identify_mpu6050(
            bus_handle,
            BOARD_MPU6050_I2C_ADDRESS);
    } else {
        ESP_LOGW(TAG, "未发现 MPU6050（0x68），请检查供电、接线和 AD0 电平");
    }

    return mpu6050_confirmed ? ESP_OK : ESP_ERR_NOT_FOUND;
}
