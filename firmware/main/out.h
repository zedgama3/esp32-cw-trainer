// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
// Console output to every link at once: USB-Serial/JTAG (when a host is
// attached) and BLE (when a phone is subscribed). Buffered; out_flush() sends.
// Console task only (plus app_main before the tasks start).
#include <stddef.h>

void outInit();
void outf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void outc(char c);
void outs(const char* s);
void outFlush();

// Reads command bytes from USB; never blocks.
int usbRead(unsigned char* buf, size_t max);
