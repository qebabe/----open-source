# main 是 ESP-IDF 自动识别的应用组件。idf_component_register 告诉构建系统：
# 1. SRCS 中的每个 .c 都要参与编译；
# 2. INCLUDE_DIRS "." 让 main 目录中的公共头文件可以用 #include "xxx.h" 引入。
#
# 文件按数据流排列：应用入口 -> 板级外设 -> 传感器/算法 -> 显示输出。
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
