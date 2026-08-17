#pragma once

/**
 * @file i2c_scanner.h
 * @brief Arduino Wire 地址扫描和 MPU6050 身份检查。
 */

/**
 * @brief 扫描0x08～0x77，并通过 WHO_AM_I 确认0x68设备是 MPU6050。
 * @return 只有地址0x68应答且寄存器0x75读出0x68时才返回 `true`。
 */
bool i2c_scan_and_identify();
