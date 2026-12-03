// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stdint.h>

// Lockout debounce: an edge is accepted immediately (no added sidetone latency),
// then further changes are ignored for `ms` so contact bounce can't retrigger.
class Debounce {
 public:
  explicit Debounce(uint32_t ms) : ms_(ms) {}

  // raw: true = pressed. Returns the debounced state.
  bool update(bool raw, uint32_t now_ms) {
    if (raw != stable_ && now_ms - changed_ >= ms_) {
      stable_ = raw;
      changed_ = now_ms;
    } else if (raw != last_raw_ && bounces_ < 255) {
      bounces_++;  // a change the lockout swallowed: contact chatter
    }
    last_raw_ = raw;
    return stable_;
  }

  // Raw changes ignored since the last call (chatter), then resets the count.
  uint8_t takeBounces() { uint8_t b = bounces_; bounces_ = 0; return b; }

 private:
  uint32_t ms_;
  uint32_t changed_ = 0;
  bool stable_ = false;
  bool last_raw_ = false;
  uint8_t bounces_ = 0;
};
