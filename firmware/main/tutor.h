// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stddef.h>
#include <stdint.h>

// Tutor. Plain C++.
//
// Letters are introduced in Koch order, two to start. Each round the tutor shows
// a target (letters), listens while you send it, and scores the letters and the
// gaps between them. Help fades as you learn:
//   - A new letter is played for you (the ESP32 sends it as Morse) the first time
//     it comes up, with its rhythm shown. It then comes up alone a few times.
//   - After that nothing is played or hinted at first. If you send nothing, the
//     rhythm (the hint) appears after a delay, and later still the sound. The
//     delay grows with how well you know the weakest letter in the group
//     (know(), 0..5: up when right with no help, down when wrong or played).
//   - At your own pace (setOwnPace) nothing is timed: help comes only when asked
//     for (help()) or after a miss, and a half-sent answer waits for you.
//   - Groups of `group` letters are picked from the letters learned so far (the
//     newest letter comes up more often).
//   - 9 of the last 10 first attempts right with no help -> the next letter is added.
//   - A miss never moves on to something else. The same letters come back, easier
//     each time: with the rhythm shown, then also played; a group missed three
//     times drops to the one letter that went wrong, then returns to the group.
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
  void help(uint32_t now_ms);      // clears what you've sent and shows the rhythm; again -> plays it

  // false (default): hints and the sound come on a timer when you send nothing.
  // true: your own pace. Nothing is timed; help comes only from help() or after a miss.
  void setOwnPace(bool on) { own_pace_ = on; }
  bool ownPace() const { return own_pace_; }
  void skip(uint32_t now_ms);

  // Events
  void onPlayDone(uint32_t now_ms);
  void onChar(const char* text, const char* pattern, float gap_dits, uint32_t now_ms);
  void update(uint32_t now_ms);

  static const int kMaxGroup = 5;

  // How well each letter is known, by position in kKochOrder (0..5). Kept by the caller across restarts.
  static const int kMaxLetters = 48;
  int know(int i) const;
  void setKnow(int i, int v);

  // What a screen needs to draw the round (the serial text is unchanged).
  enum class Phase : uint8_t { Off, Playing, Listening, Result };
  Phase phase() const;
  const char* target() const { return target_; }      // letters to send back
  int sentCount() const { return sent_n_; }
  const char* sentText(int i) const { return sent_[i].text; }
  bool lastOk() const { return last_ok_; }             // Result: the round was right
  const char* note() const { return note_; }           // short message for the round ("Try again", ...)
  bool hintShown() const { return hint_; }             // the rhythm is being shown for this attempt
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
  static int indexOf(char c);
  int targetElements() const;
  int sentElements() const;
  void beginAttempt(uint32_t now, bool hint_now, bool sound_now, const char* note);
  void playSound();
  void printHint();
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

  Sent sent_[kMaxSent];
  int sent_n_ = 0;
  uint32_t listen_t_ = 0, last_t_ = 0, pause_until_ = 0;
  uint32_t hint_delay_ = 0;
  bool hint_ = false;
  int sounds_ = 0;
  bool first_try_ = true, intro_sound_ = false;
  enum class Next : uint8_t { Target, Retry, Drill, Regroup };  // what follows the pause after a result
  Next next_ = Next::Target;
  bool own_pace_ = false;
  bool drill_ = false;                 // practising one letter of a missed group
  char drill_c_ = 0;
  char group_save_[kMaxGroup + 1] = {0};
  uint8_t know_[kMaxLetters] = {0};

  bool res_[kWindow] = {false};
  int res_n_ = 0, res_i_ = 0;

  void setNote(const char* s);
  bool last_ok_ = false;
  char note_[40] = {0};
  uint16_t rev_ = 0;
};
