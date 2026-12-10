// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "keyer.h"

void Keyer::setWpm(uint8_t wpm) {
  if (wpm < 1) wpm = 1;
  wpm_ = wpm;
  dit_ms_ = 1200 / wpm;
}

void Keyer::setMode(KeyerMode m) {
  mode_ = m;
  st_ = St::Idle;
  cur_ = El::None;
  dit_mem_ = dah_mem_ = false;
}

void Keyer::start(El e, uint32_t at_ms) {
  cur_ = e;
  st_ = St::Mark;
  t0_ = at_ms;
}

void Keyer::latch(bool dit, bool dah, bool held_counts) {
  bool dit_new = dit && !dit_was_, dah_new = dah && !dah_was_;
  if (cur_ == El::Dah && (dit_new || (dit && held_counts))) dit_mem_ = true;
  if (cur_ == El::Dit && (dah_new || (dah && held_counts))) dah_mem_ = true;
}

bool Keyer::update(uint32_t now, bool dit, bool dah) {
  if (mode_ == KeyerMode::Straight) {
    dit_was_ = dit;
    dah_was_ = dah;
    return dit;
  }
  const bool b = (mode_ == KeyerMode::IambicB);

  switch (st_) {
    case St::Idle:
      if (dit) start(El::Dit, now);          // dit wins a squeeze from idle
      else if (dah) start(El::Dah, now);
      break;

    case St::Mark:
      latch(dit, dah, b && now - t0_ >= dit_ms_ * switch_pct_ / 100);
      if (now - t0_ >= markMs()) {
        t0_ += markMs();                     // schedule from the ideal time, no drift
        st_ = St::Gap;
      }
      break;

    case St::Gap:
      latch(dit, dah, b);                    // the gap is always past the switchpoint (at most 1 dit)
      if (now - t0_ >= dit_ms_) {
        bool d = dit || dit_mem_;
        bool h = dah || dah_mem_;
        dit_mem_ = dah_mem_ = false;
        uint32_t at = t0_ + dit_ms_;
        if (d && h)  start(cur_ == El::Dit ? El::Dah : El::Dit, at);  // alternate
        else if (d)  start(El::Dit, at);
        else if (h)  start(El::Dah, at);
        else { st_ = St::Idle; cur_ = El::None; }
      }
      break;
  }
  dit_was_ = dit;
  dah_was_ = dah;
  return st_ == St::Mark;
}
