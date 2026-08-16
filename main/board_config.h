#pragma once

/**
 * @file board_config.h
 * @brief 集中保存开发板引脚、总线速度和产品阈值。
 *
 * 这是移植工程时最先修改的文件。驱动代码只引用这里的宏，不把 GPIO 数字
 * 散落在各个 .c 文件中。这样更换开发板或重新接线时，只需改一处。
 *
 * `#pragma once` 是头文件保护：同一个 .c 间接包含本文件多次时，编译器只
 * 展开一次，避免宏或类型重复定义。
 */

#include "driver/gpio.h"

/*
 * ESP32-C3 Pro Mini 开发板与外设的固定连接。
 * 屏幕上的 SDA/SCL 是 SPI MOSI/SCLK，不是 I2C 信号。
 */

/* ST7789（四线 SPI）：屏幕只接收像素，因此不使用 MISO。 */
#define BOARD_LCD_PIN_SCLK          GPIO_NUM_4
#define BOARD_LCD_PIN_MOSI          GPIO_NUM_6
#define BOARD_LCD_PIN_CS            GPIO_NUM_7
#define BOARD_LCD_PIN_DC            GPIO_NUM_3
#define BOARD_LCD_PIN_RST           GPIO_NUM_10
#define BOARD_LCD_WIDTH             320
#define BOARD_LCD_HEIGHT            240
/* 每个 DMA 分条缓冲包含20行；越大越占RAM，越小则SPI事务越多。 */
#define BOARD_LCD_STRIP_LINES       20

/* MPU6050 使用的 I2C 总线 */
#define BOARD_I2C_PIN_SDA           GPIO_NUM_8
#define BOARD_I2C_PIN_SCL           GPIO_NUM_9

/* GY-521 的 AD0 保持低电平时，MPU6050 的七位 I2C 地址为 0x68。 */
#define BOARD_MPU6050_I2C_ADDRESS   0x68

/* I2C保持400kHz；LCD使用40MHz以支持接近25FPS的整屏动画。单位都是Hz。 */
#define BOARD_I2C_FREQUENCY_HZ      400000
#define BOARD_LCD_FREQUENCY_HZ      40000000

/*
 * 实物中 GY-521 在外壳内旋转了90°：MPU6050 +Y 轴沿尺身长边，
 * 尺身在屏幕平面内转动时绕 Z 轴转动。
 * 把实物轴向集中写在这里，后续改变模块安装方向时不需改滤波算法。
 *
 * 教学提示：这组映射只适用于作者的安装方向。换一种摆放方式后，程序
 * 仍可能显示出“看似合理”的角度，但方向或响应轴会错误，这是移植时
 * 必须亲手核对的第一项任务，详见 docs/教学任务.md。
 */
#define BOARD_LEVEL_LONGITUDINAL_ACCEL(sample) ((sample).accel_g_y)
#define BOARD_LEVEL_ROTATION_GYRO(sample)       ((sample).gyro_dps_z)

/*
 * 如果转动时数字短时朝反方向跑，将此系数由 +1 改为 -1。
 * 该系数只改变陀螺仪短期预测方向，静止绝对角仍由重力决定。
 */
#define BOARD_LEVEL_GYRO_SIGN       1.0f

/* 传感器100Hz任务要高于耗时的纯软件绘图任务，避免校准被拖慢。 */
#define BOARD_SENSOR_TASK_PRIORITY  3

/*
 * 教学版故意不提供按键校准和 NVS 保存。外壳完成后，需要用180°掉头法
 * 测得安装偏差并手动填写。这个值不能补偿90°轴选择错误。
 */
#define BOARD_LEVEL_INSTALLATION_OFFSET_DEG 0.0f

/*
 * 暂不连接的引脚：
 * - MPU6050: INT、XDA、XCL，AD0 保持模块默认下拉。
 */
