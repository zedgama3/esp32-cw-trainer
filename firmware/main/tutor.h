// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stddef.h>
#include <stdint.h>

// Echo tutor. Plain C++.
//
// Letters are introduced in Koch order, two to start. Each round the tutor plays
// a target (the ESP32 sends it as Morse), then listens while you send it back,
// and scores the letters and the gaps between them.
//   - A new letter is first played alone a few times.
//   - Then groups of `group` letters, picked from the letters learned so far
//     (the newest letter comes up more often).
//   - 9 of the last 10 groups right -> the next letter is added.
//   - A wrong attempt is replayed once, then the tutor moves on.
// Spacing: a gap between letters should be about 3 dits. Under sqrt(3) dits the
// decoder merges the letters; under 2.5 dits the tutor warns that it's short.
class Tutor {
 public:
  typedef void (*PrintFn)(const char* s);
  typedef void (*PlayFn)(const char* text);

  static const char kKochOrder[];
  static int maxLevel();

  void begin(PrintFn print, PlayFn play, uint32_t seed);

  void setLevel(int n);            // letters known, 2..maxLevel()
  int level() const { return level_; }
  void setGroup(int g);            // letters per group, 1..kMaxGroup
  int group() const { return group_; }

  bool active() const { return st_ != St::Off; }
  void start(uint32_t now_ms);
  void stop();
  void replay(uint32_t now_ms);
  void skip(uint32_t now_ms);

  // Events
  void onPlayDone(uint32_t now_ms);
  void onChar(const char* text, const char* pattern, float gap_dits, uint32_t now_ms);
  void update(uint32_t now_ms);

  static const int kMaxGroup = 5;

  // What a screen needs to draw the round (the serial text is unchanged).
  enum class Phase : uint8_t { Off, Playing, Listening, Result };
  Phase phase() const;
  const char* target() const { return target_; }      // letters to send back
  int sentCount() const { return sent_n_; }
  const char* sentText(int i) const { return sent_[i].text; }
  bool lastOk() const { return last_ok_; }             // Result: the round was right
  const char* note() const { return note_; }           // short message for the round ("Try again", ...)
  int recentGood() const;
  int recentTotal() const { return res_n_; }
  uint16_t rev() const { return rev_; }                // changes whenever any of the above may have

 private:
  enum class St : uint8_t { Off, Playing, Listening, Pause };
  struct Sent { char text[6]; char pat[10]; float gap; };
  static const int kMaxSent = 12;
  static const int kWindow = 10;

  void printf_(const char* fmt, ...);
  uint32_t rand_();
  void introduce();
  void nextTarget(uint32_t now);
  void playTarget();
  void judge(uint32_t now);

  PrintFn print_ = nullptr;
  PlayFn play_ = nullptr;
  uint32_t rng_ = 1;

  int level_ = 2, group_ = 2;
  St st_ = St::Off;

  char target_[kMaxGroup + 1] = {0};
  int n_ = 0;
  bool is_intro_ = false;
  int intro_left_ = 0;
  int fails_ = 0;
  bool retry_ = false;

  Sent sent_[kMaxSent];
  int sent_n_ = 0;
  uint32_t listen_t_ = 0, last_t_ = 0, pause_until_ = 0;
  bool nudged_ = false;

  bool res_[kWindow] = {false};
  int res_n_ = 0, res_i_ = 0;

  void setNote(const char* s);
  bool last_ok_ = false;
  bool new_letter_ = false, retry_shown_ = false;
  char note_[40] = {0};
  uint16_t rev_ = 0;
};
