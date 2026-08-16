/**
 * @file st7789_display.c
 * @brief 初始化 ST7789，并用双 DMA 分条缓冲异步刷新320x240屏幕。
 *
 * 完整320×240×2字节帧缓冲约150KB。为节省 ESP32-C3 内存，本项目一次只
 * 保存20行（约12.5KB），并准备两块：SPI发送A时CPU绘制B，交替形成流水线。
 * esp_lcd 传输完成回调释放计数信号量，渲染函数在重用缓冲前等待该信号。
 */

#include "st7789_display.h"

#include <stdbool.h>
#include <stddef.h>

#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"

#include "board_config.h"

static const char *TAG = "st7789";

/* ESP32-C3 将 SPI2_HOST 用于普通外设；SPI0/1通常由内部Flash占用。 */
#define LCD_SPI_HOST             SPI2_HOST
#define LCD_TRANSFER_TIMEOUT_MS  250
#define LCD_STRIP_BUFFER_COUNT   2

/**
 * @brief SPI DMA 完成一笔颜色传输时由 `esp_lcd` 在中断上下文调用。
 * @param panel_io 触发回调的面板 IO 句柄，本函数不需要使用。
 * @param event_data 本次传输事件数据，本函数不需要使用。
 * @param user_context 创建 IO 时传入的 `st7789_display_t` 指针。
 * @return `true` 通知 FreeRTOS 在退出中断时立即切换到被唤醒的高优先级任务。
 *
 * @note 这是 ISR 回调，只使用 `xSemaphoreGiveFromISR()`，不打印、不分配内存、不阻塞。
 */
static bool on_color_transfer_done(esp_lcd_panel_io_handle_t panel_io,
                                   esp_lcd_panel_io_event_data_t *event_data,
                                   void *user_context)
{
    /*
     * 该回调运行在中断上下文，所以必须使用 FromISR 版本的信号量API，
     * 不能打印日志、动态分配内存或执行可能阻塞的操作。
     */
    (void)panel_io;
    (void)event_data;

    st7789_display_t *display = user_context;
    BaseType_t high_priority_task_woken = pdFALSE;
    xSemaphoreGiveFromISR(display->transfer_done, &high_priority_task_woken);
    return high_priority_task_woken == pdTRUE;
}

/**
 * @brief 创建信号量、DMA双缓冲、SPI总线、`esp_lcd` IO 和 ST7789 面板。
 * @param display 由调用者分配且已清零的显示状态。
 * @return 全部资源创建与面板命令成功时返回 `ESP_OK`。
 *
 * @note 两块分条缓冲必须来自 `MALLOC_CAP_DMA` 内存；普通堆内存
 *       不保证 SPI DMA 控制器可以直接访问。
 */
esp_err_t st7789_display_init(st7789_display_t *display)
{
    if (display == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 最多允许两笔分条传输在队列中，因此计数信号量最大值也是2。 */
    display->transfer_done = xSemaphoreCreateCounting(LCD_STRIP_BUFFER_COUNT, 0);
    if (display->transfer_done == NULL) {
        return ESP_ERR_NO_MEM;
    }

    /* MALLOC_CAP_DMA 保证缓冲地址和内存类型可被 SPI DMA 直接访问。 */
    size_t strip_pixel_count = BOARD_LCD_WIDTH * BOARD_LCD_STRIP_LINES;
    for (int buffer_index = 0;
         buffer_index < LCD_STRIP_BUFFER_COUNT;
         ++buffer_index) {
        display->strip_buffers[buffer_index] = heap_caps_malloc(
            strip_pixel_count * sizeof(uint16_t),
            MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (display->strip_buffers[buffer_index] == NULL) {
            ESP_LOGE(TAG, "无法分配第%d个屏幕DMA缓冲区", buffer_index + 1);
            return ESP_ERR_NO_MEM;
        }
    }

    /* 先创建 SPI 总线：时钟/MOSI属于总线，CS/DC属于后面的屏幕设备。 */
    const spi_bus_config_t bus_config = {
        .sclk_io_num = BOARD_LCD_PIN_SCLK,
        .mosi_io_num = BOARD_LCD_PIN_MOSI,
        .miso_io_num = GPIO_NUM_NC,
        .quadwp_io_num = GPIO_NUM_NC,
        .quadhd_io_num = GPIO_NUM_NC,
        .max_transfer_sz = strip_pixel_count * sizeof(uint16_t),
    };

    esp_err_t err = spi_bus_initialize(LCD_SPI_HOST, &bus_config, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI总线初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    /* esp_lcd 的 IO 层负责把命令、参数和像素封装成 SPI 事务。 */
    const esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = BOARD_LCD_PIN_CS,
        .dc_gpio_num = BOARD_LCD_PIN_DC,
        .spi_mode = 0,
        .pclk_hz = BOARD_LCD_FREQUENCY_HZ,
        /* 队列深度为2，和双缓冲数量一致。 */
        .trans_queue_depth = LCD_STRIP_BUFFER_COUNT,
        .on_color_trans_done = on_color_transfer_done,
        .user_ctx = display,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };

    err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST,
                                   &io_config,
                                   &display->io_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "屏幕IO初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    /* 面板层负责 ST7789 控制器命令，不再关心底层使用哪条 SPI 总线。 */
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = BOARD_LCD_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };

    err = esp_lcd_new_panel_st7789(display->io_handle,
                                   &panel_config,
                                   &display->panel_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ST7789面板驱动初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    /*
     * swap_xy 将240x320改为320x240横屏；mirror匹配当前模块FPC安装方向；
     * invert_color 是这块IPS模块得到正确黑白极性的必要设置。
     */
    if ((err = esp_lcd_panel_reset(display->panel_handle)) != ESP_OK ||
        (err = esp_lcd_panel_init(display->panel_handle)) != ESP_OK ||
        (err = esp_lcd_panel_invert_color(display->panel_handle, true)) != ESP_OK ||
        (err = esp_lcd_panel_swap_xy(display->panel_handle, true)) != ESP_OK ||
        (err = esp_lcd_panel_mirror(display->panel_handle, true, false)) != ESP_OK ||
        (err = esp_lcd_panel_disp_on_off(display->panel_handle, true)) != ESP_OK) {
        ESP_LOGE(TAG, "ST7789面板启动失败: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "ST7789初始化成功: %dx%d, SPI=%dMHz",
             BOARD_LCD_WIDTH,
             BOARD_LCD_HEIGHT,
             BOARD_LCD_FREQUENCY_HZ / 1000000);
    return ESP_OK;
}

/**
 * @brief 以20行为一条渲染整帧，用两块缓冲形成 CPU 绘制与 DMA 发送流水线。
 * @param display 已初始化的显示对象。
 * @param renderer 上层分条回调，底层为每个 y 范围调用一次。
 * @param user_context 原样转交给 `renderer` 的上下文指针。
 * @return 整帧所有 DMA 都完成时返回 `ESP_OK`；等待过久返回超时错误。
 */
esp_err_t st7789_display_render(st7789_display_t *display,
                                st7789_strip_renderer_t renderer,
                                void *user_context)
{
    if (display == NULL || display->panel_handle == NULL ||
        display->strip_buffers[0] == NULL ||
        display->strip_buffers[1] == NULL || renderer == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 每一帧开始时清空不应存在的旧完成事件，防止计数与实际传输错位。 */
    while (xSemaphoreTake(display->transfer_done, 0) == pdTRUE) {
    }

    int in_flight_transfers = 0;
    int strip_index = 0;
    /* 从屏幕顶端到底端，按 BOARD_LCD_STRIP_LINES 行逐条生成并发送。 */
    for (int y_start = 0; y_start < BOARD_LCD_HEIGHT; y_start += BOARD_LCD_STRIP_LINES) {
        int line_count = BOARD_LCD_STRIP_LINES;
        if (y_start + line_count > BOARD_LCD_HEIGHT) {
            line_count = BOARD_LCD_HEIGHT - y_start;
        }

        /* 两块缓冲都在DMA使用时，必须等最早一笔完成后才能复用。 */
        if (in_flight_transfers == LCD_STRIP_BUFFER_COUNT) {
            if (xSemaphoreTake(display->transfer_done,
                               pdMS_TO_TICKS(LCD_TRANSFER_TIMEOUT_MS)) != pdTRUE) {
                ESP_LOGE(TAG, "屏幕DMA流水线等待超时: y=%d", y_start);
                return ESP_ERR_TIMEOUT;
            }
            --in_flight_transfers;
        }

        int buffer_index = strip_index % LCD_STRIP_BUFFER_COUNT;
        uint16_t *strip_buffer = display->strip_buffers[buffer_index];
        /* UI回调只负责画这一条；底层随后把它排入异步SPI传输队列。 */
        renderer(strip_buffer, y_start, line_count, user_context);

        esp_err_t err = esp_lcd_panel_draw_bitmap(display->panel_handle,
                                                   0,
                                                   y_start,
                                                   BOARD_LCD_WIDTH,
                                                   y_start + line_count,
                                                   strip_buffer);
        if (err != ESP_OK) {
            return err;
        }
        ++in_flight_transfers;
        ++strip_index;
    }

    /* 最后一条提交后仍可能在DMA发送，全部完成才算一帧真正结束。 */
    while (in_flight_transfers > 0) {
        if (xSemaphoreTake(display->transfer_done,
                           pdMS_TO_TICKS(LCD_TRANSFER_TIMEOUT_MS)) != pdTRUE) {
            ESP_LOGE(TAG, "屏幕DMA收尾等待超时");
            return ESP_ERR_TIMEOUT;
        }
        --in_flight_transfers;
    }

    return ESP_OK;
}

/**
 * @brief 将8位 RGB 三通道压缩为 RGB565，并转成 ST7789 SPI 所需的字节序。
 * @param red 0～255红色分量。
 * @param green 0～255绿色分量。
 * @param blue 0～255蓝色分量。
 * @return 已经交换高低字节、可直接放入像素缓冲的16位值。
 */
uint16_t st7789_display_rgb565(uint8_t red, uint8_t green, uint8_t blue)
{
    uint16_t color = ((uint16_t)(red & 0xF8) << 8) |
                     ((uint16_t)(green & 0xFC) << 3) |
                     (blue >> 3);
    /* SPI LCD使用大端RGB565，ESP32-C3内存为小端。 */
    return (uint16_t)((color << 8) | (color >> 8));
}
