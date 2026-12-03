// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
// BLE link: the same line-based console as USB, over the Nordic UART Service (NUS)
// UUIDs so generic BLE terminal apps (nRF Connect, Serial Bluetooth Terminal) can
// talk to it as well as the web page (Web Bluetooth).
//
//   Service  6E400001-B5A3-F393-E0A9-E50E24DCCA9E
//   RX       6E400002-...  write / write without response   (phone -> board: commands)
//   TX       6E400003-...  notify                            (board -> phone: output)
//
// One connection at a time. No pairing: anyone in range can connect, like a
// USB cable anyone can plug in.
#include <stddef.h>
#include <stdint.h>

void bleInit(const char* name);

// True while a central is connected and has notifications turned on.
bool bleReady();

// Sends bytes as notifications, split to fit the MTU. Waits (briefly) for buffers
// when the stack is busy; drops the data if nobody is listening. Call from one task.
void bleSend(const char* data, size_t len);

// Reads received bytes (commands); never blocks. Returns the count.
size_t bleRead(uint8_t* buf, size_t max);
