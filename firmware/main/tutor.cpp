// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "tutor.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "morse.h"

const char Tutor::kKochOrder[] = "KMRSUAPTLOWI.NJEF0Y,VG5/Q9ZH38B?427C1D6X";

namespace {
const uint32_t kQuietDoneMs = 1000;   // all the letters sent but not as the group: this much silence, then "once more"
const uint32_t kHintBaseMs = 3000;    // your turn, nothing sent: the rhythm is shown after this long...
const uint32_t kHintStepMs = 1500;    // ...plus this much per point of how well you know the letter (0..kKnowMax)
const uint32_t kSoundAfterHintMs = 3000;  // still nothing this long after the rhythm appeared: it is played
const uint32_t kSoundAgainMs = 8000;  // ...and again this often
const int kMaxSounds = 3;             // per attempt, then it waits quietly
const int kKnowMax = 5;
const uint32_t kPauseMs = 900;        // the check stays up this long before the next group
const uint32_t kPartPauseMs = 700;    // ...and this long before the same group comes back (keying cuts it short)
const int kStruggle = 3;              // this many times the group's length sent with no match: the rhythm appears
const uint8_t kGapRounds[kKnowMax + 1] = {2, 3, 5, 8, 12, 18};  // rounds until a letter right first go comes back, by box
const int kWeakWrong = 3;             // wrong this many of the last 10: held in the low boxes
const int32_t kWeakFirst = 1000;      // stream: a weak letter that is due is picked before any other
const float kShortGap = 2.5f;         // dits; below this a letter gap is "short"
const float kStreamMinMs = 500;       // the line moves at the rate you clear letters, within these limits per letter
const float kStreamMaxMs = 5000;
const float kStreamSmooth = 0.15f;    // how much each letter moves the pace: slowly, so the speed never lurches
const uint32_t kStreamBreakMs = 8000; // longer than this on a letter is a break, not your pace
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

void Tutor::setAdvance(int n) {
  if (n != 0 && n < 10) n = 10;
  if (n > kMaxAdvance) n = kMaxAdvance;
  if (n == advance_) return;
  advance_ = n;
  res_n_ = res_i_ = 0;  // the count starts again
  rev_++;
}

void Tutor::setStream(bool on) {
  if (on == stream_) return;
  stream_ = on;
  res_n_ = res_i_ = 0;  // letters are counted instead of groups: the count starts again
  rev_++;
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

bool Tutor::weak(int i) const {
  int wrong = 0;
  for (uint16_t h = history(i) & 0x3FF; h; h >>= 1) wrong += h & 1;
  return wrong >= kWeakWrong;
}

char Tutor::holding() const {
  if (!advance_ || level_ >= maxLevel()) return 0;
  int best = -1, best_wrong = 0;
  for (int i = 0; i < level_; i++) {
    int wrong = 0;
    for (uint16_t h = history(i) & 0x3FF; h; h >>= 1) wrong += h & 1;
    if (wrong >= kWeakWrong && wrong > best_wrong) { best_wrong = wrong; best = i; }
  }
  return best < 0 ? 0 : kKochOrder[best];
}

int Tutor::indexOf(char c) {
  const char* p = strchr(kKochOrder, c);
  return p && c ? (int)(p - kKochOrder) : -1;
}

void Tutor::start(uint32_t now) {
  printf_("\n=== Tutor: level %d of %d. %s "
          "r = hear it, n = skip, q = quit ===\n", level_, maxLevel(),
          stream_ ? "Send the letter at the head of the line; it clears and the next one is up." : "Send the letters shown.");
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
  // Where each letter starts in the rotation: the ones you know least come up first.
  round_ = 0;
  for (int i = 0; i < level_; i++) due_[i] = rand_() % (uint32_t)(kGapRounds[know(i)] + 1);
  res_n_ = res_i_ = 0;
  sess_good_ = sess_n_ = 0;
  target_[0] = next_[0] = 0;
  cleared_n_ = 0;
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

// The letter most overdue (a little shuffled), other than `avoid`. A weak letter that is due
// goes first: until its record improves it comes back at a short, steady gap (about every
// kAhead + 3 letters, with others in between), not whenever the rest of the rotation allows.
// Retrieval spaced by a few other items, at an even gap, is what the research favours for
// an item being relearned (Karpicke & Roediger 2007; successive relearning, Rawson & Dunlosky).
char Tutor::pickOne(char avoid) {
  int best = -1;
  int32_t best_score = INT32_MAX;
  for (int k = 0; k < level_; k++) {
    if (kKochOrder[k] == avoid) continue;
    int32_t score = (int32_t)(due_[k] - round_) + (int32_t)(rand_() % 3);
    if (weak(k) && (int32_t)(due_[k] - round_) <= 0) score -= kWeakFirst;
    if (score < best_score) { best_score = score; best = k; }
  }
  if (best < 0) best = 0;
  due_[best] = round_ + kAhead + 2;  // not again while it is in the line, if others can go; its result sets it properly
  return kKochOrder[best];
}

// Stream: the letter behind the head becomes the one to send, and another joins the end
// of the line (never the same letter twice running). A new letter joins at the end and
// arrives at the head with its rhythm showing. Nothing is ever played in a stream.
void Tutor::nextStream(uint32_t now, const char* note) {
  drill_ = false;
  char newest = kKochOrder[level_ - 1];
  char cur;
  bool intro;
  if (next_[0]) {
    cur = next_[0];
    intro = next_intro_[0];
    for (int i = 0; i < kAhead; i++) {
      next_[i] = next_[i + 1];
      next_intro_[i] = i + 1 < kAhead && next_intro_[i + 1];
    }
  } else {  // starting: a new letter goes first
    intro = intro_sound_;
    intro_sound_ = false;
    cur = intro ? newest : pickOne(0);
  }
  intro_left_ = 0;
  target_[0] = cur;
  target_[1] = 0;
  n_ = 1;
  is_intro_ = intro;
  round_++;
  for (int i = (int)strlen(next_); i < kAhead; i++) {
    next_[i] = pickOne(i ? next_[i - 1] : cur);
    next_[i + 1] = 0;
    next_intro_[i] = false;
  }
  if (intro_sound_) {  // a letter was just added: it comes in at the end of the line
    intro_sound_ = false;
    next_[kAhead - 1] = newest;
    next_intro_[kAhead - 1] = true;
  }
  first_ok_ = 0;
  first_try_ = true;
  chars_ = 0;
  beginAttempt(now, intro, false, intro ? "New letter" : note ? note : "");  // nothing to say otherwise: the line is the prompt
}

// How long a screen should take to move the line along by one letter: your own recent
// rate of clearing them, changing slowly.
uint32_t Tutor::streamMs() const {
  float ms = pace_ms_;
  return (uint32_t)(ms < kStreamMinMs ? kStreamMinMs : ms > kStreamMaxMs ? kStreamMaxMs : ms);
}

void Tutor::nextTarget(uint32_t now) {
  if (stream_) {
    nextStream(now, nullptr);
    return;
  }
  next_[0] = 0;
  drill_ = false;
  char newest = kKochOrder[level_ - 1];
  if (intro_left_ > 0) {
    intro_left_--;
    is_intro_ = true;
    target_[0] = newest;
    n_ = 1;
  } else {
    is_intro_ = false;
    // The letters most overdue (a little shuffled), each once while there are enough to go round.
    n_ = group_;
    bool used[kMaxLetters] = {false};
    int left = level_;
    // Never the same letter two rounds running, right or wrong, while there are others to use.
    int prev_n = 0;
    bool prev[kMaxLetters] = {false};
    for (int i = 0; target_[i]; i++) {
      int k = indexOf(target_[i]);
      if (k >= 0 && k < level_ && !prev[k]) { prev[k] = true; prev_n++; }
    }
    if (level_ - prev_n >= n_) {
      for (int k = 0; k < level_; k++) used[k] = prev[k];
      left -= prev_n;
    }
    for (int i = 0; i < n_; i++) {
      if (left == 0) {
        memset(used, 0, sizeof(used));
        left = level_;
      }
      int best = 0;
      int32_t best_score = INT32_MAX;
      for (int k = 0; k < level_; k++) {
        if (used[k]) continue;
        int32_t score = (int32_t)(due_[k] - round_) + (int32_t)(rand_() % 3);
        if (score < best_score) { best_score = score; best = k; }
      }
      used[best] = true;
      left--;
      due_[best] = round_ + 2;  // until its result says otherwise (a skipped round, say)
      target_[i] = kKochOrder[best];
    }
    for (int i = n_ - 1; i > 0; i--) {  // the order within the group is random
      int j = (int)(rand_() % (uint32_t)(i + 1));
      char t = target_[i];
      target_[i] = target_[j];
      target_[j] = t;
    }
  }
  target_[n_] = 0;
  round_++;
  first_ok_ = 0;
  first_try_ = true;
  chars_ = 0;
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
  hits_ = 0;
  attempt_chars_ = 0;
  listen_t_ = now;

  printf_("\nSend:");
  for (int i = 0; i < n_; i++) printf_(" %c", target_[i]);
  if (stream_ && next_[0]) printf_("   (next: %s)", next_);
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
// shows the rhythm; asked again while it is showing, plays it (never in a stream).
void Tutor::help(uint32_t now) {
  if (st_ != St::Listening) return;
  sent_n_ = 0;
  hits_ = 0;
  attempt_chars_ = 0;
  listen_t_ = now;
  if (!hint_) {
    hint_ = true;
    if (!stream_) setNote("Send it");
    printHint();
    return;
  }
  if (stream_) return;  // sound in a stream is a distraction
  setNote("Listen");
  playSound();
}

// Shows the rhythm and changes nothing else (the watch: the stream's head has reached the end).
void Tutor::showHint() {
  if (st_ != St::Listening || hint_) return;
  hint_ = true;
  rev_++;
  printHint();
}

void Tutor::skip(uint32_t now) {
  if (st_ != St::Off) nextTarget(now);
}

void Tutor::onPlayDone(uint32_t now) {
  if (st_ != St::Playing) return;
  st_ = St::Listening;
  listen_t_ = now;
  setNote("Your turn");
  if (hint_) printHint();
  else printf_("Your turn: ");
}

bool Tutor::allHit() const { return n_ > 0 && hits_ == (uint8_t)((1u << n_) - 1); }

// There is no wrong answer: it keeps listening. The moment the last letters sent are the
// group, that's the check. Each letter of the group you hit is remembered (hits()).
void Tutor::onChar(const char* text, const char* pattern, float gap, uint32_t now) {
  if (st_ == St::Playing) {  // keyed over the example: stop waiting for it
    st_ = St::Listening;
    setNote("Send it");
  }
  if (st_ == St::Pause && !last_ok_) afterPause(now);  // "once more": no need to wait for it
  if (st_ != St::Listening) return;
  if (sent_n_ == kMaxSent) {  // full: drop the oldest, the newest letters are the ones that matter
    for (int i = 1; i < kMaxSent; i++) sent_[i - 1] = sent_[i];
    sent_n_--;
  }
  {
    Sent& s = sent_[sent_n_++];
    snprintf(s.text, sizeof(s.text), "%s", text);
    snprintf(s.pat, sizeof(s.pat), "%s", pattern);
    s.gap = gap;
  }
  printf_("%s ", text);
  if (chars_ < n_ && text[0] == target_[chars_] && !text[1] && !hint_ && sounds_ == 0) first_ok_ |= (uint8_t)(1u << chars_);
  chars_++;
  attempt_chars_++;
  last_t_ = now;
  rev_++;
  if (text[0] && !text[1]) {
    for (int i = 0; i < n_; i++) {
      if (target_[i] == text[0] && !(hits_ & (1u << i))) { hits_ |= (uint8_t)(1u << i); break; }
    }
  }

  bool tail = sent_n_ >= n_;
  for (int i = 0; tail && i < n_; i++) {
    const Sent& s = sent_[sent_n_ - n_ + i];
    tail = s.text[0] == target_[i] && s.text[1] == 0;
  }
  if (tail) {
    if (stream_) streamHit(now);
    else check(now, true);
  } else if (attempt_chars_ >= kStruggle * n_) {  // having trouble: make it easier, quietly
    int missing = -1;  // a letter of the group that hasn't been sent at all
    for (int i = n_ - 1; i >= 0; i--) if (!(hits_ & (1u << i))) missing = i;
    if (n_ > 1 && !drill_ && missing >= 0) {
      // One letter isn't coming: just that one for now, then the group again.
      if (first_try_) {
        recordLetters(false);
        if (!is_intro_) countRound(false);
        first_try_ = false;
      }
      snprintf(group_save_, sizeof(group_save_), "%s", target_);
      target_[0] = target_[missing];
      target_[1] = 0;
      n_ = 1;
      drill_ = true;
      beginAttempt(now, true, false, "Just this one");
    } else if (!hint_) {
      hint_ = true;
      printHint();
    }
  }
}

void Tutor::update(uint32_t now) {
  switch (st_) {
    case St::Listening:
      if (allHit() && now - last_t_ >= kQuietDoneMs) {
        check(now, false);  // every letter, but not as the group: a check, and the group once more
      } else if (sent_n_ == 0 && !own_pace_ && !stream_) {  // a stream never prompts: silence means you've left
        // Nothing sent yet: first the rhythm, later the sound. listen_t_ restarts after each sound.
        uint32_t waited = now - listen_t_;
        if (sounds_ == 0 && !hint_ && waited >= hint_delay_) {
          hint_ = true;
          rev_++;
          printHint();
        } else if (chars_ == 0 && hint_ && sounds_ < kMaxSounds &&  // once you've tried it, no sound unless asked
                   waited >= (sounds_ ? kSoundAgainMs : hint_delay_ + kSoundAfterHintMs)) {
          setNote("Listen");
          playSound();
        }
      }
      break;
    case St::Pause:
      if ((int32_t)(now - pause_until_) >= 0) afterPause(now);
      break;
    default:
      break;
  }
}

void Tutor::afterPause(uint32_t now) {
  if (last_ok_ && drill_) {  // got the single letter: back to the group it came from
    snprintf(target_, sizeof(target_), "%s", group_save_);
    n_ = (int)strlen(target_);
    drill_ = false;
    beginAttempt(now, true, false, "Now together");
  } else if (last_ok_) nextTarget(now);
  else beginAttempt(now, hint_, false, "Once more");
}

// One more round in the count towards the next letter (clean: right first go, no help).
void Tutor::countRound(bool clean) {
  int win = advance_ ? advance_ : 10;  // with adding letters off, still show the last 10
  res_[res_i_] = clean;
  res_i_ = (res_i_ + 1) % win;
  if (res_n_ < win) res_n_++;
  sess_n_++;
  if (clean) sess_good_++;
  if (!stream_) printf_("   Recent: %d/%d right without hints\n", recentGood(), res_n_);
}

// Counts a first attempt and adds the next letter when enough of the recent ones were
// clean (9 in 10) and no letter is still going wrong. True if a letter was added.
bool Tutor::countFirstGo(bool clean) {
  countRound(clean);
  int win = advance_ ? advance_ : 10;
  bool any_weak = false;  // a letter still going wrong: work on that before adding another
  for (int i = 0; i < level_; i++) any_weak = any_weak || weak(i);
  if (!(clean && !any_weak && advance_ && res_n_ == win && recentGood() >= win * 9 / 10 && level_ < maxLevel())) return false;
  level_++;
  res_n_ = res_i_ = 0;
  printf_("\n*** Level up! %d letters. ***\n", level_);
  introduce();
  return true;
}

// Stream: the letter was sent. It clears and the next one is up at once: no check to wait for.
void Tutor::streamHit(uint32_t now) {
  bool clean = first_try_ && chars_ == 1 && !hint_ && sounds_ == 0;
  bool levelUp = false;
  if (first_try_) {
    recordLetters(true);
    if (!is_intro_) levelUp = countFirstGo(clean);
  }
  // Your pace, for the screen's flow: from letters sent unprompted (waiting for one to arrive included), and not from a break.
  uint32_t took = now - listen_t_;
  if (!is_intro_ && !hint_ && sounds_ == 0 && took <= kStreamBreakMs) pace_ms_ += kStreamSmooth * ((float)took - pace_ms_);
  cleared_n_++;
  nextStream(now, levelUp ? "Level up!" : nullptr);
}

// Each letter's own record, from the first go at this target (silently: nothing is shown).
void Tutor::recordLetters(bool full) {
  for (int i = 0; i < n_; i++) {
    int k = indexOf(target_[i]);
    if (k < 0 || strchr(target_, target_[i]) != target_ + i) continue;  // once per letter
    bool right = true;
    for (int j = i; j < n_; j++) right = right && (target_[j] != target_[i] || (first_ok_ & (1u << j)));
    // Sent right but with the rhythm showing, or a new letter just played for you: neither way.
    bool sent_ok = full && chars_ == n_;
    if (!right && sent_ok && (sounds_ == 0 || is_intro_)) {
      due_[k] = round_ + 2;
      continue;
    }
    hist_[k] = (uint16_t)((hist_[k] << 1) | (right ? 0 : 1));
    if (right) {
      setKnow(k, know_[k] + 1);
      if (weak(k) && know_[k] > 1) know_[k] = 1;
      due_[k] = round_ + kGapRounds[know_[k]];
    } else {
      setKnow(k, know_[k] - 2);
      due_[k] = round_ + 2;  // soon, but not the very next round
    }
  }
}

// full: the group was sent as shown (whatever came before it). Otherwise every letter
// of it was sent, with extras or out of order: also a check, then the same group again.
void Tutor::check(uint32_t now, bool full) {
  // Right first go with no help: the only kind that counts towards the next letter.
  bool clean = full && first_try_ && chars_ == n_ && !hint_ && sounds_ == 0;

  if (full) {
    printf_("\nOK  Correct.\n");
    if (n_ > 1) {  // gaps between the letters of the group
      printf_("   Gaps:");
      for (int i = sent_n_ - n_ + 1; i < sent_n_; i++) {
        float g = sent_[i].gap;
        const char* note = g < kShortGap ? "short, aim for 3" : (g > 7 ? "long, fine for now" : "good");
        printf_("  %s>%s %.1f dits (%s)", sent_[i - 1].text, sent_[i].text, (double)g, note);
      }
      printf_("\n");
    }
  } else {
    printf_("\nOK  All the letters. Once more, as a group.\n");
  }

  if (first_try_) recordLetters(full);
  uint32_t pause = full ? kPauseMs : kPartPauseMs;
  bool levelUp = false;
  if (!is_intro_ && first_try_ && countFirstGo(clean)) {
    levelUp = true;
    pause = 2 * kPauseMs;
  }
  first_try_ = false;
  last_ok_ = full;
  setNote(levelUp ? "Level up!" : full ? "Correct" : "Once more");
  st_ = St::Pause;
  pause_until_ = now + pause;
}
