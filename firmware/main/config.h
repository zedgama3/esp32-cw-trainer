// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
// Pins and tunables. Board: ESP32-C6 Super Mini (C6FH4, 4 MB flash in the chip).

// ---- Pins ----
// If dit and dah come out reversed, swap these two (or type "x" in the monitor).
#define PIN_DIT     2   // jack tip,  INPUT_PULLUP, active LOW
#define PIN_DAH     3   // jack ring, INPUT_PULLUP, active LOW
#define PIN_BUZZER 18   // passive piezo, other leg to GND (GPIO10 is not broken out on the Super Mini)

// ---- Defaults (overridden by values saved in NVS) ----
#define DEFAULT_WPM        18   // keyer speed and playback character speed
#define DEFAULT_PITCH_HZ  600
#define DEFAULT_MODE      'B'   // 'A' = Iambic A, 'B' = Iambic B, 'S' = straight key (tip only)
#define DEFAULT_FARNSWORTH 8    // overall playback WPM for the tutor (0 = off)

// ---- Limits ----
#define MIN_WPM      5
#define MAX_WPM     40
#define MIN_PITCH  200   // LEDC floor is ~153 Hz (40 MHz XTAL, 8-bit, divider <= 1023)
#define MAX_PITCH 2000

// ---- Misc ----
#define DEBOUNCE_MS      5     // lockout after each accepted edge
#define LEDC_RES_BITS    8     // sidetone PWM resolution; 50% duty = square wave
#define KEYER_PRIORITY  10     // FreeRTOS priority of the 1 ms keyer task
#define BLE_NAME "CW Trainer"  // Bluetooth name the phone sees; the page only lists names starting "CW Trainer"
