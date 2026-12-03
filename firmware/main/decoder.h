// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stddef.h>
#include <stdint.h>

// CW decoder. Feed it the key state (the tone on/off) every loop; it reports
// characters and words with a per-character confidence. Plain C++ so it can be
// tested on a PC.
//
// Confidence (0..1) for a character is the worst of:
//   - each mark: how cleanly it fits "dit" or "dah" (0 = right on the threshold)
//   - each gap inside the character: how clearly it was an element gap
//   - the gap before the character: how clearly it was a character gap and not
//     an element gap (a run-together boundary lowers the next character)
// Unknown patterns decode as "*" with confidence 0.
// Prosigns decode as "<AR>", "<KN>", "<SK>", "<BT>", "<BK>", "<AS>", "<HH>".
// Every byte of a multi-byte output gets the same confidence, so `conf` lines up
// with `text` byte for byte.
//
// Timing:
//   fixed    (iambic keyer): marks are exact, dit length = the keyer's.
//   adaptive (straight key): dit/dah lengths are learned from the last 16 marks.
// Gaps are judged against the current dit length: char gap > sqrt(3) dits,
// word gap > sqrt(21) dits (the log-midpoints between 1/3 and 3/7 dits).
// Gap scale k (Farnsworth sending): letter and word gaps are expected k times
// longer. The word threshold becomes k*sqrt(21) dits and gap_before is reported
// in stretched dits (ms / (dit*k)), so 3 is always the target letter gap.
// Element gaps (inside a letter) and the char threshold are not stretched.
class CwDecoder {
 public:
  static const size_t kMaxText = 48;

  struct Word {
    char text[kMaxText + 1];
    float conf[kMaxText];
    size_t len;
    float wpm;     // from the dit length
    float ratio;   // dah length / dit length
  };
  struct Char {
    const char* text;     // "K", "<KN>", or "*" if unknown
    const char* pattern;  // ".-", "-.-.", ... as sent (valid only during the callback)
    float conf;
    float gap_before;     // gap before this character, in dits; -1 if none seen
  };
  typedef void (*CharFn)(const Char& c);
  typedef void (*WordFn)(const Word& w);

  void begin(CharFn on_char, WordFn on_word);
  void setTiming(float dit_ms, bool adaptive);
  void setGapScale(float k) { gap_k_ = k < 1 ? 1 : k; }
  float gapScale() const { return gap_k_; }
  void update(uint32_t now_ms, bool key_down);

  float ditMs() const { return dit_ms_; }
  float wpm() const { return 1200.0f / dit_ms_; }
  float ratio() const { return dah_ms_ / dit_ms_; }

 private:
  static const uint8_t kMaxPat = 8;
  static const uint8_t kHist = 16;

  void onMark(float ms);
  void onSpace(float ms);
  void emitChar();
  void emitWord();
  void learn(float ms);

  CharFn on_char_ = nullptr;
  WordFn on_word_ = nullptr;

  bool adaptive_ = false;
  bool down_ = false;
  bool active_ = false;      // seen at least one edge
  uint32_t edge_ = 0;
  float dit_ms_ = 1200.0f / 18;
  float gap_k_ = 1;          // Farnsworth gap stretch for sending
  float dah_ms_ = 3 * 1200.0f / 18;

  char pat_[kMaxPat + 1] = {0};
  uint8_t pat_len_ = 0;
  bool pat_overflow_ = false;
  bool pat_all_dits_ = true;
  float pat_conf_ = 1;
  float next_conf_ = 1;      // confidence of the gap that starts the next char
  float gap_before_ms_ = -1; // length of the gap that starts the next char

  Word word_ = {};

  float hist_[kHist] = {0};
  uint8_t hist_n_ = 0, hist_i_ = 0;
};
