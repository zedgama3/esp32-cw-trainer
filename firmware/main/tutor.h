// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stddef.h>
#include <stdint.h>

// Tutor. Plain C++.
//
// Letters are introduced in Koch order, two to start. Each round the tutor shows
// a target (letters) and listens while you send it. Nothing is ever marked wrong:
//   - It keeps listening. The moment the last letters you sent are the group, that
//     is the check and a new group follows, however many tries came before.
//   - Every letter of the group sent, but with extras or out of order (hits()):
//     after a second of silence that is a check too, and the same group comes back.
//   - Stuck on a group (three groups' worth of letters, no match) with a letter of
//     it never sent: the tutor drops to that one letter, then brings the group back.
//   - A new letter is played for you (the ESP32 sends it as Morse) the first time
//     it comes up, with its rhythm shown. It then comes up alone a few times.
//   - After that nothing is played or hinted at first. If you send nothing, the
//     rhythm (the hint) appears after a delay, and later still the sound. The
//     delay grows with how well you know the weakest letter in the group
//     (know(), 0..5: up when right first go with no help, down when played).
//     Once you have sent anything for a group it is never played unless you ask
//     (help()); the rhythm appears by itself after a few groups' worth of letters.
//   - At your own pace (setOwnPace) nothing is timed at all.
//   - Stream (setStream): a line of letters (target() then next()). Send the one at
//     the head and it clears at once (clearedCount()), the next becomes the head and
//     another joins the end: no check, no pause, as fast as you like. Anything else
//     sent (two letters run together included) leaves it where it is. Nothing is
//     timed and nothing is ever played (sound is a distraction here): the rhythm
//     appears when asked for (help(), showHint(): the watch asks when the head
//     reaches the end of the screen) and quietly after a few misses. The spaced repetition is the same;
//     the group size is not used; a new letter joins the end of the line and
//     reaches the head with its rhythm showing. streamMs() is how long a screen should take
//     to move the line along by one letter: the rate you have been clearing them
//     at, followed slowly, so the line settles to your pace without lurching.
//     Letters count towards the next letter instead of groups (9 of the last 10 at
//     the default, as set by setAdvance).
//   - Which letters come up is spaced repetition (Leitner boxes, counted in rounds):
//     each letter has a box, know() 0..5. Right first go with no help -> up a box,
//     and it comes back after a longer gap (2, 3, 5, 8, 12, 18 rounds). Wrong first
//     go, or it had to be played -> down two boxes and back next round. A letter
//     wrong 3 or more of its last 10 times (history()) is held in the low boxes
//     until that record improves. Each round takes the letters most overdue.
//   - 9 in 10 of the last `advance` groups right first go with no help -> the next
//     letter is added, unless a letter is still wrong 3 in 10 (setAdvance: 10 by default, more = longer on what you know,
//     0 = never by itself).
// Spacing: a gap between letters should be about 3 dits. Under sqrt(3) dits the
// decoder merges the letters; under 2.5 dits the tutor notes that it's short.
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
  void help(uint32_t now_ms);      // clears what you've sent and shows the rhythm; again -> plays it (not in a stream)
  void showHint();                 // shows the rhythm, nothing else

  // false (default): hints and the sound come on a timer when you send nothing.
  // true: your own pace. Nothing is timed; help comes only from help() or after a miss.
  void setOwnPace(bool on) { own_pace_ = on; }
  // How many recent first attempts are looked at before a letter is added (9 in 10 must be
  // right with no help). 0 = letters are never added by the tutor. Other values: 10..kMaxAdvance.
  static const int kMaxAdvance = 50;
  void setAdvance(int n);
  int advance() const { return advance_; }
  bool ownPace() const { return own_pace_; }
  // Stream: one letter at a time, the next one shown. Call start() again if the tutor is running.
  void setStream(bool on);
  bool stream() const { return stream_; }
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
  // Each letter's last first-go results, newest in bit 0 (1 = wrong). Kept by the caller too.
  uint16_t history(int i) const { return i >= 0 && i < kMaxLetters ? hist_[i] : 0; }
  void setHistory(int i, uint16_t v) { if (i >= 0 && i < kMaxLetters) hist_[i] = v; }
  bool weak(int i) const;          // wrong 3 or more of its last 10
  // The letter whose record is holding back the next new one (the weakest of them), or 0
  // when nothing is: letters aren't being added, the last one is in, or none is weak.
  char holding() const;

  // What a screen needs to draw the round (the serial text is unchanged).
  enum class Phase : uint8_t { Off, Playing, Listening, Result };
  Phase phase() const;
  const char* target() const { return target_; }      // letters to send back
  static const int kAhead = 4;                        // stream: letters in the line behind the head
  const char* next() const { return next_; }          // stream: the letters after this one, in order ("" otherwise)
  uint16_t clearedCount() const { return cleared_n_; }  // stream: goes up each time the head is sent and clears
  uint32_t streamMs() const;                          // stream: ms for the line to move along by one letter
  int sentCount() const { return sent_n_; }
  const char* sentText(int i) const { return sent_[i].text; }
  bool lastOk() const { return last_ok_; }             // Result: sent as the group (false: all its letters, so once more)
  uint8_t hits() const { return hits_; }               // bit i: letter i of the target has been sent this attempt
  const char* note() const { return note_; }           // short message for the round ("Send it", "Once more", ...)
  bool hintShown() const { return hint_; }             // the rhythm is being shown for this attempt
  int recentGood() const;
  int recentTotal() const { return res_n_; }
  // First attempts since start(): how many were right with no help, and how many there were.
  int sessionGood() const { return sess_good_; }
  int sessionTotal() const { return sess_n_; }
  uint16_t rev() const { return rev_; }                // changes whenever any of the above may have

 private:
  enum class St : uint8_t { Off, Playing, Listening, Pause };
  struct Sent { char text[6]; char pat[10]; float gap; };
  static const int kMaxSent = 12;

  void printf_(const char* fmt, ...);
  uint32_t rand_();
  void introduce();
  void nextTarget(uint32_t now);
  void nextStream(uint32_t now, const char* note);
  char pickOne(char avoid);
  bool countFirstGo(bool clean);
  void streamHit(uint32_t now);
  static int indexOf(char c);
  bool allHit() const;
  void recordLetters(bool full);
  void countRound(bool clean);
  void beginAttempt(uint32_t now, bool hint_now, bool sound_now, const char* note);
  void playSound();
  void printHint();
  void check(uint32_t now, bool full);
  void afterPause(uint32_t now);

  PrintFn print_ = nullptr;
  PlayFn play_ = nullptr;
  uint32_t rng_ = 1;

  int level_ = 2, group_ = 2;
  St st_ = St::Off;

  char target_[kMaxGroup + 1] = {0};
  int n_ = 0;
  bool is_intro_ = false;
  int intro_left_ = 0;

  Sent sent_[kMaxSent];
  int sent_n_ = 0;
  int chars_ = 0;                      // letters sent since this target came up
  int attempt_chars_ = 0;              // ...and since it was last shown or cleared
  uint8_t hits_ = 0;
  uint8_t first_ok_ = 0;               // bit i: letter i was right first go, before any help
  uint32_t listen_t_ = 0, last_t_ = 0, pause_until_ = 0;
  uint32_t hint_delay_ = 0;
  bool hint_ = false;
  int sounds_ = 0;
  bool first_try_ = true, intro_sound_ = false;
  bool own_pace_ = false;
  bool stream_ = false;
  char next_[kAhead + 1] = {0};        // stream: the letters behind the head
  bool next_intro_[kAhead] = {false};  // ...and which of them is a new letter, to be played when its turn comes
  uint16_t cleared_n_ = 0;
  float pace_ms_ = 2500;               // stream: your recent time per letter, smoothed
  bool drill_ = false;                 // on one letter of a group that wasn't coming; the group returns after it
  char group_save_[kMaxGroup + 1] = {0};
  uint8_t know_[kMaxLetters] = {0};
  uint16_t hist_[kMaxLetters] = {0};
  uint32_t due_[kMaxLetters] = {0};    // round each letter is next wanted in
  uint32_t round_ = 0;

  int advance_ = 10;
  bool res_[kMaxAdvance] = {false};
  int res_n_ = 0, res_i_ = 0;
  int sess_good_ = 0, sess_n_ = 0;

  void setNote(const char* s);
  bool last_ok_ = false;
  char note_[40] = {0};
  uint16_t rev_ = 0;
};
