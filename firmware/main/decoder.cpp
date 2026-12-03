// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "decoder.h"

#include <math.h>
#include <string.h>

#include "morse.h"

namespace {

const float kLn3 = 1.0986123f;
const float kCharThr = 1.7320508f;   // sqrt(3)
const float kWordThr = 4.5825757f;   // sqrt(21)

float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

// Picks the nearest of n ascending centers (compared in log space) and scores
// how cleanly v fits it: 1 at the center, 0 at the midpoint to the neighbour on
// that side. Past the outermost center the score falls off over a factor of 3,
// except above the top center when open_top is set (e.g. long gaps): then 1.
int classify(float v, const float* c, int n, bool open_top, float* conf) {
  float lv = logf(v < 1 ? 1 : v);
  int best = 0;
  float bd = fabsf(lv - logf(c[0]));
  for (int i = 1; i < n; i++) {
    float d = fabsf(lv - logf(c[i]));
    if (d < bd) { bd = d; best = i; }
  }
  float lc = logf(c[best]);
  float scale;
  if (lv >= lc) {
    if (best + 1 < n) scale = (logf(c[best + 1]) - lc) / 2;
    else if (open_top) { *conf = 1; return best; }
    else scale = kLn3;
  } else {
    scale = best > 0 ? (lc - logf(c[best - 1])) / 2 : kLn3;
  }
  *conf = clamp01(1 - bd / scale);
  return best;
}

}  // namespace

void CwDecoder::begin(CharFn on_char, WordFn on_word) {
  on_char_ = on_char;
  on_word_ = on_word;
}

void CwDecoder::setTiming(float dit_ms, bool adaptive) {
  gap_before_ms_ = -1;
  dit_ms_ = dit_ms;
  dah_ms_ = 3 * dit_ms;
  adaptive_ = adaptive;
  hist_n_ = hist_i_ = 0;
}

void CwDecoder::update(uint32_t now, bool down) {
  if (down != down_) {
    float ms = (float)(now - edge_);
    if (down) {
      if (active_) onSpace(ms);
    } else {
      onMark(ms);
    }
    down_ = down;
    edge_ = now;
    active_ = true;
    return;
  }
  if (!down_ && active_) {
    float ms = (float)(now - edge_);
    if (pat_len_ && ms > dit_ms_ * kCharThr) emitChar();
    if (word_.len && ms > dit_ms_ * gap_k_ * kWordThr) emitWord();
  }
}

void CwDecoder::onMark(float ms) {
  if (adaptive_) learn(ms);
  float centers[2] = {dit_ms_, dah_ms_};
  float c;
  int k = classify(ms, centers, 2, false, &c);
  if (pat_len_ < kMaxPat) pat_[pat_len_++] = k ? '-' : '.';
  else pat_overflow_ = true;
  if (k) pat_all_dits_ = false;
  if (c < pat_conf_) pat_conf_ = c;
}

void CwDecoder::onSpace(float ms) {
  // Only the element-vs-character decision affects character identity, so judge
  // against {1, 3} dits with an open top. Char-vs-word is a separate question.
  float centers[2] = {dit_ms_, 3 * dit_ms_};
  float c;
  classify(ms, centers, 2, true, &c);
  if (pat_len_) {
    if (c < pat_conf_) pat_conf_ = c;   // element gap inside a character
  } else {
    next_conf_ = c;                     // gap that ended the previous character
    gap_before_ms_ = ms;
  }
}

void CwDecoder::emitChar() {
  pat_[pat_len_] = 0;
  const char* out = nullptr;
  if (pat_all_dits_ && (pat_overflow_ || pat_len_ == kMaxPat)) out = "<HH>";  // 8+ dits: error
  else if (!pat_overflow_) out = morseToText(pat_);
  if (!out) out = "*";
  float conf = pat_conf_ < next_conf_ ? pat_conf_ : next_conf_;
  if (out[0] == '*') conf = 0;

  if (on_char_) {
    Char ch;
    ch.text = out;
    ch.pattern = pat_;
    ch.conf = conf;
    ch.gap_before = gap_before_ms_ < 0 ? -1 : gap_before_ms_ / (dit_ms_ * gap_k_);
    on_char_(ch);
  }
  gap_before_ms_ = -1;
  for (const char* p = out; *p && word_.len < kMaxText; p++) {
    word_.text[word_.len] = *p;
    word_.conf[word_.len] = conf;
    word_.len++;
  }

  pat_len_ = 0;
  pat_overflow_ = false;
  pat_all_dits_ = true;
  pat_conf_ = 1;
  next_conf_ = 1;
}

void CwDecoder::emitWord() {
  word_.text[word_.len] = 0;
  word_.wpm = wpm();
  word_.ratio = ratio();
  if (on_word_) on_word_(word_);
  word_.len = 0;
}

// Learn dit/dah lengths from recent marks. If the last marks split cleanly into
// two clusters (largest log gap between sorted values is at least 1.6x), take the
// cluster means. Otherwise nudge whichever estimate the mark is closer to.
void CwDecoder::learn(float ms) {
  hist_[hist_i_] = ms;
  hist_i_ = (hist_i_ + 1) % kHist;
  if (hist_n_ < kHist) hist_n_++;

  if (hist_n_ >= 4) {
    float s[kHist];
    memcpy(s, hist_, sizeof(float) * hist_n_);
    for (int i = 1; i < hist_n_; i++) {          // insertion sort
      float v = s[i];
      int j = i - 1;
      while (j >= 0 && s[j] > v) { s[j + 1] = s[j]; j--; }
      s[j + 1] = v;
    }
    int split = -1;
    float best = 0;
    for (int i = 0; i + 1 < hist_n_; i++) {
      float r = s[i + 1] / (s[i] < 1 ? 1 : s[i]);
      if (r > best) { best = r; split = i; }
    }
    if (best >= 1.6f) {
      float lo = 0, hi = 0;
      for (int i = 0; i <= split; i++) lo += s[i];
      for (int i = split + 1; i < hist_n_; i++) hi += s[i];
      lo /= (split + 1);
      hi /= (hist_n_ - split - 1);
      float r = hi / lo;
      if (r >= 2.0f && r <= 5.0f) {
        dit_ms_ = lo;
        dah_ms_ = hi;
        return;
      }
    }
  }

  // Not bimodal (yet): exponential average toward the nearer class.
  if (ms < sqrtf(dit_ms_ * dah_ms_)) dit_ms_ = 0.8f * dit_ms_ + 0.2f * ms;
  else dah_ms_ = 0.8f * dah_ms_ + 0.2f * ms;
  if (dah_ms_ < 2 * dit_ms_) dah_ms_ = 2 * dit_ms_;
  if (dah_ms_ > 5 * dit_ms_) dah_ms_ = 5 * dit_ms_;
}
