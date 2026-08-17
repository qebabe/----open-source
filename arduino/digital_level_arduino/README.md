# Arduino 版 ESP32-C3 电子水平仪教学工程

这是根目录 ESP-IDF 工程的 Arduino 对照实现。两版使用同一套硬件、轴向映射、
MPU6050配置、静止校准、互补滤波和最小圆形角度界面，适合比较 Arduino 与
ESP-IDF 在工程结构、驱动抽象、任务调度和 SPI 传输方式上的差异。

## 功能

- 100Hz读取 MPU6050 三轴加速度、温度和三轴角速度；
- 开机采集300个静止样本校准陀螺仪零偏；
- 使用与 IDF 版一致的 `Ay/Gz` 轴向映射和互补滤波；
- ST7789 使用40MHz SPI和20行同步分条缓冲；
- 独立FreeRTOS任务约10FPS刷新黑底圆形角度界面；
- 启动阶段显示 `I2C`、`MPU`、`HOLD:3`、`CAL` 和错误码；
- 不依赖第三方 Arduino 库，只使用 Arduino-ESP32 内置组件。

## 工程结构

```text
digital_level_arduino/
├── digital_level_arduino.ino  setup/loop入口与100Hz调度
├── board_config.h             引脚、频率、轴向和安装偏差
├── board_i2c.cpp/.h           Wire总线初始化
├── i2c_scanner.cpp/.h         地址扫描与WHO_AM_I检查
├── mpu6050.cpp/.h             寄存器驱动和陀螺零偏校准
├── level_estimator.cpp/.h     重力倾角与互补滤波
├── st7789_display.cpp/.h      Arduino SPI同步分条驱动
└── level_ui.cpp/.h            圆形、点阵字体和UI任务
```

Arduino IDE 要求主 `.ino` 文件名与工程文件夹名称相同，不要只重命名其中一个。

## Arduino IDE 使用

1. 安装 Arduino IDE 2.x；
2. 在开发板管理器安装 Espressif 的 `esp32` 支持包；
3. 打开 `digital_level_arduino.ino`；
4. 开发板选择 `ESP32C3 Dev Module`；
5. 根据开发板连接方式配置 `USB CDC On Boot`；
6. 点击验证或上传，并打开115200波特率串口监视器。

命令行验证方式：

```bash
arduino-cli core install esp32:esp32
arduino-cli compile --fqbn esp32:esp32:esp32c3 arduino/digital_level_arduino
```

维护者已在2026-08-17使用 ESP32 Arduino Core 3.3.7 完成编译验证。

## 接线

接线与根目录 [README](../../README.md) 完全相同：

- MPU6050：SDA=GPIO8、SCL=GPIO9、地址0x68；
- ST7789：SCLK=GPIO4、MOSI=GPIO6、CS=GPIO7、DC=GPIO3、RST=GPIO10。

## 与 ESP-IDF 版的关键差异

| 主题 | Arduino版 | ESP-IDF版 |
| --- | --- | --- |
| 应用入口 | `setup()` / `loop()` | `app_main()` |
| I2C | 全局 `Wire` 对象 | 总线句柄和设备句柄 |
| SPI | `SPI.writeBytes()`同步发送 | `esp_lcd`双DMA异步流水线 |
| 错误表达 | `bool`和串口文字 | `esp_err_t`和分层错误码 |
| 周期调度 | `micros()`截止时间 | `vTaskDelayUntil()`与`esp_timer` |
| UI共享状态 | `portMUX_TYPE`临界区 | `portMUX_TYPE`临界区 |

两版最重要的共同点是数据链相同：

```text
MPU6050样本 -> 物理量换算 -> 互补滤波 -> 安装偏差 -> UI快照 -> 圆形角度
```

完整逐文件对照见根目录的
[中文教程](../../docs/esp-idf-beginner-tutorial.md)。

## 教学版需要学习者完成的内容

与IDF版一样，本工程不会自动适配所有传感器安装方向，也没有加速度计六面校准、
NVS参数保存、运行期I2C恢复和成品UI。请从根目录
[教学任务](../../docs/教学任务.md) 的 T01、T02 开始验证。

## 常见问题

- 屏幕横竖或镜像错误：修改 `board_config.h` 的 `LCD_MADCTL`；
- 扫描不到0x68：核对共地、SDA/SCL、供电和AD0；
- 角度对错误方向响应：核对 `LEVEL_LONGITUDINAL_ACCEL` 和
  `LEVEL_ROTATION_GYRO`；
- 动态方向与静态重力角相反：确认轴无误后修改 `LEVEL_GYRO_SIGN`；
- `RAD_TO_DEG` 宏冲突：不要声明同名常量，本项目使用
  `RADIANS_TO_DEGREES` 避免 Arduino 核心宏替换。
