// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "tutor.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "morse.h"

const char Tutor::kKochOrder[] = "KMRSUAPTLOWI.NJEF0Y,VG5/Q9ZH38B?427C1D6X";

namespace {
const uint32_t kQuietDoneMs = 1000;   // after enough letters, this much silence ends the attempt
const uint32_t kQuietWaitMs = 3000;   // ...or this much if fewer letters than the target
const uint32_t kNudgeMs = 15000;      // no sending at all for this long -> print a hint
const uint32_t kPauseMs = 1200;       // between rounds
const float kShortGap = 2.5f;         // dits; below this a letter gap is "short"
const int kIntroCount = 3;            // times a new letter is played alone

void rhythmOf(char c, char* out, size_t n) {
  size_t used;
  char s[2] = {c, 0};
  const char* p = morseFromText(s, &used);
  morseRhythm(p ? p : "", out, n);
}
}  // namespace

int Tutor::maxLevel() { return (int)sizeof(kKochOrder) - 1; }

void Tutor::begin(PrintFn print, PlayFn play, uint32_t seed) {
  print_ = print;
  play_ = play;
  rng_ = seed ? seed : 1;
}

void Tutor::printf_(const char* fmt, ...) {
  char buf[200];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (print_) print_(buf);
}

Tutor::Phase Tutor::phase() const {
  switch (st_) {
    case St::Playing: return Phase::Playing;
    case St::Listening: return Phase::Listening;
    case St::Pause: return Phase::Result;
    default: return Phase::Off;
  }
}

int Tutor::recentGood() const {
  int good = 0;
  for (int i = 0; i < res_n_; i++) good += res_[i];
  return good;
}

void Tutor::setNote(const char* s) {
  snprintf(note_, sizeof(note_), "%s", s);
  rev_++;
}

uint32_t Tutor::rand_() {  // xorshift32
  rng_ ^= rng_ << 13;
  rng_ ^= rng_ >> 17;
  rng_ ^= rng_ << 5;
  return rng_;
}

void Tutor::setLevel(int n) {
  if (n < 2) n = 2;
  if (n > maxLevel()) n = maxLevel();
  level_ = n;
  res_n_ = res_i_ = 0;
}

void Tutor::setGroup(int g) {
  if (g < 1) g = 1;
  if (g > kMaxGroup) g = kMaxGroup;
  group_ = g;
}

void Tutor::start(uint32_t now) {
  printf_("\n=== Echo tutor: level %d of %d. Listen, then send it back. "
          "r = replay, n = skip, q = quit ===\n", level_, maxLevel());
  if (level_ <= 6) {
    printf_("Letters so far:");
    for (int i = 0; i < level_; i++) {
      char r[40];
      rhythmOf(kKochOrder[i], r, sizeof(r));
      printf_("  %c %s", kKochOrder[i], r);
    }
    printf_("\n");
  }
  introduce();
  res_n_ = res_i_ = 0;
  nextTarget(now);
}

void Tutor::stop() {
  if (st_ != St::Off) printf_("\n=== Tutor stopped ===\n");
  st_ = St::Off;
  setNote("");
}

void Tutor::introduce() {
  char c = kKochOrder[level_ - 1];
  char r[40];
  rhythmOf(c, r, sizeof(r));
  printf_("New letter: %c  %s\n", c, r);
  intro_left_ = kIntroCount;
  new_letter_ = true;
}

void Tutor::nextTarget(uint32_t now) {
  (void)now;
  fails_ = 0;
  retry_ = false;
  char newest = kKochOrder[level_ - 1];
  if (intro_left_ > 0) {
    intro_left_--;
    is_intro_ = true;
    target_[0] = newest;
    n_ = 1;
  } else {
    is_intro_ = false;
    n_ = group_;
    for (int i = 0; i < n_; i++) {
      target_[i] = (rand_() % 10 < 4) ? newest : kKochOrder[rand_() % (uint32_t)level_];
    }
  }
  target_[n_] = 0;
  playTarget();
}

void Tutor::playTarget() {
  printf_("\nListen:");
  for (int i = 0; i < n_; i++) printf_(" %c", target_[i]);
  printf_("   (");
  for (int i = 0; i < n_; i++) {
    char r[40];
    rhythmOf(target_[i], r, sizeof(r));
    printf_(i ? " | %s" : "%s", r);
  }
  printf_(")\n");
  st_ = St::Playing;
  sent_n_ = 0;
  if (new_letter_) setNote("New letter");
  else if (!retry_shown_) setNote("Listen");
  new_letter_ = retry_shown_ = false;
  rev_++;
  if (play_) play_(target_);
}

void Tutor::replay(uint32_t now) {
  (void)now;
  if (st_ == St::Listening || st_ == St::Pause) playTarget();
}

void Tutor::skip(uint32_t now) {
  if (st_ != St::Off) nextTarget(now);
}

void Tutor::onPlayDone(uint32_t now) {
  if (st_ != St::Playing) return;
  st_ = St::Listening;
  sent_n_ = 0;
  listen_t_ = now;
  nudged_ = false;
  setNote("Your turn");
  printf_("Your turn: ");
}

void Tutor::onChar(const char* text, const char* pattern, float gap, uint32_t now) {
  if (st_ != St::Listening) return;
  if (sent_n_ < kMaxSent) {
    Sent& s = sent_[sent_n_++];
    snprintf(s.text, sizeof(s.text), "%s", text);
    snprintf(s.pat, sizeof(s.pat), "%s", pattern);
    s.gap = gap;
  }
  printf_("%s ", text);
  last_t_ = now;
  rev_++;
}

void Tutor::update(uint32_t now) {
  switch (st_) {
    case St::Listening:
      if (sent_n_ >= n_ && now - last_t_ >= kQuietDoneMs) judge(now);
      else if (sent_n_ > 0 && now - last_t_ >= kQuietWaitMs) judge(now);
      else if (sent_n_ == 0 && !nudged_ && now - listen_t_ >= kNudgeMs) {
        nudged_ = true;
        printf_("\n(Waiting for you to send. r = replay, n = skip, q = quit)\nYour turn: ");
      }
      break;
    case St::Pause:
      if ((int32_t)(now - pause_until_) >= 0) {
        if (retry_) {
          retry_ = false;
          playTarget();
        } else {
          nextTarget(now);
        }
      }
      break;
    default:
      break;
  }
}

void Tutor::judge(uint32_t now) {
  bool ok = sent_n_ == n_;
  for (int i = 0; ok && i < n_; i++) ok = sent_[i].text[0] == target_[i] && sent_[i].text[1] == 0;

  printf_("\n%s", ok ? "OK " : "X  ");
  if (ok) printf_("Correct.");
  else {
    printf_("Wanted");
    for (int i = 0; i < n_; i++) printf_(" %c", target_[i]);
    printf_(", got");
    for (int i = 0; i < sent_n_; i++) printf_(" %s", sent_[i].text);
    printf_(".");
  }
  printf_("\n");

  // Gaps between the letters you sent.
  if (sent_n_ > 1) {
    printf_("   Gaps:");
    for (int i = 1; i < sent_n_; i++) {
      float g = sent_[i].gap;
      const char* note = g < kShortGap ? "short, aim for 3" : (g > 7 ? "long, fine for now" : "good");
      printf_("  %s>%s %.1f dits (%s)", sent_[i - 1].text, sent_[i].text, (double)g, note);
    }
    printf_("\n");
  }

  const char* why = nullptr;  // spacing problem, for the screen
  if (!ok) {
    // Same dits and dahs, split differently? Then it's a spacing problem.
    char want[64] = {0}, got[64] = {0};
    for (int i = 0; i < n_; i++) {
      size_t used;
      char s[2] = {target_[i], 0};
      const char* p = morseFromText(s, &used);
      if (p) strncat(want, p, sizeof(want) - strlen(want) - 1);
    }
    for (int i = 0; i < sent_n_; i++) strncat(got, sent_[i].pat, sizeof(got) - strlen(got) - 1);

    if (strcmp(want, got) == 0) {
      if (sent_n_ < n_) {
        why = "Letters ran together";
        printf_("   Right dits and dahs, but letters ran together. Leave about 3 dits of silence between letters.\n");
      } else if (sent_n_ > n_) {
        why = "A letter got split";
        printf_("   Right dits and dahs, but a letter got split. Keep each letter's dits and dahs together.\n");
      } else {
        why = "Pauses in the wrong places";
        printf_("   Right dits and dahs, but split in the wrong places. Listen to where the pauses fall.\n");
      }
    } else {
      int m = n_ > sent_n_ ? n_ : sent_n_;
      for (int i = 0; i < m; i++) {
        char rw[40] = "-", rg[40] = "-";
        if (i < n_) rhythmOf(target_[i], rw, sizeof(rw));
        if (i < sent_n_) morseRhythm(sent_[i].pat, rg, sizeof(rg));
        bool same = i < n_ && i < sent_n_ && strcmp(rw, rg) == 0;
        if (!same) {
          printf_("   Letter %d: wanted %c (%s), sent %s (%s)\n", i + 1,
                  i < n_ ? target_[i] : '-', rw, i < sent_n_ ? sent_[i].text : "nothing", rg);
        }
      }
    }
  }

  uint32_t pause = kPauseMs;
  bool levelUp = false;
  if (!is_intro_) {
    res_[res_i_] = ok;
    res_i_ = (res_i_ + 1) % kWindow;
    if (res_n_ < kWindow) res_n_++;
    int good = 0;
    for (int i = 0; i < res_n_; i++) good += res_[i];
    printf_("   Recent: %d/%d right\n", good, res_n_);
    if (ok && res_n_ == kWindow && good >= 9 && level_ < maxLevel()) {
      level_++;
      res_n_ = res_i_ = 0;
      printf_("\n*** Level up! %d letters. ***\n", level_);
      levelUp = true;
      introduce();
      pause = 2 * kPauseMs;
    }
  }

  if (ok) {
    retry_ = false;
  } else if (++fails_ < 2) {
    printf_("   Try again.\n");
    retry_ = true;
  } else {
    printf_("   Moving on.\n");
    retry_ = false;
  }
  last_ok_ = ok;
  retry_shown_ = retry_;  // the replay keeps this round's note on screen
  if (levelUp) setNote("Level up!");
  else if (ok) setNote("Correct");
  else if (why) setNote(why);
  else setNote(retry_ ? "Try again" : "Moving on");
  st_ = St::Pause;
  pause_until_ = now + pause;
}
