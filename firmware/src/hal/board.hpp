// Pins of the station: a WT32-SC01 Plus (ESP32-S3, 3.5" ST7796 on an 8-bit
// parallel bus, FT6336 touch), a NAU7802 load cell amplifier on the external
// connector, and an M5Stack Unit NFC (ST25R3916, I2C, no interrupt line).
#pragma once

#include <cstdint>

namespace pss::board {

// Display, ST7796 on the 8-bit bus.
constexpr int lcd_wr = 47;
constexpr int lcd_rs = 0;
constexpr int lcd_rst = 4;
constexpr int lcd_bl = 45;
constexpr int lcd_d[8] = {9, 46, 3, 8, 18, 17, 16, 15};
constexpr std::uint32_t lcd_write_hz = 40000000;
constexpr int width = 480;
constexpr int height = 320;

// Touch, on a software I2C bus: the two hardware buses serve the scale and
// the NFC reader.
constexpr int touch_sda = 6;
constexpr int touch_scl = 5;
constexpr int touch_int = 7;
constexpr std::uint8_t touch_addr = 0x38;

// NAU7802 on Wire (I2C0).
constexpr int scale_sda = 10;
constexpr int scale_scl = 11;

// ST25R3916 on Wire1 (I2C1), polled.
constexpr int nfc_sda = 13;
constexpr int nfc_scl = 14;
constexpr std::uint8_t nfc_addr = 0x50;
constexpr std::uint32_t nfc_i2c_hz = 100000;

}  // namespace pss::board
