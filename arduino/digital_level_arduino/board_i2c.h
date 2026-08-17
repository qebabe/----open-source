#pragma once

/**
 * @file board_i2c.h
 * @brief Arduino Wire 总线初始化接口。
 */

/**
 * @brief 初始化 GPIO8/GPIO9 上的400kHz Arduino `Wire` I2C总线。
 * @return 总线已可用时返回 `true`，初始化失败返回 `false`。
 *
 * @note 该函数是幂等的：初始化成功后再次调用不会重置总线。
 */
bool board_i2c_init();
