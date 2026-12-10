// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stdint.h>

// Non-blocking iambic keyer. Plain C++ (no Arduino calls) so it can be tested on a PC.
//
// Both iambic modes remember a touch: the other side newly pressed during the
// current element or the gap after it is sent next, even if let go before then.
// Iambic A: nothing more. A side held from before isn't remembered, so releasing a
//           squeeze stops after the current element.
// Iambic B: also remembers the other side when it is simply still held during the
//           element, so releasing a squeeze sends one more (opposite) element.
//           The switchpoint (% of a dit, 0 = standard B) is how far into an element
//           that starts to count: a side let go a moment late, before the
//           switchpoint, adds nothing. Past the element's length B behaves like A.
// Straight: the dit input keys the tone directly (the caller picks the contact: tip, or ring when swapped).
enum class KeyerMode : uint8_t { IambicA, IambicB, Straight };

class Keyer {
 public:
  void setWpm(uint8_t wpm);
  uint8_t wpm() const { return wpm_; }
  uint32_t ditMs() const { return dit_ms_; }

  void setMode(KeyerMode m);
  KeyerMode mode() const { return mode_; }

  // Iambic B only: 0-100, % of a dit into each element before a held other side counts.
  void setSwitchPct(uint8_t pct) { switch_pct_ = pct > 100 ? 100 : pct; }
  uint8_t switchPct() const { return switch_pct_; }

  // Call every loop with debounced paddle states (true = pressed).
  // Returns true while the tone should be on.
  bool update(uint32_t now_ms, bool dit, bool dah);

 private:
  enum class El : uint8_t { None, Dit, Dah };
  enum class St : uint8_t { Idle, Mark, Gap };

  void start(El e, uint32_t at_ms);
  void latch(bool dit, bool dah, bool held_counts);
  uint32_t markMs() const { return cur_ == El::Dah ? 3 * dit_ms_ : dit_ms_; }

  KeyerMode mode_ = KeyerMode::IambicB;
  uint8_t wpm_ = 18;
  uint8_t switch_pct_ = 0;
  uint32_t dit_ms_ = 1200 / 18;

  St st_ = St::Idle;
  El cur_ = El::None;
  uint32_t t0_ = 0;          // start of the current mark or gap
  bool dit_mem_ = false, dah_mem_ = false;
  bool dit_was_ = false, dah_was_ = false;  // paddles at the last update (to spot a new press)
};
