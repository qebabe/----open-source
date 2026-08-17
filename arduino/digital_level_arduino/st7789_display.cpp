/**
 * @file st7789_display.cpp
 * @brief 使用 Arduino SPI 直接发送 ST7789 命令和20行像素条。
 *
 * 与IDF版不同，本实现的 SPI.writeBytes() 是同步批量发送：函数返回时该条
 * 已经发送完成。因此只需一块分条缓冲，结构更适合Arduino初学者理解。
 */

#include "st7789_display.h"

#include <SPI.h>

namespace {
constexpr uint8_t CMD_SWRESET = 0x01;
constexpr uint8_t CMD_SLPOUT = 0x11;
constexpr uint8_t CMD_INVON = 0x21;
constexpr uint8_t CMD_DISPON = 0x29;
constexpr uint8_t CMD_CASET = 0x2A;
constexpr uint8_t CMD_RASET = 0x2B;
constexpr uint8_t CMD_RAMWR = 0x2C;
constexpr uint8_t CMD_MADCTL = 0x36;
constexpr uint8_t CMD_COLMOD = 0x3A;

SPISettings lcd_spi_settings(LCD_SPI_FREQUENCY_HZ, MSBFIRST, SPI_MODE0);
}

/**
 * @brief 单独发送一个面板命令以及紧随其后的参数字节。
 */
void St7789Display::send_command(uint8_t command,
                                 const uint8_t *parameters,
                                 size_t parameter_count)
{
    /* beginTransaction() 临时应用屏幕所需的频率、位序和SPI模式。 */
    SPI.beginTransaction(lcd_spi_settings);
    digitalWrite(LCD_PIN_CS, LOW);
    /* DC=0表示接下来是命令索引。 */
    digitalWrite(LCD_PIN_DC, LOW);
    SPI.transfer(command);
    if (parameters != nullptr && parameter_count > 0) {
        /* DC=1表示后续字节是命令参数或像素数据。 */
        digitalWrite(LCD_PIN_DC, HIGH);
        for (size_t index = 0; index < parameter_count; ++index) {
            SPI.transfer(parameters[index]);
        }
    }
    digitalWrite(LCD_PIN_CS, HIGH);
    /* endTransaction() 释放总线配置，便于未来与其他SPI设备共享。 */
    SPI.endTransaction();
}

/**
 * @brief 初始化SPI引脚，执行硬件/软件复位并发送ST7789必要启动命令。
 */
bool St7789Display::begin()
{
    pinMode(LCD_PIN_CS, OUTPUT);
    pinMode(LCD_PIN_DC, OUTPUT);
    pinMode(LCD_PIN_RST, OUTPUT);
    digitalWrite(LCD_PIN_CS, HIGH);
    digitalWrite(LCD_PIN_DC, HIGH);

    /* 屏幕只写不读，因此MISO传-1；其他引脚使用板级配置。 */
    SPI.begin(LCD_PIN_SCLK, -1, LCD_PIN_MOSI, LCD_PIN_CS);

    /* 硬件复位后再发送软件复位，兼容常见ST7789模块。 */
    digitalWrite(LCD_PIN_RST, HIGH);
    delay(10);
    digitalWrite(LCD_PIN_RST, LOW);
    delay(20);
    digitalWrite(LCD_PIN_RST, HIGH);
    delay(120);

    send_command(CMD_SWRESET);
    delay(150);
    send_command(CMD_SLPOUT);
    delay(120);

    const uint8_t color_mode = 0x55;  // COLMOD=0x55：每像素16位RGB565。
    const uint8_t madctl = LCD_MADCTL;
    send_command(CMD_COLMOD, &color_mode, 1);
    /* MADCTL控制行列交换和镜像，当前值对应已确认的横屏180°方向。 */
    send_command(CMD_MADCTL, &madctl, 1);
    send_command(CMD_INVON);
    send_command(CMD_DISPON);
    delay(20);

    initialized_ = true;
    Serial.printf("[st7789] 初始化成功: %dx%d, SPI=%luMHz\n",
                  LCD_WIDTH,
                  LCD_HEIGHT,
                  static_cast<unsigned long>(LCD_SPI_FREQUENCY_HZ / 1000000));
    return true;
}

/**
 * @brief 发送 CASET、RASET 和 RAMWR，限定接下来像素落在哪个矩形窗口。
 */
void St7789Display::set_address_window(int x_start,
                                       int y_start,
                                       int x_end,
                                       int y_end)
{
    /* 本函数在调用者已经拉低CS并开始SPI事务后使用。 */
    digitalWrite(LCD_PIN_DC, LOW);
    SPI.transfer(CMD_CASET);
    digitalWrite(LCD_PIN_DC, HIGH);
    SPI.transfer(static_cast<uint8_t>(x_start >> 8));
    SPI.transfer(static_cast<uint8_t>(x_start));
    /* ST7789终点是包含式，而本工程内部接口使用排除式终点，因此减1。 */
    SPI.transfer(static_cast<uint8_t>((x_end - 1) >> 8));
    SPI.transfer(static_cast<uint8_t>(x_end - 1));

    digitalWrite(LCD_PIN_DC, LOW);
    SPI.transfer(CMD_RASET);
    digitalWrite(LCD_PIN_DC, HIGH);
    SPI.transfer(static_cast<uint8_t>(y_start >> 8));
    SPI.transfer(static_cast<uint8_t>(y_start));
    SPI.transfer(static_cast<uint8_t>((y_end - 1) >> 8));
    SPI.transfer(static_cast<uint8_t>(y_end - 1));

    digitalWrite(LCD_PIN_DC, LOW);
    SPI.transfer(CMD_RAMWR);
    digitalWrite(LCD_PIN_DC, HIGH);
}

/**
 * @brief 使用一块20行缓冲从顶到底完成整帧同步刷新。
 */
bool St7789Display::render(StripRenderer renderer, void *user_context)
{
    if (!initialized_ || renderer == nullptr) {
        return false;
    }

    for (int y_start = 0; y_start < LCD_HEIGHT; y_start += LCD_STRIP_LINES) {
        /* min() 让最后一条在屏高不能整除条高时仍不越界。 */
        int line_count = min(LCD_STRIP_LINES, LCD_HEIGHT - y_start);
        /* 先让UI生成本条，再在同一块缓冲上发送；同步模型下只需一块。 */
        renderer(strip_buffer_, y_start, line_count, user_context);

        SPI.beginTransaction(lcd_spi_settings);
        digitalWrite(LCD_PIN_CS, LOW);
        set_address_window(0, y_start, LCD_WIDTH, y_start + line_count);
        /*
         * writeBytes() 参数是字节指针，而缓冲是uint16_t数组，
         * reinterpret_cast 只改变指针视图，不复制或改写像素内容。
         */
        SPI.writeBytes(reinterpret_cast<uint8_t *>(strip_buffer_),
                       LCD_WIDTH * line_count * sizeof(uint16_t));
        digitalWrite(LCD_PIN_CS, HIGH);
        SPI.endTransaction();

        /* 单核C3上主动让出调度机会，避免连续整屏发送饿死100Hz采样任务。 */
        taskYIELD();
    }
    return true;
}

/** @brief 压缩RGB888为RGB565，再交换两字节以匹配ST7789线上位序。 */
uint16_t st7789_rgb565(uint8_t red, uint8_t green, uint8_t blue)
{
    uint16_t color = (static_cast<uint16_t>(red & 0xF8) << 8) |
                     (static_cast<uint16_t>(green & 0xFC) << 3) |
                     (blue >> 3);
    /* ESP32-C3内存是小端，屏幕线上要先发高字节，所以在存入缓冲前交换。 */
    return static_cast<uint16_t>((color << 8) | (color >> 8));
}
