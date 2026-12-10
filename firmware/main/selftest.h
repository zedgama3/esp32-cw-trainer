// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stddef.h>
#include <stdint.h>

// Self-test scripts: scripted paddle presses with known timing and the text the
// keyer + decoder must produce from them. Plain C++ so the desktop tests can run
// every case through the same Debounce -> Keyer -> CwDecoder pipeline the board
// uses. On the board the script is played by pulling the paddle pins low (open
// drain, exactly like the paddle shorting a contact to ground), so a pass means
// the whole path from the pin onward behaves like the tested model.
//
// Times are ms from the script start. A press is [on, off) on one paddle
// (logical: 0 = dit, 1 = dah; swap is ignored during the test).

struct StPress {
  uint32_t on, off;
  uint8_t paddle;
};

struct StCase {
  const char* id;      // short label
  const char* title;   // what it shows, in plain words
  char mode;           // 'A', 'B', 'S'
  uint8_t wpm;
  const char* expect;  // decoded text (a space = a word gap)
  uint8_t sp = 0;      // Iambic B switchpoint, % of a dit (0 = standard B)
};

namespace selftest {

static const int kMaxPress = 160;

int count();
const StCase& info(int i);

// Builds case i into out[]. Returns the number of presses; *end_ms = the last release.
int build(int i, StPress* out, int max, uint32_t* end_ms);

// Paddle levels at time t.
void levels(const StPress* p, int n, uint32_t t, bool* dit, bool* dah);

}  // namespace selftest
