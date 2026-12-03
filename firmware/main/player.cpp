// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "player.h"

#include <string.h>

#include "morse.h"

void MorsePlayer::start(const char* text, uint32_t now, float char_wpm, float eff_wpm) {
  strncpy(text_, text, kMaxText);
  text_[kMaxText] = 0;
  pos_ = 0;
  on_ = false;
  start_ = now;
  next_ = 0;

  dit_ = 1200.0f / char_wpm;
  float k = farnsworthGapScale(char_wpm, eff_wpm);
  char_gap_ = 3 * dit_ * k;
  word_gap_ = 7 * dit_ * k;
  busy_ = loadNext();
}

bool MorsePlayer::loadNext() {
  word_ = false;
  while (text_[pos_]) {
    if (text_[pos_] == ' ') {
      word_ = true;
      pos_++;
      continue;
    }
    size_t used;
    const char* p = morseFromText(text_ + pos_, &used);
    pos_ += used;
    if (p) {
      pat_ = p;
      elem_ = 0;
      return true;
    }
  }
  return false;
}

void MorsePlayer::advance() {
  if (on_) {                       // a mark just ended
    on_ = false;
    elem_++;
    if (pat_[elem_]) {
      next_ += dit_;               // element gap
    } else if (loadNext()) {
      next_ += word_ ? word_gap_ : char_gap_;
    } else {
      busy_ = false;
    }
  } else {                         // a gap just ended: start the next mark
    on_ = true;
    next_ += pat_[elem_] == '-' ? 3 * dit_ : dit_;
  }
}

bool MorsePlayer::update(uint32_t now) {
  float t = (float)(now - start_);
  while (busy_ && t >= next_) advance();
  return busy_ && on_;
}

float farnsworthGapScale(float char_wpm, float eff_wpm) {
  if (!(eff_wpm > 0 && eff_wpm < char_wpm)) return 1.0f;
  // ARRL Farnsworth: total extra delay per PARIS word, split 3:7 over 19 units.
  // Letter gap = 3*ta/19 ms; word gap = 7*ta/19 ms (the 3:7 ratio is kept).
  float ta = (60.0f * char_wpm - 37.2f * eff_wpm) / (char_wpm * eff_wpm) * 1000.0f;
  float dit = 1200.0f / char_wpm;
  return (3 * ta / 19) / (3 * dit);
}
