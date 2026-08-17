# ESP32-C3 电子水平仪教学版

这是一个面向嵌入式初学者的电子水平仪双实现工程。项目使用 ESP32-C3、
MPU6050 和 ST7789，把“读取传感器、估算倾角、刷新屏幕”这条数据链分别用
ESP-IDF 和 Arduino 实现，并有意移除产品化界面和扩展功能。

项目的三个核心亮点：

- 同一硬件与算法同时提供 Arduino 和 ESP-IDF 实现；
- 一份3000余行、3万字级的完整中文项目教程；
- 两套源码都使用面向初学者的充分中文注释。

屏幕运行时只有三项视觉内容：黑色背景、一个圆形边框、圆内带符号角度。
启动阶段会在圆内显示 `I2C`、`MPU`、`HOLD:3`、`CAL` 等短状态文字。

> 这不是下载后即可用于所有硬件的成品固件。项目保留了若干安全的教学任务，
> 学习者需要理解轴向、校准和异常处理后，才能让它在自己的结构上准确工作。
> 所有已知教学缺口均登记在 [教学任务](docs/教学任务.md) 中。

## 项目边界

本仓库的源码基线来自原项目提交 `902d0e4`：
`修正水平仪轴向与启动校准流程`。

开源教学版保留：

- ESP-IDF 5.x 工程结构；
- Arduino-ESP32 对照工程；
- ESP32-C3 的 I2C 与 SPI 外设初始化；
- MPU6050 地址扫描、身份检查、寄存器配置和六轴读取；
- 开机静止校准陀螺仪零偏，移动后自动重试；
- 100Hz 采样与互补滤波；
- ST7789 双 DMA 分条刷新；
- 一个圆形和一个角度数值组成的最小界面。
- 从工程结构到双框架迁移的72章中文教程。

本仓库不包含：

- 原项目后续提交中的任何实现；
- 复杂仪表盘、方向环、动画、温度、电池和自动翻转界面；
- 蜂鸣器提示、按键交互、NVS 参数保存；
- 加速度计六面校准和成品级精度补偿；
- 宣传视频及原始硬件资料。

更详细的取舍见 [版本边界](docs/版本边界.md)。

## 硬件连接

### ST7789（320×240，四线 SPI）

| ST7789 | ESP32-C3 | 说明 |
| --- | --- | --- |
| VCC | 3V3 | 屏幕电源 |
| GND | GND | 共地 |
| SCL | GPIO4 | SPI SCLK |
| SDA | GPIO6 | SPI MOSI |
| CS | GPIO7 | 片选 |
| DC | GPIO3 | 数据/命令 |
| RES | GPIO10 | 复位 |

### MPU6050（GY-521）

| GY-521 | ESP32-C3 | 说明 |
| --- | --- | --- |
| VCC | 5V | 仅适用于带板载稳压的常见 GY-521 模块 |
| GND | GND | 共地 |
| SDA | GPIO8 | I2C SDA |
| SCL | GPIO9 | I2C SCL |
| AD0 | 不接 | 默认地址 `0x68` |

不同模块的电源设计可能不同，上电前应先核对自己的模块原理图。

## 阅读顺序

建议先阅读 [代码导读](docs/代码导读.md) 和
[完整中文教程](docs/esp-idf-beginner-tutorial.md)，再按下面顺序进入源码：

1. `main/app_main.c`：观察初始化顺序和 100Hz 主循环；
2. `main/board_config.h`：理解引脚、轴向和安装参数；
3. `main/mpu6050.c`：理解寄存器配置、数据换算和零偏校准；
4. `main/level_estimator.c`：理解重力角、陀螺积分和互补滤波；
5. `main/level_ui.c`：理解分条画布、点阵字符和独立显示任务；
6. `main/st7789_display.c`：理解 SPI、DMA、回调和信号量。

完成 IDF 主线后，打开
[`arduino/digital_level_arduino`](arduino/digital_level_arduino/README.md)，
按同名模块逐个比较 `Wire/SPI/setup/loop` 与 IDF 句柄、CMake、esp_lcd 的差异。

## ESP-IDF 手动构建

本仓库不会由维护脚本自动执行 IDF 编译。请学习者进入自己的 ESP-IDF 环境后
手动运行：

```bash
idf.py set-target esp32c3
idf.py build
idf.py -p /dev/你的串口 flash monitor
```

维护者已在 2026-08-16 使用 ESP-IDF 5.5 和 `esp32c3` 目标完成全量构建：
`digital_level_lesson.bin` 大小为 `0x3e000` 字节，默认 1MB 应用分区剩余约 76%。
这里记录的是编译与链接验证，不代表已经替学习者完成实机接线、烧录和精度校准。

## Arduino 手动构建

Arduino IDE 选择 `ESP32C3 Dev Module` 后可以直接验证草图，也可以使用命令行：

```bash
arduino-cli compile --fqbn esp32:esp32:esp32c3 arduino/digital_level_arduino
```

维护者已在 2026-08-17 使用 ESP32 Arduino Core 3.3.7 编译通过：程序存储空间
约338KB（25%），全局变量约27KB（8%）。

如果构建或实机运行出现问题，请保留完整终端输出，并优先对照
[教学任务](docs/教学任务.md) 和 [代码导读](docs/代码导读.md)。

## 预期启动流程

1. 屏幕圆内出现 `I2C`，程序扫描总线并确认 `WHO_AM_I=0x68`；
2. 出现 `MPU`，程序配置量程、采样率和低通滤波；
3. `HOLD:3` 倒计时期间保持设备静止；
4. `CAL` 表示正在采集陀螺仪零偏；
5. 如果出现 `MOVE`，说明校准期间发生移动，程序会自动重试；
6. 校准成功后，圆内持续显示类似 `+12.3°` 的角度。

## 许可证

项目使用 [MIT License](LICENSE)。第三方芯片、开发框架和硬件名称归各自权利人所有。

## 支持与关注

如果这个项目和教程对你有帮助，欢迎通过下面的方式支持或关注作者。

<p align="center">
  <img src="docs/images/wechat-support-code.png" alt="微信赞赏码" width="40%">
  &nbsp;&nbsp;
  <img src="docs/images/douyin-profile-code.png" alt="抖音账号二维码" width="40%">
</p>
