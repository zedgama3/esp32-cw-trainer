// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "randkey.h"

#include <stdio.h>
#include <string.h>

#include "morse.h"

namespace {

const int kMaxEl = 8;  // the longest pattern (<HH>)

// What one paddle side must do around one element.
//   down: pressed by `a` at the latest. Pressed before `tap`, it must stay down
//         until `b`; pressed at or after `tap` it is a new touch, which the keyer
//         remembers, so it can be let go after kMinPress.
//   up:   released by `a` at the latest, and not pressed again before `b`.
struct Req {
  bool down;
  int32_t a, b, tap;
};

const int32_t kNever = INT32_MAX;

}  // namespace

uint32_t RandomKeying::rnd() {
  seed_ = seed_ * 1664525u + 1013904223u;
  return seed_ >> 8;
}

int32_t RandomKeying::pick(int32_t lo, int32_t hi, const char* text) {
  int32_t w = hi - lo;
  if (text && w < tight_ms_) {
    tight_ms_ = (uint16_t)w;
    snprintf(tight_text_, sizeof(tight_text_), "%s", text);
  }
  return lo + (int32_t)(rnd() % (uint32_t)(w + 1));
}

void RandomKeying::begin(uint32_t seed, uint8_t wpm, uint8_t switch_pct) {
  seed_ = seed ? seed : 1;
  if (wpm < 1) wpm = 1;
  dit_ = 1200 / wpm;
  sp_ = dit_ * (switch_pct > 100 ? 100 : switch_pct) / 100;
  count_ = morseCount();
  if (count_ > sizeof(order_)) count_ = sizeof(order_);
  pos_ = count_;  // shuffled on the first next()
  chars_ = 0;
  tight_ms_ = 0xFFFF;
  tight_text_[0] = 0;
}

// Plans one character whose first element starts (first press lands) at t0.
//
// Element i starts at s[i]; the keyer decides what follows it at c[i], one dit
// after its tone ends (c[i] = s[i+1]). With X the side of element i and Y the
// other side, Iambic B gives:
//   next is X again:  X down at c[i];  Y clear during the element
//   next is Y:        Y touched during the element (X doesn't matter)
//   nothing follows:  X up at c[i];    Y clear during the element
// "Touched" = newly pressed between s[i] and c[i], or held at some moment from
// the switchpoint (s[i] + sp) to c[i]. "Clear" = neither. Each side's needs are
// independent, so each side gets the fewest presses that meet its own.
bool RandomKeying::plan(const char* pat, const char* text, int32_t t0, StPress* out, int max, int* n, int32_t* mark_end) {
  const int32_t m = kMargin;
  int len = (int)strlen(pat);
  if (len < 1 || len > kMaxEl) return false;
  int32_t s[kMaxEl], c[kMaxEl];
  int32_t t = t0;
  for (int i = 0; i < len; i++) {
    s[i] = t;
    t += (pat[i] == '-' ? 3 : 1) * dit_ + dit_;
    c[i] = t;
  }
  *mark_end = c[len - 1] - dit_;

  for (int side = 0; side < 2; side++) {
    Req r[2 * kMaxEl];
    int k = 0;
    for (int i = 0; i < len; i++) {
      int x = pat[i] == '-' ? 1 : 0;
      int nx = i + 1 < len ? (pat[i + 1] == '-' ? 1 : 0) : -1;
      if (side == x) {
        if (i == 0) r[k++] = {true, t0, t0 + kMinPress, kNever};         // the press that starts the character
        if (nx == x) r[k++] = {true, c[i] - m, c[i] + m, kNever};        // held at the cutoff: repeats
        else if (nx < 0) r[k++] = {false, c[i] - m, c[i] + m, 0};        // let go before the last cutoff
      } else {
        if (nx == side) r[k++] = {true, c[i] - m, s[i] + sp_ + m, s[i] + m};  // touched: sent next
        else r[k++] = {false, s[i] + sp_ - m, c[i] + m, 0};                   // clear
      }
    }

    bool starts = (pat[0] == '-' ? 1 : 0) == side;
    int32_t earliest = t0 + m;  // the other side must not land first
    int j = 0;
    while (j < k) {
      if (!r[j].down) {
        if (r[j].b > earliest) earliest = r[j].b;
        j++;
        continue;
      }
      int g = j;  // last of this run of "down" needs: one press covers them all
      while (g + 1 < k && r[g + 1].down) g++;
      if (g + 1 >= k) return false;  // every character ends with both sides up
      int32_t on;
      if (starts && j == 0) {
        on = t0;
      } else {
        if (earliest > r[j].a) return false;
        on = pick(earliest, r[j].a, text);
      }
      int32_t lo = on + kMinPress;
      for (int q = j; q <= g; q++) {
        int32_t need = on >= r[q].tap ? on + kMinPress : r[q].b;
        if (need > lo) lo = need;
      }
      if (lo > r[g + 1].a) return false;
      int32_t off = pick(lo, r[g + 1].a, text);
      if (*n >= max) return false;
      out[(*n)++] = {(uint32_t)on, (uint32_t)off, (uint8_t)side};
      j = g + 1;
    }
  }
  return true;
}

int RandomKeying::next(StPress* out, int max, char* text, size_t text_size, uint32_t* end_ms) {
  int n = 0;
  int32_t t0 = 0, mark_end = 0;
  size_t used = 0;
  if (text_size) text[0] = 0;
  for (int i = 0; i < kGroup; i++) {
    if (pos_ >= count_) {  // a fresh shuffle of the whole table
      for (size_t a = 0; a < count_; a++) order_[a] = (uint8_t)a;
      for (size_t a = count_; a > 1; a--) {
        size_t b = rnd() % a;
        uint8_t tmp = order_[a - 1];
        order_[a - 1] = order_[b];
        order_[b] = tmp;
      }
      pos_ = 0;
    }
    const char* tx = morseTextAt(order_[pos_]);
    size_t tl = strlen(tx);
    if (used + tl + 1 > text_size) break;  // doesn't fit: it starts the next group
    if (!plan(morsePatternAt(order_[pos_]), tx, t0, out, max, &n, &mark_end)) return -1;
    memcpy(text + used, tx, tl + 1);
    used += tl;
    pos_++;
    chars_++;
    // Letter gap, tone off to tone on: 2.6 to 4 dits (3 is ideal; the decoder
    // splits letters above about 2 and starts a new word past 4.6).
    t0 = mark_end + pick(dit_ * 26 / 10, dit_ * 4, nullptr);  // not a keyer window: left out of tightMs()
  }
  if (end_ms) *end_ms = (uint32_t)mark_end;
  return n;
}
