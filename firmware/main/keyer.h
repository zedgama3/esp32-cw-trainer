// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stdint.h>

// Non-blocking iambic keyer. Plain C++ (no Arduino calls) so it can be tested on a PC.
//
// Iambic A: the next element is decided only by the paddles held at the end of the
//           inter-element gap. Releasing a squeeze stops after the current element.
// Iambic B: also remembers an opposite-paddle press made during the current element
//           or gap, so releasing a squeeze sends one more (opposite) element.
// Straight: the dit input keys the tone directly (the caller picks the contact: tip, or ring when swapped).
enum class KeyerMode : uint8_t { IambicA, IambicB, Straight };

class Keyer {
 public:
  void setWpm(uint8_t wpm);
  uint8_t wpm() const { return wpm_; }
  uint32_t ditMs() const { return dit_ms_; }

  void setMode(KeyerMode m);
  KeyerMode mode() const { return mode_; }

  // Call every loop with debounced paddle states (true = pressed).
  // Returns true while the tone should be on.
  bool update(uint32_t now_ms, bool dit, bool dah);

 private:
  enum class El : uint8_t { None, Dit, Dah };
  enum class St : uint8_t { Idle, Mark, Gap };

  void start(El e, uint32_t at_ms);
  void latch(bool dit, bool dah);
  uint32_t markMs() const { return cur_ == El::Dah ? 3 * dit_ms_ : dit_ms_; }

  KeyerMode mode_ = KeyerMode::IambicB;
  uint8_t wpm_ = 18;
  uint32_t dit_ms_ = 1200 / 18;

  St st_ = St::Idle;
  El cur_ = El::None;
  uint32_t t0_ = 0;          // start of the current mark or gap
  bool dit_mem_ = false, dah_mem_ = false;
};
