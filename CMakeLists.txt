# ESP-IDF 工程的根 CMakeLists.txt。
#
# 初学者可以把它理解为“整个工程的入口”：idf.py 会先读取这里，再由
# project.cmake 查找 main/ 等组件目录。业务源文件不要列在这里，而应列在
# 对应组件（本项目是 main/CMakeLists.txt）的 idf_component_register 中。
cmake_minimum_required(VERSION 3.16)

# 本项目固定使用 ESP32-C3，避免首次配置时误选为其他 ESP32 目标。
set(IDF_TARGET "esp32c3")

# IDF_PATH 由 ESP-IDF 的 export.sh/export.ps1 设置。下面这行导入官方构建系统；
# 如果直接运行 cmake 而没有先进入 ESP-IDF 环境，通常会在这里报错。
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# 工程名会出现在启动日志和 build 目录生成的产物名称中。
project(digital_level_lesson)
