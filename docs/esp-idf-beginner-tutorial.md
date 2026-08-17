# 从零读懂一个 ESP32-C3 电子水平仪双实现工程

这是一份面向嵌入式初学者的项目式教程。我们不从孤立的 API 开始，而是沿着一个可以真实运行的电子水平仪，学习 ESP-IDF 工程结构、CMake 组件、I2C、SPI LCD、FreeRTOS 任务、错误处理和传感器融合，并用同一套硬件的 Arduino 实现进行对照。

教程已经按开源教学版修订，对应仓库中的实际代码。当前界面有意保持最小：黑色背景、一个圆形边框和圆内角度；复杂产品界面、蜂鸣器和自动参数保存被留作扩展练习。建议先完整读一遍，再一边打开两套源码一边完成“阅读路线”和“练习”。

> 版本说明：本教程最初随原项目提交 `902d0e4` 编写，开源版保留了驱动、算法、
> DMA、任务和 Arduino/IDF 对照的主体内容，并将产品化 UI 章节改写为当前最小
> 界面。文中出现的文件链接都应能在本仓库中找到。

## 教程导航

- 第1～25章：先建立 ESP-IDF、硬件、驱动、算法、任务和DMA的基础概念。
- 第26～33章：理解工程依赖、构建阶段、根目录文件和公共数据类型。
- 第34～39章：逐文件解析 I2C、MPU6050、互补滤波和应用入口。
- 第40～44章：逐文件解析ST7789、DMA、点阵字库和最小UI绘制管线。
- 第45～57章：把启动时序、运行上下文、错误传播、文档关系和扩展方法串成完整工程。
- 第58～72章：用同一套硬件对照 Arduino 版，逐文件理解 Arduino 与 ESP-IDF 的相同逻辑和底层差异。

如果你第一次使用 ESP-IDF，请从第1章顺序阅读；如果已经能编译烧录，想直接理解源码，可从第26章开始；查找某个文件时，可以直接跳到第49章的总索引。

## 1. 最终做成了什么

硬件由三部分组成：

- ESP32-C3：运行程序并协调所有外设。
- GY-521（MPU6050）：提供三轴加速度、三轴角速度和芯片温度。
- ST7789 320×240 SPI 屏幕：显示启动状态、圆形边框和角度。

软件每10ms读取一次 MPU6050，用互补滤波计算尺身长轴相对重力方向的角度。显示任务独立以约10FPS刷新屏幕，因此100Hz传感器采样不会被整屏绘制拖慢。

数据流如下：

```mermaid
flowchart LR
    MPU["MPU6050<br/>加速度+角速度"] --> Driver["mpu6050.c<br/>寄存器读取与单位换算"]
    Driver --> Filter["level_estimator.c<br/>互补滤波"]
    Filter --> Main["app_main.c<br/>100Hz主循环"]
    Main --> UI["level_ui.c<br/>10FPS绘制任务"]
    UI --> LCD["st7789_display.c<br/>SPI DMA分条传输"]
```

## 2. ESP-IDF 和 Arduino 有什么不同

Arduino 通常把程序写在 `setup()` 和 `loop()` 中，并通过封装好的库操作硬件。ESP-IDF 是 Espressif 官方开发框架，更接近产品级嵌入式开发：

- 入口是 `app_main()`，不是 `main()`、`setup()` 或 `loop()`。
- 默认运行 FreeRTOS，可以创建多个任务、信号量和临界区。
- 外设 API 返回统一的 `esp_err_t`，便于逐层处理错误。
- 工程由 CMake 和“组件”组织，不是把所有源码放在一个草图文件里。
- 可以直接使用 I2C、SPI、GPIO、DMA、esp_lcd 等官方驱动。

这意味着初始概念更多，但代码的边界更清楚，也更适合逐步扩展为正式产品。

## 3. 准备开发环境

本工程基于 ESP-IDF 5.x API，开源版已使用 ESP-IDF 5.5 完成构建验证。建议使用官方安装器或 VS Code 的 Espressif IDF 扩展安装同一主版本。

在 macOS/Linux 终端进入 ESP-IDF 环境的常见方式是：

```bash
source ~/esp/esp-idf/export.sh
```

然后确认工具可用：

```bash
idf.py --version
```

进入本项目根目录后，可以依次执行：

```bash
idf.py set-target esp32c3
idf.py build
idf.py -p /dev/tty.usbmodemXXXX flash monitor
```

说明：

- 本项目已经在根 `CMakeLists.txt` 中固定 `IDF_TARGET=esp32c3`，通常不必重复 `set-target`。
- 串口名称因电脑和开发板而异，可先用 `idf.py --list-targets` 查看目标，用 `ls /dev/tty.*` 查找 macOS 串口。
- 退出串口监视器通常使用 `Ctrl+]`。
- `idf.py build` 的生成物都在 `build/`，该目录不应提交到 Git。

## 4. 硬件接线

### 4.1 ST7789

| 屏幕引脚 | ESP32-C3 | 作用 |
| --- | --- | --- |
| VCC | 3V3 | 电源 |
| GND | GND | 共地 |
| SCL | GPIO4 | SPI 时钟 SCLK |
| SDA | GPIO6 | SPI 数据 MOSI |
| CS | GPIO7 | 片选 |
| DC | GPIO3 | 数据/命令选择 |
| RES | GPIO10 | 硬件复位 |

屏幕丝印的 `SCL/SDA` 在这里属于 SPI，而不是 I2C。判断接口不能只看名字，还要结合模块说明和其他引脚：同时出现 `CS`、`DC` 时通常是 SPI 屏幕。

### 4.2 GY-521 / MPU6050

| 模块引脚 | ESP32-C3 | 作用 |
| --- | --- | --- |
| VCC | 5V | GY-521 板载稳压器输入 |
| GND | GND | 共地 |
| SDA | GPIO8 | I2C 数据 |
| SCL | GPIO9 | I2C 时钟 |
| AD0 | 不接 | 模块默认下拉，地址为0x68 |
| INT | 不接 | 当前使用轮询读取 |
| XDA/XCL | 不接 | MPU6050 辅助 I2C，本项目不用 |

MPU6050 芯片本身是3.3V器件。这里的5V只针对图片所示、带稳压器的 GY-521 模块；如果使用裸芯片或其他转接板，必须查看对应原理图。

### 4.3 上电前的最后检查

教学版只需要屏幕和 MPU6050，不连接蜂鸣器、按键或电池检测。首次上电前确认：

- ESP32-C3、屏幕和传感器必须共地；
- ST7789 的 `SDA/SCL` 是 SPI 信号，不要接到 MPU6050 的 I2C 引脚；
- 不同 GY-521 模块的稳压和上拉设计可能不同，应先核对自己的模块原理图；
- GPIO5 在教学版中未使用，不需要连接任何外设。

## 5. 先认识工程目录

```text
digital_level_lesson/
├── CMakeLists.txt                       工程入口，固定芯片目标和工程名
├── sdkconfig.defaults                   可提交的默认配置
├── README.md                            项目介绍、接线和快速使用
├── docs/
│   ├── esp-idf-beginner-tutorial.md     本教程
│   ├── 代码导读.md                       快速数据流说明
│   ├── 教学任务.md                       已知缺口和练习
│   └── 版本边界.md                       开源范围说明
├── arduino/digital_level_arduino/       Arduino对照工程
└── main/                                ESP-IDF应用组件
    ├── CMakeLists.txt                   列出参与编译的源文件
    ├── app_main.c                       初始化流程和100Hz主循环
    ├── board_config.h                   所有引脚、频率、轴向和安装偏差
    ├── board_i2c.c/.h                   创建并共享I2C总线
    ├── i2c_scanner.c/.h                 地址扫描和MPU6050身份检查
    ├── mpu6050.c/.h                     MPU6050寄存器驱动
    ├── level_estimator.c/.h             倾角算法与互补滤波
    ├── st7789_display.c/.h              SPI屏幕、DMA和分条传输
    └── level_ui.c/.h                    圆形、点阵字体和显示任务
```

在 C 项目中，通常让 `.h` 表达公开接口，让 `.c` 保存实现细节：

- 其他模块需要调用的函数和共享类型写在 `.h`。
- 只在本模块使用的函数和变量在 `.c` 中声明为 `static`。
- `static` 文件变量不会被其他 `.c` 直接访问，可减少意外耦合。

## 6. CMake 如何把源码变成固件

根 `CMakeLists.txt` 做三件事：

```cmake
cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET "esp32c3")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(digital_level_lesson)
```

`main/CMakeLists.txt` 使用 `idf_component_register()` 注册组件：

```cmake
idf_component_register(
    SRCS
        "app_main.c"
        "board_i2c.c"
        ...
    INCLUDE_DIRS "."
)
```

新增一个 `.c` 文件后，如果忘记把它加入 `SRCS`，常见结果是链接阶段出现 `undefined reference`。只新增 `.h` 通常不用列入 `SRCS`。

`INCLUDE_DIRS "."` 表示 `main/` 是该组件的公共头文件搜索目录，因此源码可以写：

```c
#include "mpu6050.h"
```

而不必写绝对路径。

## 7. app_main：从哪里开始读程序

ESP-IDF 启动完成后会调用：

```c
void app_main(void)
```

本项目初始化顺序是：

1. 初始化 SPI、ST7789 和 DMA 缓冲。
2. 创建独立界面任务，使后续阶段都有屏幕反馈。
3. 创建 I2C 主总线。
4. 扫描 I2C 地址并检查 MPU6050 的 `WHO_AM_I`。
5. 创建 MPU6050 设备句柄并配置寄存器。
6. 倒计时后采集300个静止样本，校准陀螺仪零偏。
7. 进入100Hz无限循环：读取、融合并发布角度快照。

每一步都检查 `esp_err_t`：

```c
esp_err_t err = board_i2c_init();
if (err != ESP_OK) {
    ESP_LOGE(TAG, "I2C初始化失败: %s", esp_err_to_name(err));
    return;
}
```

这是值得养成的习惯。不要假定硬件调用永远成功，否则接线错误最终会在完全无关的位置表现为崩溃。

## 8. 日志系统

每个 `.c` 文件通常定义自己的标签：

```c
static const char *TAG = "mpu6050";
```

然后按严重程度输出：

```c
ESP_LOGI(TAG, "初始化成功");
ESP_LOGW(TAG, "检测到可恢复异常");
ESP_LOGE(TAG, "初始化失败: %s", esp_err_to_name(err));
```

`I/W/E` 分别表示 Info、Warning 和 Error。日志中带时间戳和模块标签，比直接 `printf` 更适合多任务程序。

本项目传感器采样是100Hz，但只每50帧打印一次，也就是约2Hz。高频串口日志会占用 CPU 和串口带宽，甚至改变原本要观察的实时行为。

## 9. ESP-IDF 5.x 的 I2C 分层

新版 I2C Master API 把对象分成两层。

### 9.1 总线对象

`board_i2c.c` 使用 `i2c_new_master_bus()` 创建总线，配置内容包括：

- 使用哪个 I2C 控制器。
- SDA/SCL 分别连接哪个 GPIO。
- 是否启用内部上拉。
- 数字毛刺滤波参数。

总线句柄保存在模块私有变量中：

```c
static i2c_master_bus_handle_t s_i2c_bus;
```

### 9.2 设备对象

`mpu6050.c` 使用 `i2c_master_bus_add_device()` 把地址0x68的设备挂到总线上。设备配置包含七位地址和400kHz时钟。

这样同一条总线未来可以挂多个设备，每个设备拥有不同地址和速度，但共享 SDA/SCL 硬件。

### 9.3 扫描和身份检查

`i2c_master_probe()` 只检查某个地址是否 ACK。扫描0x08到0x77可以快速发现：

- 供电是否正常。
- SDA/SCL 是否接反。
- AD0 是否改变了地址。
- 总线是否被某根线拉死。

地址0x68应答后，程序再读取 `WHO_AM_I` 寄存器0x75。标准 MPU6050 返回0x68。仅有地址应答并不能证明芯片型号正确。

## 10. MPU6050 驱动

### 10.1 为什么使用寄存器宏

驱动没有在业务代码中直接散写数字，而是定义：

```c
#define MPU6050_REG_PWR_MGMT_1 0x6B
#define MPU6050_REG_WHO_AM_I   0x75
```

名称能表达意义，也方便拿数据手册逐项核对。

### 10.2 当前配置

- 加速度计量程：±2g，灵敏度16384 LSB/g。
- 陀螺仪量程：±250°/s，灵敏度131 LSB/(°/s)。
- 数字低通滤波：约44Hz。
- 输出更新率：100Hz。
- 时钟源：X轴陀螺仪 PLL。

水平尺通常关心小角度精度，因此选择最小量程可获得最高分辨率。

### 10.3 为什么一次读取14字节

从 `ACCEL_XOUT_H`（0x3B）连续读取：

```text
Accel X, Y, Z = 6字节
Temperature   = 2字节
Gyro X, Y, Z  = 6字节
总计          = 14字节
```

一次突发读取减少事务开销，并让所有轴尽量属于同一数据帧。若分七次读取，芯片可能在中途更新寄存器，造成不同轴来自不同时间。

MPU6050 以高字节在前存储16位数据，程序显式拼接：

```c
return (int16_t)(((uint16_t)data[0] << 8) | data[1]);
```

### 10.4 原始值换算

```text
accel_g   = accel_raw / 16384
gyro_dps  = gyro_raw / 131 - gyro_bias
temp_c    = temperature_raw / 340 + 36.53
```

注意：MPU6050 的温度是芯片内部温度，不是精确环境温度计。

## 11. “静止校准”不等于“水平校准”

开机校准计算的是陀螺仪零偏。理想情况下，静止时角速度应该是0°/s，但真实芯片可能持续输出一个很小偏移。若直接积分，这个偏移会让角度不断漂移。

因此程序让设备保持静止，采集300个样本并计算平均值：

```text
修正角速度 = 原始角速度 - 静止平均值
```

模块可以处于任意角度，只要不动即可。把它放在斜面上不会把斜面错误定义为0°。

程序还用 Welford 在线算法计算标准差。若标准差过大，说明校准期间移动过，程序拒绝这次结果。

## 12. 如何从重力计算绝对倾角

当前实物中 MPU6050 的 Y 轴沿尺身长边。静止时，加速度计测到的主要是重力。纵向角计算式为：

```text
angle_acc = atan2(-Ay, sqrt(Ax² + Az²))
```

为什么分母同时使用 X 和 Z？因为尺子可能正面朝上、侧放或处于两者之间。`sqrt(Ax² + Az²)` 表示所有“垂直于尺身长轴”的重力分量，因此不要求屏幕始终朝上。轴映射集中在 `board_config.h`，模块安装方向再改变时不需改数学结构。

为什么使用 `atan2`？它能正确处理分母接近0的垂直状态，也能保留方向信息。

结果限制为 -90° 到 +90°：

- 0°：长边水平。
- +90°或-90°：长边垂直。
- 正负号：表示向哪一端倾斜。

## 13. 互补滤波

仅使用加速度角，静止时准确，但手持移动会抖动；仅使用陀螺仪积分，短期平滑，但长期漂移。

本项目先用陀螺仪预测：

```text
angle_gyro = angle_previous + gyro_y × dt
```

再与加速度角融合：

```text
alpha = tau / (tau + dt)
angle = alpha × angle_gyro + (1-alpha) × angle_acc
```

当前 `tau=0.5s`，100Hz时 `dt≈0.01s`，所以 `alpha≈0.98`。每一帧主要采用平滑的陀螺预测，同时用少量重力角慢慢消除漂移。

当三轴加速度模长明显偏离1g时，说明存在较强运动加速度，重力角暂时不可靠。程序短时间只使用陀螺仪预测。

## 14. FreeRTOS 周期任务

传感器循环使用：

```c
TickType_t previous_wake_time = xTaskGetTickCount();
while (true) {
    // 读取和处理
    vTaskDelayUntil(&previous_wake_time, pdMS_TO_TICKS(10));
}
```

`vTaskDelay(10ms)` 是“从现在再等10ms”，执行时间会被累加到周期中；`vTaskDelayUntil()` 是“按照上一个计划时间推到下一周期”，更适合稳定采样。

真实 `dt` 仍使用 `esp_timer_get_time()` 计算，因为任务调度不可能绝对精准。陀螺积分必须使用真实经过时间。

## 15. 为什么显示单独创建任务

传感器需要100Hz，而最小教学界面约10FPS已经足够观察。如果把完整绘图塞进100Hz循环：

- 会重复绘制大量用户看不到的帧。
- 屏幕传输可能拖慢采样周期。
- 后续增加菜单会让主循环越来越复杂。

因此 `level_ui_start()` 通过 `xTaskCreate()` 创建显示任务。主循环只调用 `level_ui_update()` 发布最新值。

两个任务会访问同一个状态结构，所以使用临界区：

```c
taskENTER_CRITICAL(&s_ui_state_lock);
state = s_ui_state;
taskEXIT_CRITICAL(&s_ui_state_lock);
```

锁内只复制状态，绘图在解锁后进行。临界区不应包围耗时 SPI 传输，否则会影响系统响应。

## 16. ST7789、DMA 与双缓冲

一整帧需要：

```text
320 × 240 × 2字节 = 153600字节
```

对没有 PSRAM 的 ESP32-C3 来说，一块完整帧缓冲已经很大。本项目只分配20行：

```text
320 × 20 × 2字节 = 12800字节/块
两块合计 = 25600字节
```

双缓冲流程：

1. CPU 把第1条画进缓冲A并提交给SPI DMA。
2. DMA发送A时，CPU把第2条画进缓冲B。
3. 两块都在传输时，通过计数信号量等待最早一块完成。
4. 重用已完成的缓冲，直到整帧发送结束。

DMA完成回调运行在中断上下文，必须使用 `xSemaphoreGiveFromISR()`，不能调用会阻塞的普通 API。

## 17. 分条绘图为什么仍能像完整画布

`level_ui.c` 的绘图函数接收 `strip_canvas_t`，其中记录当前缓冲代表整屏的哪几行。所有像素最终都通过 `set_pixel()`：

- 超出320×240直接忽略。
- 不属于当前分条的像素忽略。
- 属于当前分条时，换算成缓冲区局部下标。

这样上层仍可以按完整屏幕坐标画圆、文字和旋转图形，不必为每一条重写界面逻辑。

## 18. RGB565 颜色

ST7789 使用16位 RGB565：

- 红色5位。
- 绿色6位，因为人眼对绿色更敏感。
- 蓝色5位。

输入通常是每通道8位 RGB888，所以需要丢弃低位并重新排列。ESP32-C3 内存是小端，而屏幕像素按大端发送，本项目的 `st7789_display_rgb565()` 最后还交换两个字节。

如果画面颜色明显不对，可检查：

- RGB/BGR 元素顺序。
- 是否需要 `esp_lcd_panel_invert_color()`。
- 是否重复或遗漏字节交换。

## 19. 为什么教学版先做最小界面

当前 UI 只包含四层：黑色背景、青色圆框、白色ASCII角度和度数符号。这样做不是
因为 ESP32-C3 不能实现复杂动画，而是为了让初学者先掌握最核心的绘图链：

```text
共享状态快照 -> 分条回调 -> set_pixel -> RGB565缓冲 -> SPI DMA
```

圆框通过比较 `dx²+dy²` 是否位于内外半径平方之间生成，不需要逐像素开方。
角度使用5×7点阵按整数倍放大，不依赖外部字体库。理解这两种图元后，再增加
旋转、动画、图标或抗锯齿会更容易定位问题。

## 20. 为什么UI共享的是快照而不是传感器对象

100Hz主任务只向 `level_ui_update()` 发布一个最终角度。UI任务不直接持有I2C句柄，
也不读取MPU6050，因此显示卡顿不会改变采样时序，显示代码也无法意外改写驱动状态。

共享状态在短临界区中整体复制，绘图和SPI传输都在锁外执行。这体现了一个重要原则：

- 锁只保护“需要保持一致的小数据”；
- 慢速I/O和逐像素循环绝不能放进临界区；
- 不同任务通过明确的数据快照协作，而不是互相调用对方内部实现。

## 21. 安装偏差与掉头校准

即使传感器本身准确，也很难把芯片的实物长轴与长尺底面安装得绝对平行。程序预留：

```c
#define BOARD_LEVEL_INSTALLATION_OFFSET_DEG 0.0f
```

不需要已知水平面也能求安装偏差：

1. 在任意稳定平面的同一位置读取带符号角度 `A`。
2. 保持同一接触面，把整把尺在平面内掉头180°，放回原位置，读取 `B`。
3. 安装偏差为 `(A+B)/2`。
4. 平面真实坡度为 `(A-B)/2`。

未来可以加入按键和 NVS，把这个过程做成一键校准并永久保存。

## 22. 常见问题排查

### I2C 扫描不到0x68

依次检查：

1. VCC 和 GND 是否接反，所有模块是否共地。
2. SDA 是否接 GPIO8，SCL 是否接 GPIO9。
3. AD0 是否被拉高；拉高时地址会变成0x69，而本项目固定使用0x68。
4. SDA/SCL 是否都有上拉。
5. 串口是否出现 I2C timeout；超时常意味着某根线被持续拉低。

### 地址存在，但 WHO_AM_I 不是0x68

可能是：

- 模块不是 MPU6050。
- 市售兼容芯片身份值不同。
- I2C 通信受干扰导致读数错误。

不要为了“让程序继续跑”而直接删除身份检查，应先确认真实芯片和数据手册。

### 屏幕黑屏

检查：

- `SCL/SDA` 是否按 SPI 的 SCLK/MOSI 接线。
- CS、DC、RES 是否对应 GPIO7、GPIO3、GPIO10。
- 供电是否为3.3V。
- 串口是否打印 ST7789 初始化失败。
- 模块是否实际为240×320 ST7789，偏移和颜色反相要求是否不同。

### 屏幕镜像、横竖颠倒

查看 `st7789_display.c` 中：

```c
esp_lcd_panel_swap_xy(...);
esp_lcd_panel_mirror(...);
```

不同厂家模块的FPC安装方向不一定一致，可能需要改变 mirror 的两个布尔值。

### 启动状态文字缺少某个字符

教学版只内置实际使用的5×7 ASCII子集。新增状态单词时，如果字母显示为空白，
需要在 `level_ui.c` 的 `get_glyph()` 中补充对应字形和 `switch` 映射。

### 角度方向相反

传感器长轴与尺身安装方向相反时，可以：

- 物理旋转模块180°；或
- 调整 `board_config.h` 中长轴/陀螺仪轴映射和符号，同时重新检查界面内外旋转方向。

## 23. 推荐的源码阅读顺序

第一次阅读不要从最长的 `level_ui.c` 开始。建议：

1. `board_config.h`：先掌握硬件和关键参数。
2. `app_main.c`：建立程序完整运行流程。
3. `board_i2c.c` 与 `i2c_scanner.c`：理解总线、设备和诊断。
4. `mpu6050.h/.c`：理解驱动层如何输出物理单位。
5. `level_estimator.h/.c`：理解纯算法层。
6. `st7789_display.c`：学习 SPI、DMA、回调与信号量。
7. `level_ui.c`：最后理解分条画布、圆形和点阵字体。

## 24. 适合初学者的扩展练习

按难度从低到高：

1. 在串口增加原始 Ax/Ay/Az 输出，并用多个姿态核对轴向映射。
2. 修改圆框颜色、半径和点阵放大倍数，观察分条裁剪是否仍正确。
3. 给界面增加MPU6050芯片温度，并说明它不是精密环境温度。
4. 增加“接近0°”颜色提示，但不要把判断写进传感器驱动。
5. 接入按键，并用定时扫描处理短按/长按。
6. 使用 NVS 保存用户设置和安装偏差。
7. 实现“同一平面掉头180°”双点校准向导。
8. 为运行期I2C失败增加限频日志与自动恢复。
9. 将轮询读取改成 MPU6050 INT 数据就绪中断。
10. 为 `level_estimator.c` 编写不依赖硬件的主机单元测试。

## 25. 初学者需要记住的设计原则

- 引脚和教学参数集中配置，不要散落魔法数字。
- `.h` 声明接口，`.c` 隐藏实现，模块之间通过清晰数据结构协作。
- 每个硬件 API 都检查 `esp_err_t`。
- 实时循环不要使用长阻塞延时，不要高频打印日志。
- 驱动负责通信和单位换算，算法负责计算，UI负责呈现。
- 多任务共享数据时缩短临界区，绝不把慢速 I/O 放进锁内。
- 身份检查、参数范围检查和超时不是多余代码，而是让硬件项目可诊断的关键。
- 校准前先明确“校准的是什么误差”，不要把静止校准误解为水平归零。

完成这份项目后，你已经接触到 ESP-IDF 中最常用的一组基础能力：组件化工程、GPIO、I2C、SPI、esp_lcd、DMA、FreeRTOS任务、信号量、临界区、日志、错误码以及传感器融合。下一步不必立刻追求更复杂框架，先尝试完成上面的扩展练习，理解会更加牢固。

---

# 第二部分：逐文件、逐接口解剖整个工程

前面的章节回答“项目用了哪些技术”。从这里开始，我们回答更具体的问题：

- 每个文件为什么存在？
- 哪个文件包含它，哪个函数调用它？
- 一段代码的输入从哪里来，输出去了哪里？
- 如果删掉某个文件，工程会在哪个阶段出错？
- 如果要更换引脚、传感器、算法或屏幕，应从哪一层修改？

教程不使用固定行号，因为继续开发后行号会变化。每个小节会给出“文件路径”和“搜索定位词”。在编辑器中打开文件后搜索函数名或宏名，就能稳定找到对应代码。

## 26. 如何使用这部分教程

推荐同时打开三个窗口：

1. 左侧显示工程目录树。
2. 中间打开本教程。
3. 右侧打开教程正在解析的源码文件。

看到类似下面的提示时：

```text
文件：main/app_main.c
搜索：void app_main(void)
```

就在编辑器中打开 `main/app_main.c`，搜索 `void app_main(void)`。然后先读教程，再回到源码看完整上下文。

不要只复制代码片段。教程中的片段通常省略了错误处理或无关字段，仓库源码才是完整实现。

## 27. 一张图看懂“谁依赖谁”

下面是编译期的包含和调用关系。箭头 `A --> B` 表示“A需要B提供的类型、宏或函数”。

```mermaid
flowchart TD
    App["app_main.c<br/>应用编排"] --> Config["board_config.h<br/>引脚与参数"]
    App --> BusH["board_i2c.h"]
    App --> ScanH["i2c_scanner.h"]
    App --> MpuH["mpu6050.h"]
    App --> EstH["level_estimator.h"]
    App --> DisplayH["st7789_display.h"]
    App --> UiH["level_ui.h"]

    BusC["board_i2c.c"] --> Config
    ScanC["i2c_scanner.c"] --> Config
    MpuC["mpu6050.c"] --> Config
    DisplayC["st7789_display.c"] --> Config
    UiC["level_ui.c"] --> Config

    EstH --> MpuH
    UiH --> DisplayH
```

这里有两个重要规律：

1. `board_config.h` 位于依赖树底部。所有硬件实现都可以读取配置，但配置文件不反过来依赖任何业务模块。
2. `app_main.c` 位于最上层。它依赖很多模块，但其他模块不应包含 `app_main.c` 或调用应用入口。

这种单向依赖能防止循环包含。例如：如果 `mpu6050.h` 又包含 `app_main.c`，就会让驱动和应用互相绑死，驱动无法复用。

## 28. 编译期、启动期和运行期是三件不同的事

初学者常把“CMake找到文件”“固件启动”“任务循环”混在一起。这个工程可以分成三个阶段。

### 28.1 编译期

```text
CMakeLists.txt
  -> ESP-IDF构建系统
  -> main/CMakeLists.txt
  -> 编译所有.c
  -> 链接成ELF
  -> 生成BIN固件
```

此时没有开发板参与。引脚不会输出，I2C也不会扫描。编译器只检查语法、类型、声明和符号。

### 28.2 启动期

```text
Boot ROM
  -> 二级bootloader
  -> ESP-IDF系统初始化
  -> main_task
  -> app_main()
  -> 外设初始化
  -> 陀螺仪静止校准
```

启动期只执行一次。这里适合创建总线、检查芯片、分配缓冲和创建任务。

### 28.3 稳态运行期

```text
main_task：每10ms读取并计算一次
level_ui任务：约每100ms绘制并刷新一次
SPI DMA中断：每个分条传输完成时触发
```

运行期会持续到断电或复位。这里要特别避免阻塞、内存泄漏和无节制日志。

## 29. 根目录文件逐个解析

### 29.1 `CMakeLists.txt`：工程总入口

文件：[根 CMakeLists.txt](../CMakeLists.txt)

搜索定位：`cmake_minimum_required`

完整内容很短，但顺序不能随便交换：

```cmake
cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET "esp32c3")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(digital_level_lesson)
```

逐句解释：

#### `cmake_minimum_required(VERSION 3.16)`

告诉 CMake：项目依赖至少3.16版本的行为。它必须出现在较前位置，因为 CMake 需要先决定使用哪套兼容规则解释后续命令。

#### `set(IDF_TARGET "esp32c3")`

固定芯片目标。ESP32、ESP32-S3和ESP32-C3的 CPU 架构、GPIO数量、外设和启动文件不同。目标选择错误时，即使普通C代码能编译，也可能在链接或烧录阶段失败。

为什么放在 `include(project.cmake)` 之前？因为 ESP-IDF 构建系统导入时就需要知道目标芯片。放在后面可能已经来不及影响组件选择。

#### `include($ENV{IDF_PATH}/tools/cmake/project.cmake)`

`IDF_PATH` 是进入 ESP-IDF 环境后设置的环境变量。`project.cmake` 提供 `idf_component_register()`、目标管理、组件发现和固件生成逻辑。

如果终端提示找不到这个文件，通常不是项目源码问题，而是还没有执行 `export.sh`。

#### `project(digital_level_lesson)`

正式声明工程。`digital_level_lesson` 会出现在启动日志的 `Project name` 中，也是部分产物的基础名称。

为什么根文件不列出所有 `.c`？因为 ESP-IDF 按组件管理源码，源文件列表属于 `main/CMakeLists.txt`。

### 29.2 `sdkconfig.defaults`：可提交的默认配置

文件：[sdkconfig.defaults](../sdkconfig.defaults)

搜索定位：`CONFIG_LOG_DEFAULT_LEVEL_INFO`

```text
CONFIG_LOG_DEFAULT_LEVEL_INFO=y
```

ESP-IDF 有大量 Kconfig 选项。`idf.py menuconfig` 最终生成根目录下的 `sdkconfig`。但是 `sdkconfig` 常包含本机或当前实验阶段的完整配置，体积较大，也容易产生无意义差异。

本项目采用：

- 提交 `sdkconfig.defaults`，表达项目真正关心的默认值。
- 忽略 `sdkconfig`，让每位开发者在本机生成。

`INFO` 日志对学习项目很重要，因为它显示初始化顺序和扫描结果。如果改成 `WARN`，正常启动过程会安静很多，但初学者难以知道程序执行到哪里。

### 29.3 `.gitignore`：控制哪些文件进入仓库

文件：[.gitignore](../.gitignore)

重点规则：

```gitignore
/build/
/sdkconfig
/managed_components/
```

为什么忽略 `build/`？里面是编译器、链接器和 CMake 生成物，可由源码重新生成，而且包含绝对路径，跨电脑提交会制造大量冲突。

为什么提交 `sdkconfig.defaults` 而忽略 `sdkconfig`？前者是“项目意图”，后者是“某台电脑的展开结果”。

为什么忽略模块原始资料？本地数据手册和商家压缩包可能很大，也可能有再分发限制。开源仓库应优先提供官方资料链接，而不是直接打包第三方文件。

### 29.4 `README.md`：项目首页，而不是完整教材

文件：[README.md](../README.md)

README 负责让第一次打开仓库的人在几分钟内回答：

- 这是什么项目？
- 需要哪些硬件？
- 怎样接线？
- 怎样构建？
- 应该从哪里开始学习？

README 不应该无限膨胀成所有实现细节，所以它通过下面这段链接到本教程：

```markdown
[《从零读懂一个 ESP32-C3 电子水平仪双实现工程》](esp-idf-beginner-tutorial.md)
```

README 的“学习入口”表格又把读者分流到具体源码。也就是说，文档结构是：

```text
README（快速认识）
  -> 本教程（系统学习）
      -> 每个.c/.h（最终事实来源）
```

### 29.5 `docs/` 中的配套文档

除本教程外，仓库还提供：

- `代码导读.md`：用较短篇幅解释数据流和文件职责；
- `教学任务.md`：登记开源教学版有意保留的缺口、触发现象和修复方向；
- `版本边界.md`：说明源码基线、保留内容和未公开功能。

这些文件都不参与编译，但共同回答“代码怎样工作”“学习者还要完成什么”和
“开源范围到哪里”。它们与源码一样需要随功能变化同步维护。

### 29.6 `docs/esp-idf-beginner-tutorial.md`：从概念到源码的桥梁

文件：当前正在阅读的教程。

它同样不参与固件编译。删除教程不会改变设备运行，但会显著降低工程的学习价值。

文档中引用源文件时使用相对链接，例如：

```markdown
[app_main.c](../main/app_main.c)
```

`..` 表示从 `docs/` 返回仓库根目录，再进入 `main/`。使用相对路径后，无论仓库被克隆到哪台电脑，GitHub和本地Markdown查看器都能找到文件。

## 30. `main/CMakeLists.txt`：把模块交给编译器

文件：[main/CMakeLists.txt](../main/CMakeLists.txt)

搜索定位：`idf_component_register`

```cmake
idf_component_register(
    SRCS
        "app_main.c"
        "board_i2c.c"
        "i2c_scanner.c"
        "level_estimator.c"
        "level_ui.c"
        "mpu6050.c"
        "st7789_display.c"
    INCLUDE_DIRS "."
)
```

这里列出的每个 `.c` 会分别编译成目标文件，最后链接到固件中。

头文件为什么没有列出？头文件由 `#include` 在预处理阶段展开，不独立编译。`INCLUDE_DIRS "."` 告诉编译器可以在 `main/` 中寻找这些头文件。

如果新建 `battery_monitor.c/.h`：

1. 把 `battery_monitor.c` 加进 `SRCS`。
2. 不必把 `.h` 加进 `SRCS`。
3. 需要使用它的 `.c` 写 `#include "battery_monitor.h"`。

常见错误对应关系：

| 现象 | 常见原因 |
| --- | --- |
| `fatal error: xxx.h: No such file` | 头文件路径不在 INCLUDE_DIRS，或文件名写错 |
| `undefined reference to xxx` | 只有声明，没有把实现所在 `.c` 加入 SRCS |
| `multiple definition of xxx` | 在头文件中直接定义了非 static 全局变量，或重复编译源码 |

## 31. `.h` 和 `.c` 是怎样配对的

以 `board_i2c` 为例：

```text
board_i2c.h：声明 board_i2c_init() 和 board_i2c_get_bus()
board_i2c.c：真正实现这两个函数，并隐藏 s_i2c_bus
app_main.c：include 头文件后调用公开函数
```

编译过程可以理解为：

1. 预处理器把 `board_i2c.h` 的声明复制进 `app_main.c`。
2. 编译器因此知道函数参数和返回类型，可以检查调用是否正确。
3. `board_i2c.c` 独立编译，生成函数实现。
4. 链接器把 `app_main.c` 中的函数调用与 `board_i2c.c` 的实现连接起来。

头文件中的 `#pragma once` 防止同一声明被重复展开。

为什么不直接 `#include "board_i2c.c"`？因为包含 `.c` 会把实现文本复制进多个编译单元，容易造成重复定义，也破坏组件边界。

## 32. `board_config.h`：整个硬件工程的单一配置入口

文件：[board_config.h](../main/board_config.h)

这个文件没有对应 `.c`，因为它只提供编译期宏，不保存运行时状态。

### 32.1 GPIO 宏

搜索定位：`BOARD_LCD_PIN_SCLK`

```c
#define BOARD_LCD_PIN_SCLK GPIO_NUM_4
#define BOARD_LCD_PIN_MOSI GPIO_NUM_6
#define BOARD_I2C_PIN_SDA  GPIO_NUM_8
#define BOARD_I2C_PIN_SCL  GPIO_NUM_9
```

谁使用它们？

| 宏 | 读取文件 |
| --- | --- |
| LCD引脚 | `st7789_display.c` |
| I2C引脚 | `board_i2c.c`、`app_main.c`日志 |

为什么用 `GPIO_NUM_4` 而不是整数 `4`？ESP-IDF 的枚举类型能让代码含义更明确，也更容易被静态分析工具检查。

### 32.2 屏幕尺寸与分条高度

搜索定位：`BOARD_LCD_STRIP_LINES`

```c
#define BOARD_LCD_WIDTH       320
#define BOARD_LCD_HEIGHT      240
#define BOARD_LCD_STRIP_LINES 20
```

这三个宏同时影响：

- `st7789_display.c` 的 DMA 内存大小和分条循环。
- `level_ui.c` 的坐标边界、中心点和分条裁剪。

修改屏幕尺寸不能只改驱动中的一个数字，否则驱动认为是新尺寸，而 UI 仍按旧尺寸绘制，最终会越界或错位。

### 32.3 总线频率

搜索定位：`BOARD_I2C_FREQUENCY_HZ`

```c
#define BOARD_I2C_FREQUENCY_HZ 400000
#define BOARD_LCD_FREQUENCY_HZ 40000000
```

名称后缀 `_HZ` 明确单位，避免把 `400` 误认为400Hz或400kHz。

I2C 的400kHz用于扫描器临时设备和 MPU6050 正式设备。LCD 的40MHz用于 SPI 像素传输。两者不是同一条总线，也不共享引脚。

### 32.4 轴向映射与安装偏差

搜索定位：`BOARD_LEVEL_LONGITUDINAL_ACCEL`

```c
#define BOARD_LEVEL_LONGITUDINAL_ACCEL(sample) ((sample).accel_g_y)
#define BOARD_LEVEL_ROTATION_GYRO(sample)       ((sample).gyro_dps_z)
#define BOARD_LEVEL_GYRO_SIGN                   1.0f
#define BOARD_LEVEL_INSTALLATION_OFFSET_DEG     0.0f
```

这些不是芯片寄存器，而是“传感器坐标系怎样安装到外壳中”的板级参数：

- 长轴加速度决定静止重力角使用哪一轴；
- 旋转陀螺仪决定短期积分使用哪一轴；
- 符号用于让动态预测方向与静止重力角方向一致；
- 安装偏差由 `app_main.c` 在融合完成后扣除。

轴选错时数值仍可能平滑变化，所以必须用多个姿态实测，不能只看水平位置是否接近0°。

## 33. 公开接口中的“句柄、状态和样本”

本项目反复出现三类数据：

### 33.1 句柄 handle

例如：

```c
i2c_master_bus_handle_t
i2c_master_dev_handle_t
esp_lcd_panel_handle_t
```

句柄是不透明引用。应用知道如何保存和传递它，却不需要知道 IDF 内部结构。

### 33.2 状态 state

例如：

```c
level_estimator_t level;
```

状态必须跨多帧保留。互补滤波下一帧需要上一帧角度，所以不能每次调用都创建并立即丢弃。

### 33.3 样本 sample

例如：

```c
mpu6050_sample_t sample;
```

样本描述某一时刻的数据，主循环每次迭代都会重新创建。它从驱动流向算法，生命周期只覆盖当前循环。

这三者的所有权不同：

| 对象 | 谁创建 | 保存多久 |
| --- | --- | --- |
| I2C总线句柄 | `board_i2c_init` | 程序整个运行期 |
| MPU6050设备句柄 | `mpu6050_init` | 程序整个运行期 |
| 滤波状态 | `app_main` | 程序整个运行期 |
| 单帧样本 | 100Hz循环 | 一次循环 |
| UI状态快照 | UI任务栈 | 一次屏幕帧 |

## 34. `board_i2c.h/.c`：为什么先建“总线”，再建设备

接口文件：[board_i2c.h](../main/board_i2c.h)

实现文件：[board_i2c.c](../main/board_i2c.c)

### 34.1 公开接口为什么只有两个函数

搜索定位：`esp_err_t board_i2c_init(void)`

```c
esp_err_t board_i2c_init(void);
i2c_master_bus_handle_t board_i2c_get_bus(void);
```

应用层只需要做两件事：初始化，以及取得句柄。它不应该直接修改 `s_i2c_bus`，所以这个变量只定义在 `.c`：

```c
static i2c_master_bus_handle_t s_i2c_bus;
```

文件作用域 `static` 让链接器不会把它暴露给其他模块。这叫信息隐藏。

### 34.2 为什么初始化可以重复调用

搜索定位：`if (s_i2c_bus != NULL)`

```c
if (s_i2c_bus != NULL) {
    return ESP_OK;
}
```

第一次成功后句柄不再是 `NULL`。后续误调用不会重新初始化外设。这种“重复调用效果与调用一次相同”的接口称为幂等接口。

如果没有这个判断，第二次 `i2c_new_master_bus()` 可能因为端口已占用而失败，也可能留下难以理解的资源状态。

### 34.3 `i2c_master_bus_config_t` 每个字段做什么

搜索定位：`const i2c_master_bus_config_t bus_config`

```c
const i2c_master_bus_config_t bus_config = {
    .i2c_port = I2C_NUM_0,
    .sda_io_num = BOARD_I2C_PIN_SDA,
    .scl_io_num = BOARD_I2C_PIN_SCL,
    .clk_source = I2C_CLK_SRC_DEFAULT,
    .glitch_ignore_cnt = 7,
    .flags.enable_internal_pullup = true,
};
```

- `i2c_port`：选择 ESP32-C3 的硬件 I2C 控制器。
- `sda_io_num/scl_io_num`：来自 `board_config.h`，不是在驱动里写死。
- `clk_source`：让 IDF 选择适合的外设时钟源。
- `glitch_ignore_cnt`：过滤非常短的毛刺，降低接线噪声造成误触发的概率。
- `enable_internal_pullup`：启用芯片内部弱上拉，提高面包板调试容错性。

I2C 是开漏总线，必须有上拉电阻。内部上拉通常较弱，正式硬件仍应根据总线电容设计外部上拉，不能把内部上拉当成所有场景的最终方案。

### 34.4 句柄如何传到下一层

调用链：

```text
app_main
  -> board_i2c_init()
  -> board_i2c_get_bus()
      -> i2c_scan_and_identify(bus)
      -> mpu6050_init(..., bus, 0x68)
```

`board_i2c_get_bus()` 没有复制总线，只是返回同一个句柄。扫描器和正式驱动因此共享同一套 SDA/SCL 和硬件控制器。

## 35. `i2c_scanner.h/.c`：把“能应答”升级为“型号正确”

接口文件：[i2c_scanner.h](../main/i2c_scanner.h)

实现文件：[i2c_scanner.c](../main/i2c_scanner.c)

### 35.1 为什么扫描范围是0x08到0x77

搜索定位：`I2C_SCAN_FIRST_ADDRESS`

I2C 使用七位地址，可表达0x00到0x7F。但两端部分地址用于广播、保留或特殊用途。普通传感器扫描通常只探测0x08到0x77。

注意：代码使用的是七位地址 `0x68`。有些资料把读写位也算进去，写成 `0xD0/0xD1`。ESP-IDF 新版驱动要求七位地址，不要把0xD0直接填进 `device_address`。

### 35.2 扫描循环怎样判断错误

搜索定位：`i2c_master_probe`

```c
esp_err_t err = i2c_master_probe(bus_handle, address, 100);
if (err == ESP_OK) {
    // 地址应答
} else if (err == ESP_ERR_TIMEOUT) {
    // 总线级异常
} else if (err != ESP_ERR_NOT_FOUND) {
    // 其他异常
}
```

三个结果含义不同：

- `ESP_OK`：设备 ACK 了这个地址。
- `ESP_ERR_NOT_FOUND`：这个地址没有设备，扫描中属于正常现象。
- `ESP_ERR_TIMEOUT`：总线长时间无法完成，可能 SDA/SCL 被拉死，应该中止扫描。

如果把所有非 `ESP_OK` 都打印成错误，扫描一条只有一个设备的总线会输出上百条“错误”，反而淹没真正问题。

### 35.3 `found_addresses[128]` 为什么比立即识别更清楚

扫描阶段只记录：

```c
bool found_addresses[128] = {false};
found_addresses[address] = true;
```

扫描结束后再判断目标地址。这样日志先完整列出总线状态，再执行型号识别。未来增加另一个I2C器件时，也能复用扫描结果，而不用在循环里塞入大量设备特例。

### 35.4 临时设备句柄为什么要删除

搜索定位：`read_registers`

`i2c_master_transmit_receive()` 需要设备句柄，但扫描器只有总线与地址。因此它临时执行：

```text
i2c_master_bus_add_device
  -> transmit_receive
  -> i2c_master_bus_rm_device
```

如果读寄存器后不移除，稍后 `mpu6050_init()` 再注册同一地址会留下重复设备对象，也造成资源泄漏。

代码保存两个错误：

```c
esp_err_t remove_err = i2c_master_bus_rm_device(device_handle);
return err != ESP_OK ? err : remove_err;
```

优先返回真正的读错误；只有读取成功时，才返回删除句柄的错误。这叫保留首要失败原因。

### 35.5 为什么扫描成功还要读 `WHO_AM_I`

搜索定位：`identify_mpu6050`

地址0x68也可能被其他器件使用。读取寄存器0x75并得到0x68，才能更有把握地确认 MPU6050。

`identify_mpu6050()` 返回 `bool`，最终函数只有在身份确认成功时返回 `ESP_OK`：

```c
return mpu6050_confirmed ? ESP_OK : ESP_ERR_NOT_FOUND;
```

这能阻止程序在“总线上有别的设备、但没有 MPU6050”的情况下继续运行。

### 35.6 为什么正式驱动仍要再检查一次身份

扫描器属于应用自检；`mpu6050.c` 是可复用驱动。一个健壮驱动不能假定调用者一定先运行过扫描器，所以 `mpu6050_init()` 仍独立读取 `WHO_AM_I`。

两次检查看似重复，实际上让两个模块都能独立履行职责。

## 36. `mpu6050.h`：驱动向外提供什么

文件：[mpu6050.h](../main/mpu6050.h)

### 36.1 `mpu6050_handle_t` 是长期设备状态

搜索定位：`typedef struct` 后的 `device_handle`

```c
typedef struct {
    i2c_master_dev_handle_t device_handle;
    uint8_t address;
    float gyro_bias_dps_x;
    float gyro_bias_dps_y;
    float gyro_bias_dps_z;
} mpu6050_handle_t;
```

为什么零偏放在设备句柄里，而不是全局变量？

- 每个传感器实例可以拥有自己的校准值。
- 测试时可以创建多个独立实例。
- 读取函数只需接收 `sensor`，就能找到通信句柄和补偿参数。

`app_main.c` 使用：

```c
mpu6050_handle_t mpu6050 = {0};
```

`{0}` 会把句柄设为 `NULL`、地址和偏置设为0，为初始化函数的状态检查提供可靠起点。

### 36.2 `mpu6050_sample_t` 为什么同时保留 raw 和物理量

搜索定位：`accel_raw_x`

raw 字段适合：

- 对照数据手册。
- 排查饱和、字节序或通信问题。
- 将来做高精度校准。

换算后的字段适合算法和业务：

```c
sample.accel_g_x
sample.gyro_dps_y
sample.temperature_c
```

如果算法直接处理寄存器 raw 值，量程改变时所有算法都要跟着修改。让驱动输出物理单位可以隔离这种变化。

### 36.3 公开函数的职责边界

```text
mpu6050_init          注册设备、身份检查、写配置寄存器
mpu6050_read_sample   读取一帧并换算单位
mpu6050_calibrate_gyro 静止采样、计算零偏、保存到handle
```

没有 `is_level()`，因为判断水平属于产品算法，不属于传感器通信驱动。

## 37. `mpu6050.c`：从 I2C 字节到物理量

文件：[mpu6050.c](../main/mpu6050.c)

### 37.1 寄存器宏分为“地址”和“写入值”

搜索定位：`MPU6050_REG_SMPLRT_DIV`

```c
#define MPU6050_REG_SMPLRT_DIV   0x19
#define MPU6050_REG_PWR_MGMT_1   0x6B

#define MPU6050_DLPF_44HZ        0x03
#define MPU6050_SAMPLE_DIV_100HZ 0x09
```

前一组回答“写哪里”，后一组回答“写什么”。使用不同名字能减少把寄存器地址误当配置值的风险。

### 37.2 `write_register()` 为什么发送两个字节

搜索定位：`const uint8_t write_data[]`

```c
const uint8_t write_data[] = {register_address, value};
i2c_master_transmit(sensor->device_handle, write_data, sizeof(write_data), 100);
```

MPU6050 的寄存器写事务是：从机地址之后，先发送目标寄存器，再发送数据值。

`sizeof(write_data)` 比直接写 `2` 更安全。如果以后数组结构变化，长度会自动同步。

### 37.3 `read_registers()` 为什么是 transmit_receive

搜索定位：`i2c_master_transmit_receive`

读取寄存器不是直接开始读。主机先告诉芯片“从哪个寄存器开始”，再读取返回字节：

```text
START + 地址写 + 寄存器地址 + REPEATED START + 地址读 + 数据 + STOP
```

`i2c_master_transmit_receive()` 把它作为一次组合事务完成，中间不会被其他设备事务插入。

### 37.4 `configure_sensor()` 的顺序为什么重要

搜索定位：`MPU6050_REG_PWR_MGMT_1`

顺序是：

1. 写 `PWR_MGMT_1` 唤醒芯片并选择PLL时钟。
2. 等待100ms让内部时钟和模拟传感器稳定。
3. 设置DLPF。
4. 设置采样分频。
5. 设置陀螺仪量程。
6. 设置加速度计量程。

刚唤醒就立即读取数据可能得到不稳定值，因此这里允许一次启动期延时。它和100Hz运行循环中的阻塞延时性质不同：启动时只发生一次，不会持续破坏采样周期。

### 37.5 100Hz 是怎样配置出来的

在启用 DLPF 后，MPU6050 内部陀螺输出率为1kHz。采样分频公式是：

```text
Sample Rate = 1000Hz / (1 + SMPLRT_DIV)
```

写入9后：

```text
1000 / (1+9) = 100Hz
```

这与 `app_main.c` 的10ms读取周期一致。芯片更新100次，程序也大约读取100次。

### 37.6 `mpu6050_init()` 的状态检查

搜索定位：`ESP_ERR_INVALID_STATE`

```c
if (sensor == NULL || bus_handle == NULL) {
    return ESP_ERR_INVALID_ARG;
}
if (sensor->device_handle != NULL) {
    return ESP_ERR_INVALID_STATE;
}
```

第一种是参数根本无效；第二种是对象已经初始化过。区分错误类型有助于调用者判断是传参错误还是生命周期错误。

### 37.7 为什么初始化失败使用统一清理出口

搜索定位：`init_failed:`

初始化中已经注册了 I2C 设备。如果后面的身份检查或寄存器配置失败，必须移除设备并清空结构体。

多个失败点都 `goto init_failed`，可以避免复制同一套清理代码。这里的 `goto` 用于单函数内统一资源释放，是嵌入式和系统C中常见、可控的用法。

### 37.8 14字节怎样映射到字段

搜索定位：`raw_data[14]`

```text
下标0..1   Accel X
下标2..3   Accel Y
下标4..5   Accel Z
下标6..7   Temperature
下标8..9   Gyro X
下标10..11 Gyro Y
下标12..13 Gyro Z
```

`read_be_i16()` 把高字节和低字节合成有符号16位整数。强制转换到 `uint16_t` 后移位，可避免有符号移位带来的实现差异；最后再转换成 `int16_t` 恢复正负值。

### 37.9 为什么换算时减去零偏

搜索定位：`gyro_dps_x =`

```c
sample->gyro_dps_x = sample->gyro_raw_x / 131.0f
                         - sensor->gyro_bias_dps_x;
```

驱动对外提供的 `gyro_dps_x` 已经是校正值。算法层不需要知道零偏从哪里来，也不会忘记补偿某个轴。

### 37.10 Welford 在线方差为什么适合单片机

搜索定位：`running_variance_t`

普通做法可能保存300个样本，然后二次遍历计算均值和方差。Welford 算法每来一个值就更新均值与离差平方和，只需常量内存。

三个轴各保存两个 `float`，而不是缓存 `300 × 3 × 4 = 3600` 字节。

### 37.11 标准差检查如何保护校准

平均值只能告诉我们偏置，不能告诉我们校准期间是否被移动。若移动方向前后抵消，平均值甚至可能看似正常。

标准差反映样本波动。任一轴超过 `0.8°/s` 时返回 `ESP_ERR_INVALID_STATE`，`app_main` 随即停止进入运行循环，避免使用错误零偏。

## 38. `level_estimator.h/.c`：驱动与产品算法的分界

接口文件：[level_estimator.h](../main/level_estimator.h)

实现文件：[level_estimator.c](../main/level_estimator.c)

### 38.1 为什么头文件需要包含 `mpu6050.h`

公开函数签名中出现：

```c
const mpu6050_sample_t *sample
```

编译器必须知道 `mpu6050_sample_t` 是什么，因此 `level_estimator.h` 直接包含 `mpu6050.h`。

相反，如果某个类型只在 `.c` 内部使用，就应只在 `.c` 中包含对应头文件，减少公开依赖。

### 38.2 `level_estimator_t` 为什么只有三个字段

```c
bool initialized;
float longitudinal_angle_deg;
float accel_norm_g;
```

互补滤波只需上一帧角度和是否已经初始化。`accel_norm_g` 保存本帧重力观测可信度，也会输出到低频诊断日志。

### 38.3 `reset()` 为什么接受 NULL 并安全返回

搜索定位：`level_estimator_reset`

```c
if (estimator == NULL) {
    return;
}
```

reset 没有返回错误码，因此选择对 NULL 安全返回。update 需要告诉调用者参数无效，所以返回 `ESP_ERR_INVALID_ARG`。接口设计应根据调用场景选择，而不是所有函数机械套同一种形式。

### 38.4 为什么检查 `delta_time_s`

搜索定位：`MAX_VALID_DELTA_TIME_S`

```c
delta_time_s <= 0.0f || delta_time_s > 0.10f
```

陀螺积分直接乘时间。负数、零或异常大的间隔都会产生错误预测。大于100ms表示100Hz循环已经严重延误，与其产生大跳变，不如拒绝这一帧并打印诊断信息。

### 38.5 加速度角公式逐项解释

```c
float accel_longitudinal_g = BOARD_LEVEL_LONGITUDINAL_ACCEL((*sample));
float accel_transverse_g = sqrtf(estimator->accel_norm_g * estimator->accel_norm_g -
                                 accel_longitudinal_g * accel_longitudinal_g);
float angle = atan2f(-accel_longitudinal_g, accel_transverse_g) * RAD_TO_DEG;
```

当尺身长轴水平时，重力在长轴上的分量约0，角度约0°。

当尺身一端抬高，重力在长轴产生分量，`atan2` 输出带符号角度。

当尺身垂直时，横向合分量接近0，而长轴分量约为1g，结果接近±90°。

### 38.6 为什么计算三轴模长

```text
|A| = sqrt(Ax² + Ay² + Az²)
```

静止或匀速运动时，传感器主要测到1g重力。快速推动、撞击或下落时，模长会偏离1g。这时 `atan2` 看到的不再是纯重力方向。

### 38.7 第一帧为什么直接采用加速度角

没有上一帧角度时，陀螺积分无起点。第一帧直接用重力角建立绝对参考：

```c
if (!estimator->initialized) {
    estimator->longitudinal_angle_deg = accel_longitudinal_deg;
    estimator->initialized = true;
    return ESP_OK;
}
```

这也是本项目不会把开机斜面当0°的原因。

### 38.8 互补滤波中的每个量来自哪里

```text
上一帧融合角：estimator->longitudinal_angle_deg
实物旋转轴角速度：BOARD_LEVEL_ROTATION_GYRO((*sample))
真实帧间隔：app_main通过esp_timer计算
重力角：本函数根据Ax/Ay/Az计算
时间常数：COMPLEMENTARY_FILTER_TAU_S
```

融合结果写回 `estimator`，下一帧继续使用，并由 `app_main` 发布给屏幕任务。

## 39. `app_main.c`：怎样把前面所有模块串起来

文件：[app_main.c](../main/app_main.c)

这是理解整个项目最关键的文件。其他模块提供能力，`app_main` 决定调用顺序和数据去向。

### 39.1 include 列表就是应用依赖清单

搜索定位：`#include "board_config.h"`

标准库和IDF头文件在前，项目头文件在后：

```c
#include "board_config.h"
#include "board_i2c.h"
#include "i2c_scanner.h"
#include "level_estimator.h"
#include "level_ui.h"
#include "mpu6050.h"
#include "st7789_display.h"
```

每一个 include 都对应后面实际使用的宏、类型或函数。删除某个 include 后，如果它的声明没有被其他头文件间接带入，编译器会报告未知类型或隐式函数声明。

不要依赖“碰巧被另一个头文件间接包含”。谁直接使用某个接口，谁就应该直接包含对应头文件。

### 39.2 为什么屏幕和UI最先初始化

屏幕先启动后，I2C扫描、MPU6050识别、倒计时、校准和故障都能获得可见反馈。
如果先完成所有传感器操作再开屏，接线错误时用户只能依赖串口，很难判断程序停在哪一步。

### 39.3 为什么先扫描，再初始化驱动

扫描给人看的诊断日志更完整：会列出所有应答地址，并明确 WHO_AM_I。正式驱动初始化则为程序创建长期句柄并写寄存器。

流程虽然对身份检查有一次重复，但换来了更清楚的错误位置：

```text
扫描失败：优先检查接线、地址、芯片型号
驱动配置失败：优先检查寄存器通信或供电稳定性
```

### 39.4 为什么先启动UI，再做3秒校准

屏幕任务先启动后，界面会依次显示 `I2C`、`MPU`、`HOLD:3`～`HOLD:1` 和 `CAL`，用户可以直接看到当前启动阶段。校准期间如果移动，会显示 `MOVE` 并自动重试。

`level_ui_state_t.ready` 初始为 `false`。只有第一次成功融合后，`level_ui_update()` 才把它设为 `true`。

### 39.5 300个样本和10ms间隔意味着什么

```c
mpu6050_calibrate_gyro(&mpu6050, 300, 10);
```

采样阶段约持续：

```text
300 × 10ms = 3000ms = 3秒
```

前面还有3秒倒计时，因此开机后约6秒进入正常测量。倒计时让用户准备，后3秒才真正参与校准统计。

### 39.6 真实时间与RTOS节拍分别负责什么

```c
int64_t previous_sample_time_us = esp_timer_get_time();
TickType_t previous_wake_time = xTaskGetTickCount();
```

- `esp_timer_get_time()`：计算本次积分的真实秒数。
- `xTaskGetTickCount()` + `vTaskDelayUntil()`：安排下次任务何时醒来。

一个负责测量时间，一个负责调度时间。即使调度有轻微抖动，算法仍使用真实 `dt`。

### 39.7 100Hz循环的完整数据路径

搜索定位：`while (true)`

```text
mpu6050_read_sample
  -> sample中得到g、dps、温度
level_estimator_update
  -> level中得到融合角和|A|
减去安装偏差
  -> angle_deg
level_ui_update
  -> 发布给显示任务
每50帧ESP_LOGI
vTaskDelayUntil到下一个10ms周期
```

### 39.8 为什么安装偏差在算法之后扣除

`level_estimator` 计算的是配置中“尺身长轴”相对重力的角度。安装偏差属于“传感器轴与外壳测量面之间的机械关系”，不是IMU本身滤波的一部分。

在 `app_main` 中扣除，能够让算法保持通用，也方便未来把偏差改成 NVS 运行时参数。

### 39.9 为什么UI只接收最终角度

调用：

```c
level_ui_update(angle_deg);
```

最小UI只负责呈现最终角度，不需要知道加速度模长、原始轴、温度或滤波状态。
这个窄接口让UI无法依赖MPU6050内部结构；以后更换传感器时，显示模块不必修改。

### 39.10 错误如何向输出传播

运行期读取失败时，当前教学版保留最后一次成功画面并打印串口错误。错误限频、
退避重试和重新初始化I2C被列在 `教学任务.md` 的 T06/T07，适合读者理解基础链路后继续完成。

### 39.11 为什么 `app_main()` 不返回

本项目把 main_task 直接用作传感器任务，所以 `while(true)` 持续运行。早期初始化失败时 `return`，ESP-IDF 会记录 `Returned from app_main()`，但系统本身仍存在。

另一种架构是 app_main 创建所有任务后返回。本项目保留 main_task 可少创建一个任务，更适合当前规模。

## 40. 扩展阅读：怎样设计不阻塞主循环的提示音

开源教学版没有包含蜂鸣器源码，本章保留为状态机设计练习，不是当前目录的逐文件
说明。学习者可以在掌握100Hz采样后自行创建 `level_buzzer.h/.c`，并用本章给出的
接口和状态划分完成扩展。GPIO5在当前工程中保持未使用。

### 40.1 为什么公开接口是 init、update、silence

```text
level_buzzer_init     建立确定GPIO状态
level_buzzer_update   根据最新角度推进状态机
level_buzzer_silence  错误发生时立即关闭
```

如果按此练习实现，应用不需要知道当前处于响相位还是停相位。`buzzer_state_t` 和所有模块私有变量都应留在 `.c` 中。

### 40.2 低电平触发为什么容易写反

建议内部函数：`set_buzzer_on`

```c
gpio_set_level(BOARD_BUZZER_PIN, on ? 0 : 1);
```

这里的 `on=true` 输出0，因为模块低电平响。封装这个反相关系后，其他代码只表达“开/关”，不会到处出现难懂的0和1。

若将来更换高电平触发模块，只需修改这一处。

### 40.3 初始化为什么先写高，再配置输出

建议初始化顺序：先写静音电平，再切换为输出模式。

GPIO 从复位态切到输出态的瞬间，如果锁存值默认是0，低电平蜂鸣器可能短促误响。先准备高电平锁存值，再配置为输出，可尽量减小毛刺。

`gpio_config_t` 中：

- `pin_bit_mask` 使用64位位图选择GPIO5。
- `mode=GPIO_MODE_OUTPUT` 设置推挽输出。
- 不需要内部上拉/下拉，因为引脚会被主动驱动。
- 不使用GPIO中断。

### 40.4 为什么要计算“最近目标距离”

水平尺不仅测0°水平，也测±90°垂直。

```text
distance_to_level = |angle|
distance_to_plumb = 90 - |angle|
target_distance   = min(两者)
```

这样同一套声音逻辑同时服务水平和垂直，不需要复制两个状态机。

### 40.5 分段节奏映射

建议内部函数：`approach_interval_ms`

```text
10° -> 约750ms一周期
5°  -> 约450ms一周期
0.5°附近 -> 约90ms一周期
```

为什么不用简单的 `interval = angle × 常数`？近目标区域需要更明显的变化，而远处不应过于频繁。分成10°到5°、5°到0.5°两段，可以分别调整交互手感。

### 40.6 状态枚举逐项解释

建议使用私有状态枚举：

| 状态 | GPIO | 下一步 |
| --- | --- | --- |
| `SILENT` | 关 | 进入10°范围后开始滴声 |
| `APPROACH_ON` | 开 | 65ms后关闭 |
| `APPROACH_OFF` | 关 | 间隔到期后再次开启 |
| `COMPLETE` | 开 | 350ms后进入保持 |
| `TARGET_HOLD` | 关 | 离开0.7°后重新布防 |

`s_deadline_ms` 表示当前相位何时结束，而不是当前相位持续了多久。使用绝对截止时间，可以让每次 update 只做比较。

### 40.7 为什么 `update()` 内没有 delay

假设蜂鸣器为了响65ms直接调用 `vTaskDelay(65ms)`，传感器循环也会停65ms。100Hz采样将丢失约6帧，陀螺积分时间变大，界面和声音反过来影响测量。

建议写法：

```c
if (now_ms < s_deadline_ms) {
    return;
}
```

每10ms检查一次，未到时间立即返回。CPU可继续读取传感器。

### 40.8 为什么要检查0.70g到1.30g

快速挥动尺子时，当前角度可能受到运动加速度干扰。此时加速度模长偏离1g，声音模块选择静音。

屏幕数字短暂变化尚可被用户观察和判断，但“完成音”具有更强确定性，不应基于明显不可信的数据触发。

### 40.9 迟滞和锁存怎样防止重复完成音

进入阈值：

```text
distance <= 0.5°
```

重新布防阈值：

```text
distance >= 0.7°
```

在0.5°到0.7°之间，`s_target_latched` 仍保持true。读数即使因噪声从0.49跳到0.55，也不会立刻重新触发完成音。

这是一种施密特触发器式思路，在按键、温控、充电阈值等场景同样常见。

## 41. `st7789_display.h`：屏幕底层向UI承诺什么

文件：[st7789_display.h](../main/st7789_display.h)

### 41.1 `st7789_display_t` 保存哪些资源

搜索定位：`typedef struct`

```c
esp_lcd_panel_io_handle_t io_handle;
esp_lcd_panel_handle_t panel_handle;
SemaphoreHandle_t transfer_done;
uint16_t *strip_buffers[2];
```

- `io_handle`：SPI命令/数据传输层。
- `panel_handle`：ST7789控制器层。
- `transfer_done`：DMA完成事件计数。
- `strip_buffers`：CPU绘图和DMA读取共用的像素内存。

这些资源必须共同存在，因此放进一个显示对象。`app_main` 创建该对象，初始化后把指针交给UI任务，生命周期覆盖整个运行期。

### 41.2 为什么渲染器是函数指针

搜索定位：`st7789_strip_renderer_t`

```c
typedef void (*st7789_strip_renderer_t)(
    uint16_t *pixels,
    int y_start,
    int line_count,
    void *user_context);
```

底层驱动不知道界面内容，只知道需要一段像素。它通过回调问上层：“请帮我画从 y_start 开始的 line_count 行。”

这叫依赖反转：不是底层包含 `level_ui.c`，而是上层把函数交给底层调用。

`void *user_context` 让回调携带任意状态。这里传入 `level_ui_state_t` 快照；其他项目也可以传入菜单、图片或游戏状态。

### 41.3 为什么颜色转换也属于屏幕层

`st7789_display_rgb565()` 处理屏幕要求的 RGB565 与字节序。UI只提供易懂的8位红绿蓝，不需要重复理解总线字节序。

## 42. `st7789_display.c`：SPI、esp_lcd、DMA和信号量完整链路

文件：[st7789_display.c](../main/st7789_display.c)

### 42.1 为什么使用 `SPI2_HOST`

搜索定位：`LCD_SPI_HOST`

ESP32-C3 的 SPI0/1 与内部Flash关系紧密，普通用户外设使用 `SPI2_HOST`。使用官方枚举比写数字端口更清楚。

### 42.2 DMA缓冲为什么必须特殊分配

搜索定位：`heap_caps_malloc`

```c
heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
```

普通 `malloc` 只保证CPU能访问，不保证内存区域满足DMA要求。`MALLOC_CAP_DMA` 请求可被外设DMA访问的内存，`MALLOC_CAP_INTERNAL` 要求位于片内RAM。

每块大小：

```text
320像素 × 20行 × 2字节 = 12800字节
```

为什么不是一块？两块才能让“DMA发上一条”和“CPU画下一条”重叠。

### 42.3 计数信号量初值为什么是0

```c
xSemaphoreCreateCounting(2, 0);
```

最大计数2，对应最多两笔完成事件。初始没有任何传输完成，所以初值0。

每次DMA完成，回调 give 一次；渲染器需要复用缓冲时 take 一次。

### 42.4 SPI总线配置与屏幕设备配置为什么分开

搜索定位：`spi_bus_config_t` 和 `esp_lcd_panel_io_spi_config_t`

总线配置描述共享电气线路：

```text
SCLK、MOSI、MISO、最大传输长度、DMA
```

IO设备配置描述某个屏幕：

```text
CS、DC、SPI模式、像素时钟、事务队列、完成回调
```

如果一条SPI总线上有多个设备，它们共享 SCLK/MOSI，却可以拥有各自CS和时钟限制。分层配置正是为了这种扩展。

### 42.5 为什么 MISO 是 `GPIO_NUM_NC`

当前屏幕只需要主控写入命令和像素，不读取屏幕数据，因此没有连接 MISO。明确设为 `GPIO_NUM_NC` 能告诉驱动不要占用输入引脚。

### 42.6 `max_transfer_sz` 为什么等于一条缓冲大小

SPI驱动初始化时需要知道最大单笔DMA长度，以准备描述符等资源。每次发送最多20行，所以无需按完整153600字节配置。

### 42.7 `trans_queue_depth=2` 与双缓冲的对应关系

事务队列最多保留两笔未完成传输，正好对应两块缓冲。若队列深度大于缓冲数量，可能在没有空闲像素内存时继续排队；若小于2，就无法发挥双缓冲并行效果。

### 42.8 DMA完成回调为什么不能用普通信号量API

搜索定位：`on_color_transfer_done`

回调在中断上下文运行：

```c
xSemaphoreGiveFromISR(display->transfer_done,
                      &high_priority_task_woken);
```

中断上下文没有普通任务那样的阻塞环境，必须调用名字带 `FromISR` 的 FreeRTOS API。

函数返回 `high_priority_task_woken == pdTRUE`，告诉底层中断退出时是否需要立即切换到被唤醒的更高优先级任务。

未使用的 `panel_io` 和 `event_data` 被写成：

```c
(void)panel_io;
(void)event_data;
```

这是明确表示“参数由回调签名要求，但本实现有意不用”，可消除编译器警告。

### 42.9 esp_lcd 的三层对象

初始化顺序：

```text
spi_bus_initialize
  -> 物理SPI总线
esp_lcd_new_panel_io_spi
  -> 屏幕SPI IO层
esp_lcd_new_panel_st7789
  -> ST7789面板控制器层
```

然后执行：

```text
panel_reset
panel_init
invert_color
swap_xy
mirror
display_on
```

`swap_xy` 与 `mirror` 是当前横屏方向和FPC安装方向的实机配置。换另一块同型号模块仍可能需要调整。

### 42.10 `st7789_display_render()` 的流水线逐轮示例

假设条编号为0、1、2、3：

```text
画条0到A -> 提交DMA(A)             在途=1
画条1到B -> 提交DMA(B)             在途=2
等待一个完成 -> 复用对应缓冲
画条2到A -> 提交DMA(A)             在途仍约=2
等待一个完成
画条3到B -> 提交DMA(B)
...
最后等待所有在途事务完成
```

代码用：

```c
buffer_index = strip_index % 2;
```

让偶数条使用A、奇数条使用B。

### 42.11 每帧为什么先清空旧完成事件

搜索定位：`while (xSemaphoreTake`

理想情况下上一帧结束后信号量应回到0。防御性清空能避免异常路径留下的旧计数被误认为本帧DMA已完成，从而过早覆盖仍在使用的缓冲。

### 42.12 为什么最后还要收尾等待

提交最后一条只表示事务进队列，不表示像素已经到屏幕。如果函数立即返回，调用者可能修改状态甚至重用资源。

因此 `while (in_flight_transfers > 0)` 等到所有DMA完成，才返回 `ESP_OK`。

### 42.13 RGB565 字节交换逐步说明

RGB888 `(R,G,B)` 压缩为：

```text
RRRRRGGG GGGBBBBB
```

代码保留R高5位、G高6位、B高5位。随后：

```c
(color << 8) | (color >> 8)
```

交换高低字节，因为 ESP32-C3 内存中 `uint16_t` 按小端排列，而 SPI LCD 像素流需要高字节在前。

## 43. `level_ui.h`：传感器任务和显示任务之间的边界

文件：[level_ui.h](../main/level_ui.h)

公开函数只有三个：

```text
level_ui_start  创建显示任务
level_ui_show_startup_status  发布启动或故障短文字
level_ui_update 发布最新角度快照
```

应用没有 `draw_circle()`、`draw_text()` 等接口，因为这些都是UI内部实现。外部只应告诉UI“现在角度是多少”，而不是命令它逐个画图元。

这种接口风格让未来替换整个界面时，`app_main` 基本不用改。

## 44. `level_ui.c`：从一个像素到最小圆形界面

文件：[level_ui.c](../main/level_ui.c)

这个文件集中演示基础光栅绘图和任务间快照。按下面五层理解：

```text
共享状态
  -> 分条像素出口
  -> 圆形与点阵字体
  -> 当前分条的组合渲染
  -> FreeRTOS刷新任务
```

### 44.1 `level_ui_state_t` 是跨任务共享数据

搜索定位：`typedef struct` 后的 `bool ready`

字段来源：

| 字段 | 谁写入 | 谁读取 |
| --- | --- | --- |
| `ready` | `level_ui_update` | 渲染器决定显示角度还是启动状态 |
| `startup_status` | `level_ui_show_startup_status` | 启动、校准和故障阶段文字 |
| `angle_deg` | `app_main`传入 | 格式化为圆内带符号角度 |

状态故意只有三个字段。UI不需要原始样本、温度和滤波内部量，接口越窄，越容易替换传感器或界面。

### 44.2 `strip_canvas_t` 如何把小缓冲伪装成整屏

```c
uint16_t *pixels;
int y_start;
int line_count;
```

例如当前条是 `y_start=40`、`line_count=20`，缓冲只代表整屏 y=40到59。逻辑图元仍可尝试画 y=0到239，`set_pixel()` 会只保存属于本条的像素。

### 44.3 为什么所有图元必须经过 `set_pixel()`

搜索定位：`static void set_pixel`

它统一负责：

1. 整屏越界检查。
2. 当前分条裁剪。
3. 整屏坐标到缓冲局部下标换算。

如果某个新图元直接写 `canvas->pixels[y*width+x]`，它会绕过分条偏移规则，很容易越界。

### 44.4 `fill_strip()` 为什么每条都先清背景

双DMA缓冲会在帧与帧之间反复复用。如果只覆盖圆和文字所在像素，上一帧遗留的
亮点会继续存在，形成拖影。`fill_strip()` 先把当前条全部写成黑色，再按图层绘制，
保证每帧结果只由当前状态决定。

### 44.5 圆框为什么比较半径平方

搜索定位：`draw_circle_outline`

对候选点计算：

```text
distance² = dx² + dy²
```

当结果小于外半径平方、同时大于内半径平方时着色。比较平方值与比较真实距离
等价，但省去了每个像素的 `sqrt()`。函数的Y循环只遍历当前分条，X循环只遍历
圆的包围盒，这两层裁剪共同减少计算量。

### 44.6 5×7点阵怎样表示一个字符

搜索定位：`get_glyph`

一个字形有5个字节，每个字节表示一列，低7位对应7行。某一位为1表示该点亮起。
数字连续放在二维数组中，可以用 `character-'0'` 直接取得下标；启动状态使用的
少量大写字母和符号通过 `switch` 返回。

未知字符返回空白而不是越界访问。新增启动文案时，必须同时补字形和映射。

### 44.7 `draw_character()` 怎样放大点阵

原始点阵只有5×7像素，直接显示会很小。函数把每个置位点展开为
`scale×scale` 色块，这就是最简单的最近邻放大。字符之间使用1列间距，所以
每个字符的水平步长是 `6×scale`。

### 44.8 `text_width()` 为什么要减掉最后一列间距

N个字符共有N个5列字形，但只需要N-1个字符间隔：

```text
width = (字符数 × 6 - 1) × scale
```

得到准确宽度后，`render_level_strip()` 才能把不同位数的 `+0.0`、`-12.3`、
`+90.0` 都放在屏幕中心。

### 44.9 `render_level_strip()` 为什么接收 `void *user_context`

屏幕底层只知道“需要一条像素”，不知道水平仪状态类型。UI任务把本帧
`level_ui_state_t` 快照地址作为通用指针传入，回调再恢复为只读状态指针。

同一套 `st7789_display_render()` 因此也能服务菜单、图片或小游戏，不需要包含
任何具体UI头文件。这是回调接口常见的依赖反转方式。

### 44.10 为什么颜色先转换再传给图元

`st7789_display_rgb565()` 同时完成RGB888压缩和高低字节交换。渲染器每个分条
只转换黑、青、白三种颜色一次，圆形和文字函数随后直接复用16位结果，避免在
最内层像素循环中重复做颜色计算。

### 44.11 启动文字和角度为什么使用不同放大倍数

启动状态可能是 `HOLD:3` 或 `ERR:MPU`，字符较多，因此使用3倍点阵；角度最长
约为 `+90.0`，使用4倍点阵可以更醒目。两者共用字库、居中和分条裁剪逻辑。

### 44.12 为什么角度格式显式显示正负号

```c
snprintf(text, sizeof(text), "%+.1f", state->angle_deg);
```

`+`格式标志让正角也带符号，便于判断抬高的是尺身哪一端；一位小数避免最小
教学界面频繁跳动过多末位。`snprintf`还会限制输出长度，防止覆盖栈上数组。

### 44.13 度数符号为什么复用圆框函数

度数符号本质上是一个半径4像素、线宽2像素的小圆环。直接复用
`draw_circle_outline()` 能减少重复图元，也让读者看到基础函数可以通过不同参数
组合成更复杂界面。

### 44.14 5×7字体数据怎样读

搜索定位：`static const uint8_t digits`

每个字符5个字节，每字节表示一列，低7位表示7行。以某位为1表示该点亮起。

`draw_character()` 把每个点扩展成 `scale×scale` 的像素方块。字符之间移动 `6×scale`，其中5列是字形，1列是间距。

为什么不用系统字体？微控制器没有桌面操作系统的字体栅格器。内置小点阵字体依赖少、内存可控，也便于演示像素绘制。

### 44.15 `render_level_strip()` 为什么同一帧会执行12次

屏幕240行，每条20行：

```text
240 / 20 = 12条
```

底层每条调用一次回调。所有12次都使用UI任务在本帧开始时复制的同一 `state` 局部变量，所以不会出现上半屏是旧角度、下半屏是新角度。

### 44.16 界面的绘制层级

搜索定位：`fill_strip(&canvas, black)`

```text
黑色条背景
  -> 青色圆形边框
  -> 启动状态或角度文字
  -> 角度右上角的度数圆圈
```

后画的像素覆盖先画的像素。改变调用顺序可能让标记被中心圆盖住，或让文字被背景覆盖。

### 44.17 `ready` 怎样切换启动状态和测量状态

`level_ui_show_startup_status()` 把 `ready` 设为false并复制短文字；第一次成功融合后，
`level_ui_update()` 写入角度并把 `ready` 设为true。渲染器只根据这一位选择内容，
不会把尚未初始化的0°误当成真实测量结果。

### 44.18 为什么共享状态和本帧快照使用同一种结构

锁内可以直接执行 `state = s_ui_state`，编译器完成一次小结构体复制。之后12个
分条都读取局部 `state`，上半屏和下半屏不会来自不同采样时刻。若以后状态变大，
仍应避免在结构中放大图片或动态数组。

### 44.19 为什么 UI 任务先复制状态

搜索定位：`taskENTER_CRITICAL`

`app_main` 可能在UI绘制过程中更新角度。如果渲染器每画一个图元都读全局状态，文字不同分条可能来自不同采样帧。

UI任务在锁内执行一次：

```c
state = s_ui_state;
```

随后所有绘制使用局部快照。锁只持续一次结构体复制时间。

### 44.20 为什么不能把整屏渲染放在临界区

临界区可能暂时禁止调度或中断。整屏绘制和SPI传输耗时远高于几个变量复制，如果放进临界区会影响100Hz采样、系统时钟和DMA回调。

原则是：共享数据先快速复制，复杂工作使用副本完成。

### 44.21 `xTaskCreate()` 参数逐项解释

搜索定位：`xTaskCreate(level_ui_task`

```c
xTaskCreate(
    level_ui_task,      // 任务函数
    "level_ui",        // 调试名称
    3072,               // 栈大小，ESP-IDF中按字节
    display,            // 传给任务的void*参数
    2,                  // 任务优先级
    NULL);              // 不需要保存TaskHandle
```

任务函数通过：

```c
st7789_display_t *display = argument;
```

把 `void*` 恢复成真实类型。

为什么不保存任务句柄？当前没有暂停、删除或通知该任务的需求。若以后需要动态开关屏幕，可增加 `TaskHandle_t`。

### 44.22 `level_ui_update()` 为什么只需要一个参数

```c
void level_ui_update(float longitudinal_angle_deg);
```

角度已经由驱动、滤波和安装偏差三层处理完成。UI只消费最终结果，不重新判断轴向、
不读取温度，也不决定滤波参数。未来增加温度或错误图标时，应显式扩展快照接口，
而不是让UI直接访问MPU6050全局变量。

## 45. 从按下复位到屏幕显示角度：完整启动时序

下面把前面分散在各文件中的步骤合成一条时间线。

```mermaid
sequenceDiagram
    participant ROM as ESP32-C3 ROM/Bootloader
    participant Main as app_main.c
    participant Bus as board_i2c.c
    participant Scan as i2c_scanner.c
    participant MPU as mpu6050.c
    participant LCD as st7789_display.c
    participant UI as level_ui.c
    participant Filter as level_estimator.c

    ROM->>Main: 调用 app_main()
    Main->>LCD: st7789_display_init()
    LCD-->>Main: SPI、面板、双缓冲已就绪
    Main->>UI: level_ui_start(display)
    UI-->>Main: level_ui任务已创建
    Note over UI: 显示I2C
    Main->>Bus: board_i2c_init()
    Bus-->>Main: I2C总线句柄
    Main->>Scan: i2c_scan_and_identify(bus)
    Scan->>MPU: 这里只是访问0x68身份寄存器
    Scan-->>Main: 确认WHO_AM_I=0x68
    Main->>MPU: mpu6050_init(bus, 0x68)
    MPU-->>Main: 正式设备句柄和寄存器配置
    Note over UI: 显示HOLD倒计时和CAL
    Main->>MPU: mpu6050_calibrate_gyro(300, 10ms)
    MPU-->>Main: 保存三轴零偏
    Main->>Filter: level_estimator_reset()
    loop 每10ms
        Main->>MPU: mpu6050_read_sample()
        MPU-->>Main: 一帧物理量
        Main->>Filter: level_estimator_update(sample, dt)
        Filter-->>Main: 融合角度
        Main->>UI: level_ui_update(angle_deg)
    end
```

注意图中扫描器并没有真正调用 `mpu6050.c`；它自己临时读取相同身份寄存器。图中把它们放在同一传感器泳道附近，是为了表达它们访问同一硬件，而不是C函数直接调用关系。

## 46. 正常运行时，三个执行上下文如何配合

这个项目不只有“两个while循环”，还包括DMA中断上下文。

### 46.1 main_task 上下文

来源：ESP-IDF 自动创建。

入口：`app_main()`。

职责：100Hz读取、计算、发布状态和更新声音。

### 46.2 level_ui 任务上下文

来源：`level_ui_start()` 调用 `xTaskCreate()`。

入口：`level_ui_task()`。

职责：约10FPS取得状态快照，调用分条渲染。

### 46.3 SPI DMA完成中断上下文

来源：SPI硬件传输完成。

入口：`on_color_transfer_done()`。

职责：释放一个完成事件，必要时唤醒等待缓冲的UI任务。

三者关系：

```mermaid
sequenceDiagram
    participant Sensor as main_task 100Hz
    participant Shared as s_ui_state+临界区
    participant UI as level_ui任务 10FPS
    participant DMA as SPI DMA中断

    Sensor->>Shared: 写入角度/方向
    Sensor->>Sensor: vTaskDelayUntil 10ms
    UI->>Shared: 锁内复制快照
    UI->>UI: 解锁后绘制条0
    UI->>DMA: 提交条0
    UI->>UI: 绘制条1
    UI->>DMA: 提交条1
    DMA-->>UI: FromISR释放完成信号
    UI->>UI: 复用缓冲继续画
```

这里没有让传感器任务等待屏幕，也没有让DMA中断做复杂绘图。每个上下文只承担适合自己的工作。

## 47. 一帧数据到底复制了几次

以加速度X轴为例：

1. MPU6050寄存器中的两个字节进入 `raw_data[0..1]`。
2. `read_be_i16()` 合成 `sample.accel_raw_x`。
3. 除以16384得到 `sample.accel_g_x`。
4. `level_estimator_update()` 读取它计算重力角。
5. 融合结果写入 `level.longitudinal_angle_deg`。
6. `app_main` 扣除安装偏差得到局部变量 `angle_deg`。
7. `level_ui_update()` 把角度写入共享 `s_ui_state`。
8. UI任务把共享结构复制到栈上局部变量 `state`。
9. 12次分条回调都读取同一个局部 `state`。

这些复制不是浪费：每一步都把数据变成更明确的层级形式，并隔离并发访问。

### 47.1 用一组具体数字走一次互补滤波

假设某一帧换算后：

```text
Ax =  0.0000g
Ay = -0.1736g
Az =  0.9848g
gyro_z = +1.0°/s
上一帧融合角 = 9.90°
dt = 0.010s
```

先算横向合分量：

```text
sqrt(Ax² + Az²) = 0.9848g
```

加速度角约为：

```text
atan2(0.1736, 0.9848) = 10.00°
```

陀螺预测：

```text
9.90 + 1.0 × 0.010 = 9.91°
```

`tau=0.5s` 时：

```text
alpha = 0.5 / (0.5 + 0.01) ≈ 0.9804
```

融合结果：

```text
0.9804 × 9.91 + 0.0196 × 10.00 ≈ 9.912°
```

这一帧只向重力角10°靠近一点。持续多帧后，即使陀螺有微小漂移，结果仍会逐渐回到绝对重力参考。

## 48. 错误码如何逐层传播

### 48.1 I2C总线创建失败

```text
i2c_new_master_bus返回错误
  -> board_i2c_init原样返回
  -> app_main打印“无法启动I2C硬件验证”
  -> app_main返回
```

### 48.2 MPU6050身份不符

```text
WHO_AM_I != 0x68
  -> 扫描器返回ESP_ERR_NOT_FOUND
  -> app_main打印接线/型号提示并返回
```

正式驱动中若再次发现身份不符，则返回 `ESP_ERR_INVALID_RESPONSE`，并在统一清理出口移除设备句柄。

### 48.3 运行时读失败

```text
mpu6050_read_sample返回错误
  -> 串口打印错误
  -> 等待下一个10ms周期继续尝试
```

这里没有让整个程序永久退出，因为偶发通信干扰可能在下一帧恢复。

### 48.4 UI DMA超时

```text
xSemaphoreTake等待超过250ms
  -> st7789_display_render返回ESP_ERR_TIMEOUT
  -> UI任务打印错误
  -> 延时1秒后再次尝试
```

错误策略取决于阶段：初始化关键失败通常停止进入业务；运行期可恢复错误通常记录并重试。

## 49. 文件、关键定位词和关系总索引

下面这张表可以作为源码阅读书签。

| 文件 | 搜索定位词 | 核心问题 | 主要调用者/使用者 |
| --- | --- | --- | --- |
| `CMakeLists.txt` | `project(digital_level_lesson)` | 工程怎样导入ESP-IDF | `idf.py`/CMake |
| `sdkconfig.defaults` | `CONFIG_LOG_DEFAULT_LEVEL_INFO` | 哪些默认配置应提交 | Kconfig构建系统 |
| `.gitignore` | `/build/` | 哪些本地产物不发布 | Git |
| `README.md` | `## 学习入口` | 新读者从哪里开始 | 仓库访问者 |
| `docs/教学任务.md` | `## 任务总表` | 已知缺口和练习在哪里 | 学习者与维护者 |
| `docs/esp-idf-beginner-tutorial.md` | `## 49.` | 概念和源码怎样串联 | 初学者与维护者 |
| `main/CMakeLists.txt` | `idf_component_register` | 哪些C文件参与编译 | ESP-IDF组件系统 |
| `board_config.h` | `BOARD_LCD_PIN_SCLK` | 引脚、频率、轴向在哪里改 | 所有硬件/业务模块 |
| `board_i2c.h` | `board_i2c_init` | 总线模块公开什么 | `app_main.c` |
| `board_i2c.c` | `i2c_new_master_bus` | 怎样创建共享I2C总线 | `app_main.c` |
| `i2c_scanner.h` | `i2c_scan_and_identify` | 自检入口是什么 | `app_main.c` |
| `i2c_scanner.c` | `i2c_master_probe` | 怎样扫描并确认型号 | `app_main.c` |
| `mpu6050.h` | `mpu6050_sample_t` | 驱动输出的数据格式 | 应用与算法 |
| `mpu6050.c` | `raw_data[14]` | 怎样读取、换算、校准 | `app_main.c` |
| `level_estimator.h` | `level_estimator_t` | 滤波器保存哪些状态 | `app_main.c` |
| `level_estimator.c` | `COMPLEMENTARY_FILTER_TAU_S` | 怎样融合重力角和陀螺 | `app_main.c` |
| `st7789_display.h` | `st7789_strip_renderer_t` | UI和屏幕底层怎样解耦 | `level_ui.c` |
| `st7789_display.c` | `heap_caps_malloc` | DMA双缓冲怎样实现 | `level_ui.c` |
| `level_ui.h` | `level_ui_update` | 应用怎样发布UI数据 | `app_main.c` |
| `level_ui.c` | `render_level_strip` | 一条缓冲怎样组成完整UI | UI任务/屏幕驱动 |

### 49.1 公开函数“定义在哪里、谁调用”

| 函数 | 定义文件 | 直接调用位置 | 返回/产生什么 |
| --- | --- | --- | --- |
| `app_main` | `app_main.c` | ESP-IDF的 `main_task` | 启动整个应用 |
| `board_i2c_init` | `board_i2c.c` | `app_main.c` | 创建共享I2C总线 |
| `board_i2c_get_bus` | `board_i2c.c` | `app_main.c` | 返回总线句柄 |
| `i2c_scan_and_identify` | `i2c_scanner.c` | `app_main.c` | 扫描日志和MPU确认结果 |
| `mpu6050_init` | `mpu6050.c` | `app_main.c` | 正式设备句柄与寄存器配置 |
| `mpu6050_read_sample` | `mpu6050.c` | `app_main.c`、校准函数 | 一帧raw与物理量 |
| `mpu6050_calibrate_gyro` | `mpu6050.c` | `app_main.c` | 写入句柄中的三轴零偏 |
| `level_estimator_reset` | `level_estimator.c` | `app_main.c` | 清空融合状态 |
| `level_estimator_update` | `level_estimator.c` | `app_main.c` | 更新融合角与加速度模长 |
| `st7789_display_init` | `st7789_display.c` | `app_main.c` | SPI、面板、DMA和信号量 |
| `st7789_display_render` | `st7789_display.c` | `level_ui_task` | 完成一帧分条刷新 |
| `st7789_display_rgb565` | `st7789_display.c` | `level_ui.c` | 屏幕字节序RGB565 |
| `level_ui_start` | `level_ui.c` | `app_main.c` | 创建显示任务 |
| `level_ui_update` | `level_ui.c` | `app_main.c` | 发布最新UI共享状态 |

### 49.2 内部函数“为什么不放进头文件”

例如：

```text
mpu6050.c::write_register
st7789_display.c::on_color_transfer_done
level_ui.c::draw_circle_outline
```

它们都声明为 `static`，只服务本文件实现。若放进公共头文件：

- 外部模块可能开始依赖内部细节。
- 重构实现时会破坏更多调用者。
- 可见符号变多，命名冲突风险增加。

公开最小必要接口，可以让模块边界长期稳定。

## 50. 文档之间怎样互相引用

文档关系不是随意堆放：

```mermaid
flowchart TD
    Readme["README.md<br/>项目首页"] --> Tutorial["ESP-IDF中文教程<br/>系统学习"]
    Readme --> Source["main源码<br/>最终实现"]
    Readme --> Arduino["Arduino源码<br/>对照实现"]
    Tutorial --> Source
    Tutorial --> Arduino
    Readme --> Tasks["教学任务<br/>练习与已知缺口"]
```

具体引用方式：

- README 使用 `docs/esp-idf-beginner-tutorial.md`，因为它位于仓库根目录。
- 本教程位于 `docs/`，引用源码要先用 `..` 返回根目录，例如 `../main/mpu6050.c`。
- 本教程引用 Arduino 工程时使用 `../arduino/digital_level_arduino/`。

为什么文档不引用本机绝对路径？像 `/Users/xxx/project/...` 的链接只能在作者电脑工作，推到GitHub就失效。仓库内文档必须使用相对链接。

## 51. 如果要新增一个模块，应该怎样接进工程

以“增加电池电压 ADC”为例。

### 51.1 新建接口与实现

```text
main/battery_monitor.h
main/battery_monitor.c
```

头文件可公开：

```c
esp_err_t battery_monitor_init(void);
esp_err_t battery_monitor_read_percent(float *percent);
```

实现文件隐藏ADC句柄、分压比例和滤波状态。

### 51.2 在 `board_config.h` 增加硬件配置

```c
#define BOARD_BATTERY_ADC_PIN GPIO_NUM_x
#define BOARD_BATTERY_DIVIDER_RATIO ...
```

不要把GPIO数字直接写进 `battery_monitor.c`。

### 51.3 在 `main/CMakeLists.txt` 注册 `.c`

```cmake
"battery_monitor.c"
```

否则头文件声明能被编译器看见，但链接器找不到函数实现。

### 51.4 在 `app_main.c` 编排

初始化阶段调用 `battery_monitor_init()`，低频读取电量，再把值传给 `level_ui_update()`。

### 51.5 修改UI公开接口和共享状态

给 `level_ui_update()` 增加 `battery_percent`，写入 `level_ui_state_t`，最后让 `draw_battery_icon()` 根据百分比决定格数。

这条练习会经过：配置层、驱动层、构建系统、应用层和UI层，是验证是否真正理解工程串联的好方法。

## 52. 如果要更换传感器，哪些文件应该改，哪些不该改

假设把 MPU6050 换成 LSM6DS3：

应新增或替换：

- `lsm6ds3.h/.c`：寄存器、地址、灵敏度和初始化。
- `i2c_scanner.c`：目标地址和身份寄存器。
- `board_config.h`：目标地址。
- `app_main.c`：句柄与函数名称。

尽量保持不变：

- `st7789_display.c`：与传感器无关。
- 大部分 `level_ui.c`：它只消费最终角度。

`level_estimator.c` 当前函数参数直接使用 `mpu6050_sample_t`，因此仍与具体驱动有一层类型耦合。若希望轻松切换IMU，可以再抽象一个通用：

```c
typedef struct {
    float accel_g_x, accel_g_y, accel_g_z;
    float gyro_dps_x, gyro_dps_y, gyro_dps_z;
} imu_sample_t;
```

然后让不同驱动都输出 `imu_sample_t`。这是适合进阶重构的方向，而不是初学版必须一开始就增加的抽象。

## 53. 如果只想修改一个行为，应该去哪里

| 目标 | 首选修改位置 | 不应优先修改 |
| --- | --- | --- |
| 改接线 | `board_config.h` | 各驱动内部散改GPIO |
| 改传感器安装轴 | `board_config.h` 的轴向宏 | 在滤波公式里散改字段 |
| 改采样频率 | MPU分频、主循环周期、滤波参数一起评估 | 只改delay |
| 改屏幕方向 | `st7789_display.c` 的 swap/mirror | 在每个图元里手工倒坐标 |
| 改界面颜色/布局 | `render_level_strip()` | SPI底层驱动 |
| 改倾角公式 | `level_estimator.c` | MPU寄存器驱动 |
| 改机械安装偏差 | `BOARD_LEVEL_INSTALLATION_OFFSET_DEG` | 陀螺零偏校准 |

## 54. 初学者常见的“能运行，但结构不对”

### 54.1 把所有代码塞进 `app_main.c`

短期文件少，长期任何修改都可能影响其他功能，也无法单独复用驱动。本项目用模块边界展示更可维护的写法。

### 54.2 在头文件定义普通全局变量

头文件被多个 `.c` 包含后，每个编译单元都可能产生一个定义，引发链接重复。正确方式是在 `.h` 使用 `extern` 声明、在一个 `.c` 定义；更好的方式是像本项目一样将模块状态设为 `.c` 内 `static`，通过函数访问。

### 54.3 忽略返回值

硬件调用失败后继续使用空句柄，会把真正的接线错误变成后面的崩溃。本项目在模块边界逐层返回 `esp_err_t`。

### 54.4 用全局变量跨任务传递，却不加同步

单个32位值在某些CPU上可能原子读写，但一个包含多个字段的状态不保证整体一致。本项目使用临界区复制快照。

### 54.5 在中断中打印日志或延时

中断必须短小，不可阻塞。本项目DMA回调只释放 FromISR 信号量。

### 54.6 用 `vTaskDelay()` 生成所有时序

周期任务若每次普通delay，执行耗时会不断累积到周期中。本项目的传感器循环使用 `vTaskDelayUntil()`，Arduino版使用绝对微秒截止时间。

## 55. 一组可以自己推演的检查题

读完源码后，尝试不看答案回答：

1. 为什么扫描器注册的临时I2C设备必须移除？
2. 为什么 `mpu6050_init()` 仍要重复检查 WHO_AM_I？
3. 如果把采样周期从10ms改成20ms，MPU寄存器和日志频率是否也应调整？
4. 为什么第一帧滤波不能只积分陀螺仪？
5. 为什么DMA缓冲不能直接使用任意 `malloc` 内存？
6. 为什么UI状态只在锁内复制，而不在锁内绘图？
7. 为什么UI只接收最终角度，而不接收整个MPU6050句柄？
8. 如果屏幕条高度改成30，最后一条为什么仍能正确处理？
9. 如果只检测到其他I2C地址，为什么启动自检返回失败？
10. 为什么轴向映射必须同时核对静态加速度轴和动态陀螺仪轴？

参考答案都能在第34到44章找到。能用自己的话解释，而不是只指出代码位置，才说明真正理解。

## 56. 术语索引

| 术语 | 本项目中的含义 |
| --- | --- |
| ACK | I2C从机对地址或数据的应答 |
| ADC | 模拟数字转换器，当前未使用，可用于电池测量 |
| DMA | 外设直接搬运内存数据，减少CPU逐字节发送 |
| DLPF | MPU6050内部数字低通滤波器 |
| dps | degrees per second，角速度单位°/s |
| esp_err_t | ESP-IDF统一错误码类型 |
| handle | IDF返回的不透明资源引用 |
| ISR | Interrupt Service Routine，中断服务程序 |
| LSB | 最低有效位，也常用于描述每物理单位对应的原始计数 |
| NVS | ESP-IDF非易失键值存储，可保存校准参数 |
| Q15 | 用15个小数位表示比例的定点格式，1.0对应32768 |
| RGB565 | 16位颜色格式：红5位、绿6位、蓝5位 |
| RTOS tick | FreeRTOS调度时钟的基本时间单位 |
| sample | 某一时刻读取的一帧传感器数据 |
| state | 必须跨多次调用保存的数据 |
| 互补滤波 | 融合陀螺仪短期稳定与加速度长期参考的算法 |
| 句柄 | 对总线、设备、面板等IDF内部对象的引用 |
| 临界区 | 暂时保护共享数据不被并发访问打断的代码区 |
| 迟滞 | 使用不同进入/退出阈值，避免边界抖动 |
| 突发读取 | 从连续寄存器一次读取多个字节 |

## 57. 最终阅读闭环

现在可以按照下面的闭环重新走一遍工程：

```text
README知道项目用途与接线
  -> 根CMake知道工程如何被发现
  -> main/CMake知道哪些实现参与编译
  -> board_config知道硬件参数来自哪里
  -> app_main知道启动和运行顺序
  -> board_i2c/i2c_scanner知道如何发现硬件
  -> mpu6050知道字节怎样变成物理量
  -> level_estimator知道物理量怎样变成角度
  -> level_ui知道角度怎样变成图形
  -> st7789_display知道图形怎样通过DMA到达屏幕
```

如果能沿着这条链解释每一步输入、输出、错误和状态保存位置，你已经不只是“会编译这个示例”，而是掌握了阅读和组织一个中等规模 ESP-IDF 工程的方法。

---

# 第三部分：用 Arduino 复刻同一台电子水平尺

## 58. 先分清 Arduino 和 ESP-IDF

Arduino 和 ESP-IDF 都可以在 ESP32-C3 上完成这台电子水平尺，它们的主要差别是开发框架和抽象层级：

| 名称 | 它是什么 | 在本项目中提供什么 |
| --- | --- | --- |
| Arduino | 上手较快的应用开发框架和库生态 | `setup()`、`loop()`、`Wire`、`SPI`、`Serial` 等高层接口 |
| ESP-IDF | Espressif 官方原生开发框架 | `app_main()`、组件系统、`esp_lcd`、外设句柄、DMA和统一错误码 |

本教程要比较的是：同样的硬件、相同的产品逻辑和相同的测量算法，分别经过 Arduino 和 ESP-IDF 后，工程结构、驱动调用、错误处理和显示传输会怎样变化。

```mermaid
flowchart TB
    Product["相同的电子水平尺功能"]
    Product --> Arduino["Arduino实现<br/>setup/loop + Wire/SPI"]
    Product --> IDF["ESP-IDF实现<br/>app_main + I2C/esp_lcd"]
    Arduino --> Hardware["ESP32-C3 + MPU6050 + ST7789"]
    IDF --> Hardware
```

一句话记忆：**产品功能相同，两种框架把这些功能组织和驱动起来的方式不同。**

## 59. Arduino 对照工程在哪里

工程位于 [`arduino/digital_level_arduino/`](../arduino/digital_level_arduino/README.md)：

```text
arduino/digital_level_arduino/
├── digital_level_arduino.ino  Arduino入口、初始化与100Hz调度
├── board_config.h             引脚、频率、轴向和安装偏差
├── board_i2c.cpp/.h           Wire总线初始化
├── i2c_scanner.cpp/.h         I2C扫描和MPU6050身份检查
├── mpu6050.cpp/.h             寄存器、单位换算与静止零偏
├── level_estimator.cpp/.h     重力角与互补滤波
├── st7789_display.cpp/.h      Arduino SPI分条屏幕驱动
├── level_ui.cpp/.h            圆形、点阵字体和10FPS任务
└── README.md                   Arduino IDE使用与接线说明
```

Arduino IDE 有一条必须遵守的规则：主 `.ino` 的文件名必须与所在文件夹同名。因此是：

```text
文件夹：digital_level_arduino
主文件：digital_level_arduino.ino
```

同目录的 `.cpp` 和 `.h` 会被 Arduino 构建器自动发现。这正是它与 IDF 的第一个明显差别：

- Arduino：同一草图目录中的源码默认参与构建。
- ESP-IDF：必须在 `main/CMakeLists.txt` 的 `SRCS` 中显式登记 `.c` 文件。

Arduino 版故意没有把全部代码塞进 `.ino`。这样可以证明：框架可以更简单，但工程仍应该有清晰的模块边界。

## 60. 两个工程如何一一对应

| 职责 | ESP-IDF文件 | Arduino文件 | 是否保持同一算法 |
| --- | --- | --- | --- |
| 应用入口 | `main/app_main.c` | `digital_level_arduino.ino` | 启动次序和100Hz周期相同 |
| 公共配置 | `main/board_config.h` | `board_config.h` | 引脚、频率、轴向相同 |
| I2C总线 | `main/board_i2c.c` | `board_i2c.cpp` | 硬件配置相同，API不同 |
| 启动自检 | `main/i2c_scanner.c` | `i2c_scanner.cpp` | 扫描范围和WHO_AM_I相同 |
| IMU驱动 | `main/mpu6050.c` | `mpu6050.cpp` | 寄存器和换算公式相同 |
| 角度估计 | `main/level_estimator.c` | `level_estimator.cpp` | 互补滤波常数与公式相同 |
| 屏幕驱动 | `main/st7789_display.c` | `st7789_display.cpp` | 命令和分条相同，传输模型不同 |
| UI | `main/level_ui.c` | `level_ui.cpp` | 圆形、点阵、颜色和10FPS相同 |

这里有一个非常重要的设计思想：**测量规则应尽量不依赖底层框架。**

例如 `Ay/Gz` 轴向、100Hz采样和0.5秒滤波时间常数不应因为从 IDF 换到 Arduino 就改变。`i2c_master_transmit_receive()` 换成 `Wire.requestFrom()` 才是底层框架迁移。

## 61. `.ino`：`setup()/loop()` 如何对应 `app_main()`

Arduino 入口在 [`digital_level_arduino.ino`](../arduino/digital_level_arduino/digital_level_arduino.ino)。

### 61.1 `setup()` 只运行一次

它按照与 IDF 版相同的顺序初始化：

```text
Serial
  -> ST7789与UI任务
  -> Wire I2C
  -> I2C扫描和身份检查
  -> MPU6050寄存器
  -> 提示静止
  -> 陀螺仪零偏校准
  -> 进入运行态
```

校准时只需“保持静止”，不需要“放在水平面”。原因是校准的只是陀螺仪静止零偏；绝对水平基准来自重力方向。

### 61.2 `loop()` 不是精确定时器

Arduino 核心会反复调用 `loop()`。本项目不用 `delay(10)` 简单堆叠周期，而是使用 `micros()` 截止时间：

```cpp
if (static_cast<int32_t>(now_us - next_sample_us) < 0) {
    delay(1);
    return;
}
next_sample_us += 10000U;
```

关键点：

- `next_sample_us += 10000` 基于上一个目标时刻，可减少长期累积漂移。
- 用无符号差再转有符号，可正确处理 `micros()` 约每71分钟回绕。
- `delay(1)` 会让出 CPU，让显示任务获得运行机会。
- 实际滤波使用测得的 `delta_time_s`，不假定每次一定恰好10ms。

IDF 版是 `app_main()` 内部的长循环加 `vTaskDelayUntil()`；Arduino 版是框架反复调用 `loop()`。表面形式不同，但都是“按固定截止时间推进一次采样”。

## 62. `board_config.h`：为什么 Arduino 也要集中配置

Arduino 版配置文件是 [`board_config.h`](../arduino/digital_level_arduino/board_config.h)。它包含：

- ST7789 的 SCLK、MOSI、CS、DC、RST。
- 320×240分辨率、20行分条、40MHz SPI。
- `LCD_MADCTL=0x60`，定义当前横屏方向。
- I2C SDA=GPIO8、SCL=GPIO9、400kHz、MPU6050地址0x68。
- `Ay/Gz`轴向、陀螺符号与机械安装偏置。

配置采用 `constexpr`，而不是到处写数字：

```cpp
constexpr int I2C_PIN_SDA = 8;
constexpr float LEVEL_GYRO_SIGN = 1.0f;
```

`constexpr` 表示编译期常量：

- 有类型检查，比纯文本宏更安全。
- 不需要运行时修改，编译器可直接内联。
- 两版使用相同命名和数值，便于逐项核对。

轴访问使用带参数宏，是因为 `board_config.h` 不应反向包含传感器类型：

```cpp
#define LEVEL_LONGITUDINAL_ACCEL(sample) ((sample).accel_g_y)
#define LEVEL_ROTATION_GYRO(sample)       ((sample).gyro_dps_z)
```

## 63. `Wire`：Arduino I2C 和 IDF I2C 的对照

Arduino 在 [`board_i2c.cpp`](../arduino/digital_level_arduino/board_i2c.cpp) 中用：

```cpp
Wire.begin(I2C_PIN_SDA, I2C_PIN_SCL, I2C_FREQUENCY_HZ);
```

IDF 版则创建 `i2c_master_bus_handle_t`，再为 MPU6050 添加 `i2c_master_dev_handle_t`。

| 操作 | Arduino `Wire` | ESP-IDF I2C Master |
| --- | --- | --- |
| 创建总线 | `Wire.begin()` | `i2c_new_master_bus()` |
| 写从机 | `beginTransmission/write/endTransmission` | `i2c_master_transmit()` |
| 先写寄存器再读 | `endTransmission(false)` + `requestFrom()` | `i2c_master_transmit_receive()` |
| 扫地址 | 对每个地址发空传输 | `i2c_master_probe()` |
| 多设备句柄 | 通常每次传地址 | 每个从机有设备句柄 |
| 错误 | `uint8_t`/`bool` | `esp_err_t` |

[`i2c_scanner.cpp`](../arduino/digital_level_arduino/i2c_scanner.cpp) 不只是看到0x68就通过，还会读取0x75寄存器：

```text
0x68设备应答
  -> 读WHO_AM_I(0x75)
  -> 数值等于0x68
  -> 确认是MPU6050
```

这个思路比 API 更重要：**接口层只证明“有东西回应”，身份寄存器才证明“它是我们期望的东西”。**

## 64. `mpu6050.cpp`：哪些内容完全不受框架影响

Arduino 驱动在 [`mpu6050.cpp`](../arduino/digital_level_arduino/mpu6050.cpp)。与 IDF 版保持一致的内容有：

- `PWR_MGMT_1`、`CONFIG`、`SMPLRT_DIV`等寄存器地址。
- ±2g 加速度计和±250dps 陀螺仪量程。
- 从 `ACCEL_XOUT_H` 开始一次读14字节。
- 大端两字节合成 `int16_t`。
- `16384 LSB/g`、`131 LSB/(degree/s)` 和温度公式。
- 静止时用 Welford 算法统计陀螺仪平均值和标准差。
- 校准后从每帧陀螺仪数据中减去零偏。

改变的只是“14字节怎样从线上拿回来”：

- IDF：通过设备句柄调用 `i2c_master_transmit_receive()`。
- Arduino：先 `Wire.write(register)`，使用重复起始，再 `Wire.requestFrom()`。

这说明驱动可以分成两层思考：

```text
传输层：I2C API、超时、错误码
设备层：寄存器、位定义、量程、换算、校准
```

换开发框架时，传输层必须重写，设备层知识应该复用。

## 65. `level_estimator.cpp`：算法为什么几乎可以直接迁移

[`level_estimator.cpp`](../arduino/digital_level_arduino/level_estimator.cpp) 只需要：

- 一帧已换算的加速度和角速度。
- 上一帧保存的融合角。
- 本次真实经过时间 `delta_time_s`。

它不调用 `Wire`、`SPI`、`esp_lcd` 或 GPIO，因此数学逻辑与框架无关。互补滤波核心仍是：

```text
gyro_angle = previous_angle + gyro_rate * dt
alpha      = tau / (tau + dt)
angle      = alpha * gyro_angle + (1-alpha) * accel_angle
```

这是开源工程中值得保持纯净的一层。以后就算换成桌面仿真程序，也可以把同一套公式放到 PC 上用录制数据做单元测试。

## 66. 两版轴向为什么必须真正一致

只复制滤波公式还不够，两套代码必须读取同一根实物轴。当前外壳中 GY-521 的
`+Y`沿尺身长边，屏幕平面内转动绕`Z`轴发生，因此 Arduino 和 IDF 都使用：

```text
重力长轴分量：Ay
陀螺短期预测：Gz
加速度角：atan2(-Ay, sqrt(Ax² + Az²))
```

开源版迁移时专门核对并统一了这一点。轴向不一致是一类隐蔽问题：两版都能编译，
单独倾斜某个姿态时也都可能显示平滑数字，但动态方向和特定放置姿态会不一致。

验证双实现不能只比较最终屏幕截图，应同时打印同一姿态的 `Ax/Ay/Az`、
`Gx/Gy/Gz` 和融合角，并在水平、两端抬高、侧放、快速小幅转动等多个状态比较。

## 67. `st7789_display.cpp`：同样分条，不同传输管线

Arduino 屏幕驱动是 [`st7789_display.cpp`](../arduino/digital_level_arduino/st7789_display.cpp)。它没有依赖 TFT_eSPI 或 Adafruit_GFX，而是直接用 Arduino-ESP32 自带的 `SPI`，这样能和 IDF 版一一对照。

两版都做的事：

1. 配置 CS、DC、RST、SCLK、MOSI。
2. 硬件复位屏幕。
3. 发送 `SWRESET`、`SLPOUT`、`COLMOD`、`MADCTL`、`INVON`、`DISPON`。
4. 将一帧拆成每条20行。
5. 让 UI 回调只绘制当前条。
6. 设置 CASET/RASET 窗口后发送RGB565数据。

核心差异：

```mermaid
flowchart LR
    subgraph A["Arduino：同步单缓冲"]
      A1["绘制第N条"] --> A2["SPI.writeBytes发第N条"] --> A3["绘制第N+1条"]
    end
    subgraph I["ESP-IDF：DMA双缓冲"]
      I1["绘制第N条"] --> I2["DMA发第N条"]
      I2 -."传输与CPU并行".-> I3["CPU绘制第N+1条"]
    end
```

Arduino 版的 `SPI.writeBytes()` 在这里作为同步批量传输，返回后才会重用约12.8KB的单缓冲。IDF 版使用两块 DMA 能力内存，完成回调通知何时可以重用。

为什么 Arduino 版不强行照搬 DMA？

- 对初学者，先看懂“命令/数据—窗口—像素”更重要。
- 同步版资源生命期简单，不会在 DMA 未完成时误改缓冲。
- 如果真机帧率不足，IDF 版就是后续优化的参考答案。

## 68. `level_ui.cpp`：Arduino 并不等于只能单线程

Arduino-ESP32 底层本来就运行 FreeRTOS。[`level_ui.cpp`](../arduino/digital_level_arduino/level_ui.cpp) 仍然使用单独 UI 任务：

```cpp
xTaskCreate(ui_task, "level_ui", ...);
```

主 `loop()` 约100Hz更新一个很小的 UI 状态：

```text
angle_deg
```

UI 任务约10FPS拷贝快照，再在临界区外绘制整帧。这个“锁内只拷贝，锁外做重活”的原则与 IDF 版完全相同。

UI 的最小绘图逻辑也保持一致：

- 黑色背景先清除旧帧；
- 青色圆框通过半径平方生成；
- 启动文字和角度共用5×7点阵；
- 带符号角度在圆内居中，右上角复用圆框函数画度数符号。

因此“Arduino 就只有 setup/loop”是一个不完整的认识。更准确的说法是：Arduino 给了一个简单默认入口，但在 ESP32 上仍然可以使用 FreeRTOS 能力。

## 69. 错误处理、日志和资源管理的差别

### 69.1 Arduino 版

模块大多返回 `bool`：

```cpp
if (!mpu6050_init(...)) {
    report_fatal_error("ERR:MPU", "MPU6050驱动初始化失败");
    return;
}
```

优点是直观；不足是上层只知道失败，很难分辨超时、无应答还是参数错误。日志使用 `Serial.printf()`。

### 69.2 ESP-IDF 版

模块返回 `esp_err_t`：

```c
esp_err_t error = mpu6050_init(...);
if (error != ESP_OK) {
    ESP_LOGE(TAG, "...: %s", esp_err_to_name(error));
}
```

上层可以保留更精确的失败原因。`ESP_LOGI/W/E` 还提供时间戳、TAG、级别和编译期/运行时过滤。

### 69.3 句柄的差异

- Arduino 的 `Wire`、`SPI` 是框架提供的全局对象，小工程调用简洁。
- IDF 显式创建总线、设备和面板句柄，资源所有权更清楚。
- 当产品有多个 SPI/I2C 控制器、多个同类设备、复杂电源管理时，IDF 的显式模型更有价值。

## 70. 两版完整相同与不同清单

### 70.1 相同的部分

- 硬件和接线完全相同。
- 只使用 MPU6050，不使用 HMC5883L。
- MPU6050 地址、身份验证、量程和100Hz设置相同。
- 开机校准只要求静止，不要求已知水平面。
- 角度单位、互补滤波、安装偏置含义相同。
- `Ay/Gz`轴向和陀螺符号相同。
- UI圆框、点阵、颜色和10FPS目标相同。
- 传感器100Hz与UI约10FPS分离。

### 70.2 不同的部分

| 方面 | Arduino版 | ESP-IDF版 |
| --- | --- | --- |
| 入口 | `setup()` + `loop()` | `app_main()` |
| 语言 | C++ | C |
| 构建 | Arduino草图自动收集 | CMake组件显式登记 |
| I2C | `Wire` | `driver/i2c_master.h` |
| SPI LCD | `SPI` 直接发命令 | `esp_lcd` |
| 像素传输 | 单缓冲同步分条 | DMA双缓冲异步分条 |
| 定时 | `micros()`/`millis()` | FreeRTOS tick |
| 错误 | `bool` + Serial文本 | `esp_err_t` + `ESP_LOGx` |
| 资源 | 全局外设对象较多 | 总线/设备/面板句柄明确 |
| 上手成本 | 较低 | 较高 |
| 底层控制 | 可以做，但常需穿过封装 | API直接暴露硬件能力 |

### 70.3 怎样选

如果目标是快速完成个人作品、学习传感器和界面，Arduino 很合适。如果目标是长期维护的产品、追求高效 DMA、精细错误处理、深度低功耗或更多底层能力，ESP-IDF 更合适。

对初学者最有价值的路线是：

```text
先用Arduino版看懂产品数据流
  -> 对照每个同名模块
  -> 观察Wire如何换成IDF I2C
  -> 观察同步SPI如何升级为DMA双缓冲
  -> 理解为什么算法和产品规则几乎不变
```

## 71. 从任意一个功能跨框架追踪

最后用“屏幕上出现角度”把两套工程同时串起来：

```text
真实重力
  -> MPU6050寄存器产生14字节
  -> mpu6050驱动换算为g和dps
  -> level_estimator用dt更新融合角
  -> app_main或loop扣除机械安装偏置
  -> level_ui_update发布快照
  -> UI任务取出快照
  -> 圆形与点阵函数生成逻辑坐标
  -> 分条渲染器产生RGB565
  -> Arduino SPI同步发送或IDF DMA异步发送
  -> ST7789像素点亮
```

你可以从链上任何一点向上追数据来源，也可以向下追消费者。例如修改轴向宏会影响重力角和陀螺预测；修改 `LCD_MADCTL` 只影响面板坐标方向，不应改变测量角度。

这就是对照工程真正的价值：不是记住两套 API，而是学会把“硬件事实、产品规则、算法、框架接口”分开思考。

## 72. Arduino 版逐文件阅读索引

这一章用作实际阅读源码时的导航表。建议不要随机点开文件，而是按表中顺序阅读。

| 顺序 | 文件 | 先找哪个符号/文字 | 这个文件解决什么问题 | 谁使用它 |
| --- | --- | --- | --- | --- |
| 1 | `README.md` | `## 工程结构` | 告诉使用者如何打开、选板、接线和调整 | 开发者 |
| 2 | `board_config.h` | `LCD_PIN_SCLK` | 给所有模块提供唯一硬件配置来源 | 几乎所有底层模块 |
| 3 | `digital_level_arduino.ino` | `setup()` | 把各模块按依赖顺序初始化 | Arduino核心 |
| 4 | `digital_level_arduino.ino` | `loop()` | 每10ms把读取、滤波和UI串起来 | Arduino核心 |
| 5 | `board_i2c.h` | `board_i2c_init` | 声明总线初始化公开接口 | `.ino` |
| 6 | `board_i2c.cpp` | `Wire.begin` | 用板级配置创建400kHz I2C总线 | `.ino`、所有Wire使用者 |
| 7 | `i2c_scanner.h` | `i2c_scan_and_identify` | 声明“扫描并确认目标”这一高层动作 | `.ino` |
| 8 | `i2c_scanner.cpp` | `WHO_AM_I_REGISTER` | 区分“地址有ACK”与“真是MPU6050” | `.ino` |
| 9 | `mpu6050.h` | `Mpu6050Sample` | 定义驱动向上层输出的物理量数据契约 | 滤波器和 `.ino` |
| 10 | `mpu6050.h` | `Mpu6050Handle` | 保存设备地址和三轴零偏等跨调用状态 | MPU驱动 |
| 11 | `mpu6050.cpp` | `read_registers` | 把Wire时序集中在内部辅助函数 | MPU驱动内部 |
| 12 | `mpu6050.cpp` | `mpu6050_init` | 唤醒芯片并配置量程、DLPF和样本率 | `.ino` |
| 13 | `mpu6050.cpp` | `mpu6050_read_sample` | 将14字节变成g、dps和摄氏度 | `.ino`、校准函数 |
| 14 | `mpu6050.cpp` | `mpu6050_calibrate_gyro` | 在“只需静止”条件下求陀螺仪零偏 | `setup()` |
| 15 | `level_estimator.h` | `LevelEstimator` | 定义融合器必须记住的历史状态 | `.ino` |
| 16 | `level_estimator.cpp` | `level_estimator_update` | 将重力长期基准与陀螺短期变化融合 | `.ino` |
| 17 | `st7789_display.h` | `StripRenderer` | 约定“屏幕底层向UI要一条像素”的回调格式 | UI与屏幕驱动 |
| 18 | `st7789_display.h` | `class St7789Display` | 封装初始化状态和像素缓冲，避免全局裸数据 | `.ino`、UI |
| 19 | `st7789_display.cpp` | `send_command` | 用DC区分ST7789命令和参数 | 屏幕驱动内部 |
| 20 | `st7789_display.cpp` | `St7789Display::begin` | 复位并进入RGB565横屏显示模式 | `setup()` |
| 21 | `st7789_display.cpp` | `St7789Display::render` | 反复执行“绘一条—发一条”直到整帧完成 | UI任务 |
| 22 | `level_ui.h` | `level_ui_start` | 建立UI任务与屏幕对象的关系 | `setup()` |
| 23 | `level_ui.h` | `level_ui_update` | 从100Hz主流程安全发布最新测量 | `loop()` |
| 24 | `level_ui.cpp` | `UiState` | 定义两个任务之间的最小共享数据 | UI内部 |
| 25 | `level_ui.cpp` | `StripCanvas` | 让所有图元只向当前20行作画 | 所有UI绘图函数 |
| 26 | `level_ui.cpp` | `render_level_strip` | 按背景、圆框、文字、度数符号顺序合成一条 | 屏幕驱动回调 |
| 27 | `level_ui.cpp` | `ui_task` | 约10FPS取快照并发起一帧渲染 | FreeRTOS调度器 |

### 72.1 头文件与实现文件的关系

以 `mpu6050.h/.cpp` 为例：

```text
mpu6050.h
  公开：样本类型、句柄类型、init/read/calibrate函数声明
  不公开：寄存器地址、Wire实现、字节合并辅助函数

mpu6050.cpp
  #include "mpu6050.h"        确保实现符合公开声明
  static/匿名命名空间     隐藏内部常量和辅助函数
  实现公开函数            供.ino和滤波模块调用
```

头文件就像插座的形状，实现文件像插座后面的电路。使用者应知道怎样插，但不应依赖内部每一根走线。

### 72.2 Arduino 构建器怎样把文件串起来

```mermaid
flowchart TD
    INO["digital_level_arduino.ino"] --> Pre["Arduino预处理和C++编译"]
    CPP["同目录所有.cpp"] --> CXX["C++编译器"]
    Core["Arduino-ESP32 Core<br/>Wire/SPI/Serial/FreeRTOS"] --> Link["链接器"]
    Pre --> Link
    CXX --> Link
    Libs["ESP32底层库与启动代码"] --> Link
    Link --> ELF["ELF可执行文件"] --> BIN["可烧录.bin固件"]
```

`.h` 不会单独编译。它们被 `#include` 到 `.ino` 或 `.cpp` 中，预处理器会把声明展开到当前编译单元。各 `.cpp` 单独编译后，链接器根据函数名把调用和实现接上。

因此常见错误可分为：

- `xxx was not declared`：当前文件没有看到正确头文件声明。
- `multiple definition`：同一普通全局定义被放进头文件，多个编译单元各生成一份。
- `undefined reference`：看到了声明，但没有对应实现参与链接，或函数签名不一致。

学会区分“预处理、编译、链接”，就能根据报错所在阶段快速缩小排查范围。
