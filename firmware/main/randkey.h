// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "selftest.h"

// Random Iambic B sending, for the random test (`z b <seconds>` and the desktop
// tests). Plain C++.
//
// Every character of the Morse table is sent, in shuffled order, in groups of a
// few characters. Each is keyed the way an efficient Iambic B hand would, with
// the fewest paddle movements: one side held for repeats, both for alternation,
// and let go early wherever B's memory finishes the letter (C is one squeeze,
// released during the second dah).
//
// The keyer's rules give every press and release a window: the earliest and
// latest moment that still produces the intended element. Each time is drawn at
// random from its whole window, less kMargin at both ends (debounce, the pin's
// rise time, the 1 ms tick). So any timing here is correct sending, and a
// character that comes out wrong is a fault in the keyer or decoder, or a board
// that fell behind. The same seed, speed and switchpoint give the same presses
// everywhere.
class RandomKeying {
 public:
  static const int kGroup = 5;        // characters per group
  static const int kMargin = 6;       // ms kept clear of each window's ends
  static const int kMinPress = 12;    // ms: shortest press (longer than the debounce lockout)
  static const size_t kTextMax = 24;  // group text with its 0 (a prosign is up to 4 characters)

  void begin(uint32_t seed, uint8_t wpm, uint8_t switch_pct);

  // Builds the next group into out[]. Times are ms from the group's first press.
  // text = what it should decode as; *end_ms = when its last tone ends.
  // Returns the number of presses, or -1 if it couldn't be built (a bug: report it).
  int next(StPress* out, int max, char* text, size_t text_size, uint32_t* end_ms);

  uint32_t chars() const { return chars_; }           // characters built so far
  // The narrowest window drawn from so far (after the margins), and its character.
  uint16_t tightMs() const { return tight_ms_; }
  const char* tightText() const { return tight_text_; }

 private:
  bool plan(const char* pat, const char* text, int32_t t0, StPress* out, int max, int* n, int32_t* mark_end);
  uint32_t rnd();
  int32_t pick(int32_t lo, int32_t hi, const char* text);

  uint32_t seed_ = 1;
  int32_t dit_ = 60, sp_ = 0;
  uint8_t order_[80];
  size_t count_ = 0, pos_ = 0;
  uint32_t chars_ = 0;
  uint16_t tight_ms_ = 0xFFFF;
  char tight_text_[8] = "";
};
