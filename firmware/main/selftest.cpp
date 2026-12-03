// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "selftest.h"

#include <string.h>

#include "morse.h"

namespace {

const StCase kCases[] = {
  {"A clean", "Iambic A, one paddle side at a time, released halfway through each element", 'A', 20, "PARIS"},
  {"B clean", "The same in Iambic B", 'B', 20, "PARIS"},
  {"Contact bounce", "Every press and release chatters for 3 ms; the 5 ms debounce must hide it", 'A', 20, "PARIS"},
  {"Held too long", "K, but the last dah is held 0.3 dit past the keyer's cutoff: an extra dah is added", 'A', 20, "Y"},
  {"Let go too soon (A)", "A: the dah side is tapped during the dit and released before the dah is due. A drops it", 'A', 20, "E"},
  {"Let go too soon (B)", "The same tap in Iambic B: B remembers it and sends the dah", 'B', 20, "A"},
  {"Squeeze, release early (A)", "Squeeze dah first, let go during the second dah: A sends K", 'A', 20, "K"},
  {"Squeeze, release early (B)", "The same squeeze in Iambic B adds one more element: C", 'B', 20, "C"},
  {"Brushed dit during O (A)", "Dah held for O, dit brushed for 30 ms mid-dah: A ignores it", 'A', 20, "O"},
  {"Brushed dit during O (B)", "The same brush in Iambic B: a dit gets added, and the still-held dah follows it (Q)", 'B', 20, "Q"},
  {"Both sides held", "Both paddle sides closed (dit 3 ms first), held for five elements: they alternate into <AR>", 'A', 20, "<AR>"},
  {"Letter gap 1.4 dits", "Two Es with a 1.4-dit gap: too short, they merge into I", 'A', 20, "I"},
  {"Letter gap 2.2 dits", "A rushed but readable gap: two letters", 'A', 20, "EE"},
  {"Letter gap 3 dits", "The ideal letter gap", 'A', 20, "EE"},
  {"Letter gap 5.5 dits", "Past 4.6 dits the gap becomes a word space", 'A', 20, "E E"},
  {"Straight key, clean", "Straight key with perfect timing", 'S', 20, "PARIS"},
  {"Straight key, 20% jitter", "Every mark and gap randomly up to 20% long or short", 'S', 20, "PARIS"},
  {"Straight key, 35% jitter", "Very uneven hand timing that the adaptive decoder still copies", 'S', 20, "PARIS"},
  {"Straight key, short dahs", "Dahs only 2 dits long instead of 3 (the decoder adapts)", 'S', 20, "PARIS"},
  {"Straight key, bounce", "Straight key with 3 ms of contact chatter on every edge", 'S', 20, "PARIS"},
};
const int kCount = sizeof(kCases) / sizeof(kCases[0]);

struct Builder {
  StPress* out;
  int max;
  int n = 0;
  bool overflow = false;

  // Adds a press; merges with an overlapping press of the same paddle.
  void add(uint8_t paddle, float on, float off) {
    uint32_t a = (uint32_t)(on + 0.5f), b = (uint32_t)(off + 0.5f);
    if (b <= a) return;
    for (int i = n - 1; i >= 0; i--) {
      if (out[i].paddle != paddle) continue;
      if (out[i].off >= a) {
        if (b > out[i].off) out[i].off = b;
        return;
      }
      break;
    }
    if (n >= max) { overflow = true; return; }
    out[n++] = {a, b, paddle};
  }

  // Splits every press into chatter: closes, opens 1 ms later for 2 ms, closes
  // again; on release it re-closes for 1 ms after 2 ms. All within the 5 ms lockout.
  // (Gaps are 2 ms because a released pin takes 1-2 ms to rise on the real board.)
  void bounce() {
    int m = n;
    static StPress tmp[selftest::kMaxPress];  // static: keeps it off the keyer task's stack
    int k = 0;
    for (int i = 0; i < m && k + 3 <= selftest::kMaxPress; i++) {
      const StPress& p = out[i];
      if (p.off - p.on < 8) { tmp[k++] = p; continue; }
      tmp[k++] = {p.on, p.on + 1, p.paddle};
      tmp[k++] = {p.on + 3, p.off, p.paddle};
      tmp[k++] = {p.off + 2, p.off + 3, p.paddle};
    }
    if (k > max) { overflow = true; k = max; }
    memcpy(out, tmp, sizeof(StPress) * k);
    n = k;
  }
};

// Sends text the way a single-lever (one side at a time) sender would: each
// element's paddle is pressed `lead` dits before the keyer needs it and released
// `rel` of the way through the element. `hold_last` (dits) holds the last element
// of the last letter that long past the keyer's cutoff (mark end + 1 dit).
// Gaps are in dits from tone off to tone on. Returns the time the last tone ends.
float iambicText(Builder& b, const char* text, float t, float dit, float rel = 0.5f,
                 float lead = 0.5f, float letter_gap = 3, float word_gap = 7, float hold_last = -1) {
  float end = t;
  const char* s = text;
  while (*s) {
    if (*s == ' ') { t += (word_gap - letter_gap) * dit; s++; continue; }
    size_t used;
    const char* p = morseFromText(s, &used);
    s += used;
    if (!p) continue;
    bool last_letter = (*s == 0);
    float e = t;
    size_t len = strlen(p);
    for (size_t i = 0; i < len; i++) {
      float L = (p[i] == '-' ? 3 : 1) * dit;
      float on = i == 0 ? e : e - lead * dit;
      float off = e + rel * L;
      if (last_letter && i + 1 == len && hold_last >= 0) off = e + L + dit + hold_last * dit;
      b.add(p[i] == '-' ? 1 : 0, on, off);
      e += L + dit;
    }
    end = e - dit;
    t = end + letter_gap * dit;
  }
  return end;
}

float jitter(uint32_t& seed, float amount) {
  seed = seed * 1664525u + 1013904223u;
  float u = (float)(seed >> 8) / 16777216.0f;  // 0..1
  return 1 + (2 * u - 1) * amount;
}

// Straight key: the key is paddle 0. Every mark and gap is scaled by a random
// factor within +-jit.
float straightText(Builder& b, const char* text, float t, float dit, float jit, float dah_ratio, uint32_t seed) {
  float end = t;
  const char* s = text;
  while (*s) {
    if (*s == ' ') { t += 4 * dit * jitter(seed, jit); s++; continue; }
    size_t used;
    const char* p = morseFromText(s, &used);
    s += used;
    if (!p) continue;
    for (const char* q = p; *q; q++) {
      float L = (*q == '-' ? dah_ratio : 1) * dit * jitter(seed, jit);
      b.add(0, t, t + L);
      end = t + L;
      t = end + (q[1] ? dit * jitter(seed, jit) : 0);
    }
    t = end + 3 * dit * jitter(seed, jit);
  }
  return end;
}

}  // namespace

namespace selftest {

int count() { return kCount; }

const StCase& info(int i) { return kCases[i < 0 ? 0 : i >= kCount ? kCount - 1 : i]; }

int build(int i, StPress* out, int max, uint32_t* end_ms) {
  Builder b{out, max};
  const StCase& c = info(i);
  const float d = 1200.0f / c.wpm;
  switch (i) {
    case 0: case 1: iambicText(b, "PARIS", 0, d); break;
    case 2: iambicText(b, "PARIS", 0, d); b.bounce(); break;
    case 3: iambicText(b, "K", 0, d, 0.5f, 0.5f, 3, 7, 0.3f); break;
    case 4: case 5:      // dit [0,1); dah tapped 0.3..0.8 dit, decision at 2 dits
      b.add(0, 0, 0.5f * d);
      b.add(1, 0.3f * d, 0.8f * d);
      break;
    case 6: case 7:      // dah [0,3) dit [4,5) dah [6,9): released at 7
      b.add(1, 0, 7 * d);
      b.add(0, 0.5f * d, 7 * d);
      break;
    case 8: case 9:      // dahs at 0, 4, 8; brush at 5..5.5; release at 9.5
      b.add(1, 0, 9.5f * d);
      b.add(0, 5 * d, 5.5f * d);
      break;
    case 10:             // .-.-. starts at 0,2,6,8,12; release during the last dit
      b.add(0, 0, 12.5f * d);
      b.add(1, 3, 12.5f * d);
      break;
    case 11: iambicText(b, "EE", 0, d, 0.5f, 0.5f, 1.4f); break;
    case 12: iambicText(b, "EE", 0, d, 0.5f, 0.5f, 2.2f); break;
    case 13: iambicText(b, "EE", 0, d, 0.5f, 0.5f, 3.0f); break;
    case 14: iambicText(b, "EE", 0, d, 0.5f, 0.5f, 5.5f); break;
    case 15: straightText(b, "PARIS", 0, d, 0, 3, 1); break;
    case 16: straightText(b, "PARIS", 0, d, 0.2f, 3, 7); break;
    case 17: straightText(b, "PARIS", 0, d, 0.35f, 3, 4); break;
    case 18: straightText(b, "PARIS", 0, d, 0, 2, 1); break;
    case 19: straightText(b, "PARIS", 0, d, 0, 3, 1); b.bounce(); break;
  }
  uint32_t end = 0;
  for (int k = 0; k < b.n; k++) if (out[k].off > end) end = out[k].off;
  if (end_ms) *end_ms = end;
  return b.overflow ? -1 : b.n;
}

void levels(const StPress* p, int n, uint32_t t, bool* dit, bool* dah) {
  *dit = *dah = false;
  for (int i = 0; i < n; i++) {
    if (t >= p[i].on && t < p[i].off) {
      if (p[i].paddle) *dah = true;
      else *dit = true;
    }
  }
}

}  // namespace selftest
