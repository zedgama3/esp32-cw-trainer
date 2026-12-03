// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "out.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "ble.h"
#include "driver/usb_serial_jtag.h"
#include "freertos/FreeRTOS.h"

namespace {
char g_buf[1024];
size_t g_n = 0;

void put(const char* s, size_t len) {
  while (len) {
    if (g_n == sizeof(g_buf)) outFlush();
    size_t k = sizeof(g_buf) - g_n;
    if (k > len) k = len;
    memcpy(g_buf + g_n, s, k);
    g_n += k;
    s += k;
    len -= k;
  }
}
}  // namespace

void outInit() {
  usb_serial_jtag_driver_config_t ucfg = {};
  ucfg.tx_buffer_size = 2048;
  ucfg.rx_buffer_size = 256;
  ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&ucfg));
}

void outf(const char* fmt, ...) {
  char tmp[512];
  va_list ap;
  va_start(ap, fmt);
  int len = vsnprintf(tmp, sizeof(tmp), fmt, ap);
  va_end(ap);
  if (len < 0) return;
  put(tmp, (size_t)len < sizeof(tmp) ? (size_t)len : sizeof(tmp) - 1);
}

void outc(char c) { put(&c, 1); }

void outs(const char* s) { put(s, strlen(s)); }

void outFlush() {
  if (!g_n) return;
  // No host reading (powered from a charger, monitor closed): don't wait on USB.
  if (usb_serial_jtag_is_connected()) usb_serial_jtag_write_bytes(g_buf, g_n, pdMS_TO_TICKS(50));
  bleSend(g_buf, g_n);
  g_n = 0;
}

int usbRead(unsigned char* buf, size_t max) { return usb_serial_jtag_read_bytes(buf, max, 0); }
