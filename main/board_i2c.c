/**
 * @file board_i2c.c
 * @brief 使用 ESP-IDF 5.x 的新版 I2C Master 驱动创建板级总线。
 *
 * I2C 有“总线”和“设备”两层：本文件只创建总线；mpu6050.c 再把地址0x68
 * 的设备挂到该总线上。静态变量 s_i2c_bus 仅在本文件可见，外部通过 getter
 * 取得句柄，体现了最简单的模块封装。
 */

#include "board_i2c.h"

#include "esp_log.h"

#include "board_config.h"

static const char *TAG = "board_i2c";
/* 文件作用域变量默认初始化为 NULL，s_ 前缀表示模块私有状态。 */
static i2c_master_bus_handle_t s_i2c_bus;

/**
 * @brief 创建全局共享的 I2C0 主机总线。
 *
 * 函数可重复调用：句柄已存在时直接返回成功，这种性质称为“幂等”。
 * 它只创建总线，不在此处注册0x68设备；具体从机由各驱动自行挂载。
 *
 * @return `ESP_OK` 表示总线可用，其他值为 IDF I2C 驱动返回的原始错误。
 */
esp_err_t board_i2c_init(void)
{
    if (s_i2c_bus != NULL) {
        /* 幂等初始化：调用多次仍只创建一条总线。 */
        return ESP_OK;
    }

    const i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_I2C_PIN_SDA,
        .scl_io_num = BOARD_I2C_PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        /* 忽略非常短的毛刺，7是官方示例中常用的数字滤波设置。 */
        .glitch_ignore_cnt = 7,
        /* 模块板已有外部上拉，内部弱上拉只用于提高调试容错性。 */
        .flags.enable_internal_pullup = true,
    };

    /* 创建成功后，IDF 把不透明句柄写入 s_i2c_bus。 */
    esp_err_t err = i2c_new_master_bus(&bus_config, &s_i2c_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C 总线初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "I2C 总线初始化成功: SDA=GPIO%d, SCL=GPIO%d",
             BOARD_I2C_PIN_SDA, BOARD_I2C_PIN_SCL);
    return ESP_OK;
}

/**
 * @brief 取得由 `board_i2c_init()` 保存的共享总线句柄。
 *
 * @return 总线句柄；如果还未初始化则为 `NULL`。返回的句柄归本模块所有，
 *         调用者只能使用，不应删除总线。
 */
i2c_master_bus_handle_t board_i2c_get_bus(void)
{
    return s_i2c_bus;
}
