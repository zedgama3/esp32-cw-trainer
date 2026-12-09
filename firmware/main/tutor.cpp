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
const uint32_t kHintBaseMs = 3000;    // your turn, nothing sent: the rhythm is shown after this long...
const uint32_t kHintStepMs = 1500;    // ...plus this much per point of how well you know the letter (0..kKnowMax)
const uint32_t kSoundAfterHintMs = 3000;  // still nothing this long after the rhythm appeared: it is played
const uint32_t kSoundAgainMs = 8000;  // ...and again this often
const int kMaxSounds = 3;             // per attempt, then it waits quietly
const int kKnowMax = 5;
const uint32_t kPauseMs = 1200;       // between rounds
const float kShortGap = 2.5f;         // dits; below this a letter gap is "short"
const int kIntroCount = 3;            // times a new letter comes up alone (played for you the first time only)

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

int Tutor::know(int i) const { return i >= 0 && i < kMaxLetters ? know_[i] : 0; }

void Tutor::setKnow(int i, int v) {
  if (i < 0 || i >= kMaxLetters) return;
  know_[i] = (uint8_t)(v < 0 ? 0 : v > kKnowMax ? kKnowMax : v);
}

int Tutor::indexOf(char c) {
  const char* p = strchr(kKochOrder, c);
  return p && c ? (int)(p - kKochOrder) : -1;
}

void Tutor::start(uint32_t now) {
  printf_("\n=== Tutor: level %d of %d. Send the letters shown. "
          "r = hear it, n = skip, q = quit ===\n", level_, maxLevel());
  if (level_ <= 6) {
    printf_("Letters so far:");
    for (int i = 0; i < level_; i++) {
      char r[40];
      rhythmOf(kKochOrder[i], r, sizeof(r));
      printf_("  %c %s", kKochOrder[i], r);
    }
    printf_("\n");
  }
  intro_left_ = 0;
  if (know_[level_ - 1] == 0) introduce();  // a letter you haven't got right yet starts with its sound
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
  intro_sound_ = true;
}

void Tutor::nextTarget(uint32_t now) {
  fails_ = 0;
  next_ = Next::Target;
  drill_ = false;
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
  first_try_ = true;
  bool first_sight = intro_sound_;
  intro_sound_ = false;
  beginAttempt(now, first_sight, first_sight, first_sight ? "New letter" : "Send it");
}

void Tutor::printHint() {
  printf_("\nHint: ");
  for (int i = 0; i < n_; i++) {
    char r[40];
    rhythmOf(target_[i], r, sizeof(r));
    printf_(i ? " | %s" : "%s", r);
  }
  printf_("\nYour turn: ");
}

// Shows the letters and waits for you. The rhythm (hint) appears after a delay
// that grows with how well you know the weakest letter; the sound comes later still.
void Tutor::beginAttempt(uint32_t now, bool hint_now, bool sound_now, const char* note) {
  int weakest = kKnowMax;
  for (int i = 0; i < n_; i++) {
    int k = know(indexOf(target_[i]));
    if (k < weakest) weakest = k;
  }
  hint_delay_ = hint_now ? 0 : kHintBaseMs + kHintStepMs * (uint32_t)weakest;
  hint_ = hint_now;
  sounds_ = 0;
  sent_n_ = 0;
  listen_t_ = now;

  printf_("\nSend:");
  for (int i = 0; i < n_; i++) printf_(" %c", target_[i]);
  printf_("\n");
  setNote(note);
  if (sound_now) {
    playSound();
    return;
  }
  st_ = St::Listening;
  if (hint_) printHint();
  else printf_("Your turn: ");
}

void Tutor::playSound() {
  st_ = St::Playing;
  sounds_++;
  rev_++;
  if (play_) play_(target_);
}

// Help on request (a tap on the screen, or r): clears what you've sent so far and
// shows the rhythm; asked again while it is showing, plays it.
void Tutor::help(uint32_t now) {
  if (st_ != St::Listening) return;
  sent_n_ = 0;
  listen_t_ = now;
  if (!hint_) {
    hint_ = true;
    setNote("Send it");
    printHint();
    return;
  }
  setNote("Listen");
  playSound();
}

// Dits and dahs in the target, and in what has been sent so far.
int Tutor::targetElements() const {
  int n = 0;
  for (int i = 0; i < n_; i++) {
    size_t used;
    char s[2] = {target_[i], 0};
    const char* p = morseFromText(s, &used);
    if (p) n += (int)strlen(p);
  }
  return n;
}

int Tutor::sentElements() const {
  int n = 0;
  for (int i = 0; i < sent_n_; i++) n += (int)strlen(sent_[i].pat);
  return n;
}

void Tutor::skip(uint32_t now) {
  if (st_ != St::Off) nextTarget(now);
}

void Tutor::onPlayDone(uint32_t now) {
  if (st_ != St::Playing) return;
  st_ = St::Listening;
  sent_n_ = 0;
  listen_t_ = now;
  setNote("Your turn");
  if (hint_) printHint();
  else printf_("Your turn: ");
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
      else if (sent_n_ > 0 && own_pace_) {
        // Your own pace: a half-sent answer waits for you. It is judged early only when you
        // have already sent as many dits and dahs as the target has (letters run together).
        if (sentElements() >= targetElements() && now - last_t_ >= kQuietDoneMs) judge(now);
      } else if (sent_n_ > 0 && now - last_t_ >= kQuietWaitMs) judge(now);
      else if (sent_n_ == 0 && !own_pace_) {
        // Nothing sent yet: first the rhythm, later the sound. listen_t_ restarts after each sound.
        uint32_t waited = now - listen_t_;
        if (sounds_ == 0 && !hint_ && waited >= hint_delay_) {
          hint_ = true;
          rev_++;
          printHint();
        } else if (hint_ && sounds_ < kMaxSounds &&
                   waited >= (sounds_ ? kSoundAgainMs : hint_delay_ + kSoundAfterHintMs)) {
          setNote("Listen");
          playSound();
        }
      }
      break;
    case St::Pause:
      if ((int32_t)(now - pause_until_) >= 0) {
        // A miss never moves on: the same letters come back, easier each time.
        Next next = next_;
        next_ = Next::Target;
        first_try_ = false;
        switch (next) {
          case Next::Retry:  // rhythm shown straight away; from the second miss it is played too
            beginAttempt(now, true, fails_ >= 2, "Try again");
            break;
          case Next::Drill:  // a group missed three times: just the letter that went wrong, shown and played
            snprintf(group_save_, sizeof(group_save_), "%s", target_);
            target_[0] = drill_c_;
            target_[1] = 0;
            n_ = 1;
            drill_ = true;
            beginAttempt(now, true, true, "Just this one");
            break;
          case Next::Regroup:  // got the single letter: back to the group it came from
            snprintf(target_, sizeof(target_), "%s", group_save_);
            n_ = (int)strlen(target_);
            drill_ = false;
            fails_ = 1;
            beginAttempt(now, true, false, "Now together");
            break;
          default:
            nextTarget(now);
            break;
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

  // How well you know each letter: up when right with no help, down when wrong or it had to be played.
  bool clean = ok && !hint_ && sounds_ == 0;
  // On a miss with the right number of letters, only the letters that were wrong lose a point.
  int first_wrong = 0;
  bool wrong_at[kMaxGroup] = {false};
  for (int i = 0; i < n_; i++) {
    wrong_at[i] = !ok && (sent_n_ != n_ || sent_[i].text[0] != target_[i] || sent_[i].text[1] != 0);
  }
  for (int i = n_ - 1; i >= 0; i--) if (wrong_at[i]) first_wrong = i;
  for (int i = 0; i < n_; i++) {
    int k = indexOf(target_[i]);
    if (k < 0 || strchr(target_, target_[i]) != target_ + i) continue;  // once per letter
    bool bad = false;
    for (int j = i; j < n_; j++) bad = bad || (target_[j] == target_[i] && wrong_at[j]);
    int step = clean ? 1 : (bad || (ok && sounds_ > 0)) ? -1 : 0;
    setKnow(k, know_[k] + step);
  }

  uint32_t pause = kPauseMs;
  bool levelUp = false;
  if (!is_intro_ && first_try_) {  // only first attempts without help count towards the next letter
    res_[res_i_] = clean;
    res_i_ = (res_i_ + 1) % kWindow;
    if (res_n_ < kWindow) res_n_++;
    int good = 0;
    for (int i = 0; i < res_n_; i++) good += res_[i];
    printf_("   Recent: %d/%d right without hints\n", good, res_n_);
    if (clean && res_n_ == kWindow && good >= 9 && level_ < maxLevel()) {
      level_++;
      res_n_ = res_i_ = 0;
      printf_("\n*** Level up! %d letters. ***\n", level_);
      levelUp = true;
      introduce();
      pause = 2 * kPauseMs;
    }
  }

  if (ok) {
    next_ = drill_ ? Next::Regroup : Next::Target;
  } else {
    fails_++;
    if (!drill_ && n_ > 1 && fails_ >= 3) {
      next_ = Next::Drill;
      drill_c_ = target_[first_wrong];
    } else {
      next_ = Next::Retry;
    }
    printf_("   Try again.\n");
  }
  last_ok_ = ok;
  if (levelUp) setNote("Level up!");
  else if (ok) setNote("Correct");
  else setNote(why ? why : "Try again");
  st_ = St::Pause;
  pause_until_ = now + pause;
}
