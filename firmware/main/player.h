// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stddef.h>
#include <stdint.h>

// Plays text as Morse, non-blocking. Plain C++.
// Call update() every loop; it returns true while the tone should be on.
//
// Farnsworth: characters are sent at char_wpm, with the gaps between
// characters and words stretched so the overall speed is eff_wpm (ARRL formula).
// If eff_wpm >= char_wpm, spacing is standard (3 and 7 dits).
// Prosigns can be written "<KN>", "<SK>", ... Unknown characters are skipped.
// Farnsworth spacing as a multiple of standard spacing: the stretched letter gap
// divided by 3 dits (word gaps stretch by the same factor). 1 = no Farnsworth.
float farnsworthGapScale(float char_wpm, float eff_wpm);

class MorsePlayer {
 public:
  static const size_t kMaxText = 96;

  void start(const char* text, uint32_t now_ms, float char_wpm, float eff_wpm);
  void stop() { busy_ = false; on_ = false; }
  bool update(uint32_t now_ms);
  bool busy() const { return busy_; }

  float ditMs() const { return dit_; }
  float charGapMs() const { return char_gap_; }
  float wordGapMs() const { return word_gap_; }

 private:
  bool loadNext();   // next character's pattern -> pat_; false at the end
  void advance();

  char text_[kMaxText + 1] = {0};
  size_t pos_ = 0;
  const char* pat_ = nullptr;
  size_t elem_ = 0;
  bool word_ = false;      // a space came before the loaded character

  bool busy_ = false, on_ = false;
  uint32_t start_ = 0;
  float next_ = 0;         // ms after start_ when the current mark/gap ends
  float dit_ = 60, char_gap_ = 180, word_gap_ = 420;
};
