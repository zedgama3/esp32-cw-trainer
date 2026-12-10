// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
// Pins and tunables. The board follows the chip the build targets:
//   esp32c6 -> ESP32-C6 Super Mini (C6FH4, 4 MB flash in the chip)
//   esp32s3 -> Waveshare ESP32-S3-Touch-LCD-1.69 V2 (the "watch": screen, touch, buzzer and charger on board)
// Desktop tests define neither and get the C6 values.

// ---- Pins ----
// If dit and dah come out reversed, swap these two (or type "x" in the monitor).
#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define BOARD_NAME "Waveshare ESP32-S3-Touch-LCD-1.69 V2"
#define PIN_DIT     2   // test pad TP8 -> jack tip,  INPUT_PULLUP, active LOW
#define PIN_DAH     3   // test pad TP9 -> jack ring, INPUT_PULLUP, active LOW
#define PIN_BUZZER 42   // on-board passive buzzer through a transistor; must idle LOW or it draws current and heats the board
#define PIN_SYS_EN 41   // power latch: held HIGH so the board stays on after the PWR button is let go (on battery)
#define PIN_PWR_BTN 40  // SYS_OUT: the PWR button, LOW while pressed
#define PIN_BAT_ADC  1  // battery voltage through a 200K/100K divider (a third of it reaches the pin)
#define BAT_DIVIDER  3
#define BOARD_HAS_SCREEN 1  // ui.cpp: ST7789V2 240x280 + CST816T touch
#define PIN_LCD_DC   4
#define PIN_LCD_CS   5
#define PIN_LCD_SCL  6
#define PIN_LCD_SDA  7
#define PIN_LCD_RST  8
#define PIN_LCD_BL  15  // backlight, HIGH = on; held off until the first frame is drawn
#define PIN_I2C_SCL 10  // touch (0x15); also the clock and motion sensor
#define PIN_I2C_SDA 11
#define PIN_TP_RST  13
#else
#define BOARD_NAME "ESP32-C6 Super Mini"
#define PIN_DIT     2   // jack tip,  INPUT_PULLUP, active LOW
#define PIN_DAH     3   // jack ring, INPUT_PULLUP, active LOW
#define PIN_BUZZER 18   // passive piezo, other leg to GND (GPIO10 is not broken out on the Super Mini)
#endif

// ---- Defaults (overridden by values saved in NVS) ----
#define DEFAULT_WPM        18   // keyer speed and playback character speed
#define DEFAULT_PITCH_HZ  600
#define DEFAULT_MODE      'B'   // 'A' = Iambic A, 'B' = Iambic B, 'S' = straight key (tip only)
#define DEFAULT_FARNSWORTH 8    // overall playback WPM for the tutor (0 = off)
#define DEFAULT_SLEEP_MIN  5    // the watch: minutes without use before it turns itself off (0 = never)

// ---- Limits ----
#define MIN_WPM      5
#define MAX_WPM     40
#define MIN_PITCH  200   // LEDC floor is ~153 Hz (40 MHz XTAL, 8-bit, divider <= 1023)
#define MAX_PITCH 2000
#define MAX_SLEEP_MIN 60

// ---- Misc ----
#define DEBOUNCE_MS      5     // lockout after each accepted edge
#define PWR_HOLD_MS   1500     // the watch: hold PWR this long to turn it off
#define BAT_READ_MS   2000     // the watch: how often the battery voltage is read
#define BAT_LOW_PCT     15     // the watch: the battery indicator turns red at or under this
#define SCREEN_OFF_MS 60000    // the watch: the screen goes dark after this long without use, or half the sleep time if that's sooner
#define LEDC_RES_BITS    8     // sidetone PWM resolution; 50% duty = square wave
#define KEYER_PRIORITY  10     // FreeRTOS priority of the 1 ms keyer task
#define BLE_NAME "CW Trainer"  // Bluetooth name the phone sees; the page only lists names starting "CW Trainer"
