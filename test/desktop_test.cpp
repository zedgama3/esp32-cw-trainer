// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
// Desktop tests for the keyer and decoder (no Arduino needed). Run: ./test/run.sh
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "debounce.h"
#include "decoder.h"
#include "keyer.h"
#include "morse.h"
#include "player.h"
#include "randkey.h"
#include "selftest.h"
#include "tutor.h"

static int failures = 0;
#define CHECK(cond, ...)                                     \
  do {                                                       \
    if (!(cond)) { failures++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
  } while (0)

// ---------- decoder capture ----------
static std::string g_text;
static std::vector<float> g_conf;
static std::vector<std::string> g_words;
static float g_last_wpm = 0, g_last_ratio = 0;

static std::vector<float> g_gaps;
static void capChar(const CwDecoder::Char& ch) {
  for (const char* p = ch.text; *p; p++) { g_text += *p; g_conf.push_back(ch.conf); }
  g_gaps.push_back(ch.gap_before);
}
static void capWord(const CwDecoder::Word& w) {
  g_words.push_back(std::string(w.text, w.len));
  g_text += ' ';
  g_conf.push_back(1);
  g_last_wpm = w.wpm;
  g_last_ratio = w.ratio;
}
static void resetCapture() { g_text.clear(); g_conf.clear(); g_words.clear(); g_gaps.clear(); }

static const std::map<char, std::string> kMorse = {
  {'A', ".-"}, {'B', "-..."}, {'C', "-.-."}, {'D', "-.."}, {'E', "."}, {'F', "..-."},
  {'G', "--."}, {'H', "...."}, {'I', ".."}, {'J', ".---"}, {'K', "-.-"}, {'L', ".-.."},
  {'M', "--"}, {'N', "-."}, {'O', "---"}, {'P', ".--."}, {'Q', "--.-"}, {'R', ".-."},
  {'S', "..."}, {'T', "-"}, {'U', "..-"}, {'V', "...-"}, {'W', ".--"}, {'X', "-..-"},
  {'Y', "-.--"}, {'Z', "--.."}, {'0', "-----"}, {'1', ".----"}, {'2', "..---"},
  {'3', "...--"}, {'4', "....-"}, {'5', "....."}, {'6', "-...."}, {'7', "--..."},
  {'8', "---.."}, {'9', "----."}, {'/', "-..-."}, {'?', "..--.."},
};

// Key timing as (down?, ms) segments.
struct Seg { bool down; double ms; };

struct Style {
  double dit = 60, dah_ratio = 3, char_gap = 3, word_gap = 7, jitter = 0;
};

static std::vector<Seg> render(const std::string& text, const Style& st, std::mt19937& rng) {
  std::normal_distribution<double> n(0, st.jitter);
  auto j = [&](double v) { double x = v * (1 + n(rng)); return x < 5 ? 5 : x; };
  std::vector<Seg> out;
  for (size_t i = 0; i < text.size(); i++) {
    char c = text[i];
    if (c == ' ') continue;
    const std::string& p = kMorse.at(c);
    for (size_t k = 0; k < p.size(); k++) {
      out.push_back({true, j(st.dit * (p[k] == '-' ? st.dah_ratio : 1))});
      if (k + 1 < p.size()) out.push_back({false, j(st.dit)});
    }
    if (i + 1 < text.size()) {
      bool word = text[i + 1] == ' ';
      out.push_back({false, j(st.dit * (word ? st.word_gap : st.char_gap))});
    }
  }
  out.push_back({false, st.dit * 20});  // trailing silence flushes the last word
  return out;
}

static void play(CwDecoder& d, const std::vector<Seg>& segs) {
  double t = 1000;
  for (const Seg& s : segs) {
    double end = t + s.ms;
    for (; t < end; t += 1) d.update((uint32_t)t, s.down);
  }
}

static float minConf() {
  float m = 1;
  for (size_t i = 0; i < g_text.size(); i++) if (g_text[i] != ' ' && g_conf[i] < m) m = g_conf[i];
  return m;
}

// ---------- decoder tests ----------
static void testDecoderExact() {
  printf("decoder: exact 20 WPM, fixed timing\n");
  CwDecoder d; d.begin(capChar, capWord); d.setTiming(60, false); resetCapture();
  std::mt19937 rng(1);
  Style st; st.dit = 60;
  play(d, render("CQ CQ DE K0JIN K", st, rng));
  printf("  got \"%s\" min conf %.2f wpm %.1f\n", g_text.c_str(), minConf(), g_last_wpm);
  CHECK(g_text == "CQ CQ DE K0JIN K ", "text");
  CHECK(minConf() > 0.95f, "conf %.2f", minConf());
  CHECK(std::fabs(g_last_wpm - 20) < 0.5, "wpm %.1f", g_last_wpm);
}

static void testDecoderStraightAdaptive() {
  printf("decoder: straight key, sender 14 WPM ratio 2.7, 10%% jitter, decoder starts at 18\n");
  CwDecoder d; d.begin(capChar, capWord); d.setTiming(1200.0f / 18, true); resetCapture();
  std::mt19937 rng(7);
  Style st; st.dit = 1200.0 / 14; st.dah_ratio = 2.7; st.jitter = 0.10; st.word_gap = 6;
  play(d, render("VVV TEST UR RST 579 579 BK", st, rng));
  printf("  got \"%s\" wpm %.1f ratio %.2f\n", g_text.c_str(), g_last_wpm, g_last_ratio);
  CHECK(g_text.find("UR RST 579 579 BK") != std::string::npos, "tail decoded");
  CHECK(std::fabs(g_last_wpm - 14) < 2, "wpm %.1f", g_last_wpm);
  CHECK(g_last_ratio > 2.3 && g_last_ratio < 3.1, "ratio %.2f", g_last_ratio);
}

static void testDecoderSpeedChange() {
  printf("decoder: straight key jumps from 12 to 25 WPM\n");
  CwDecoder d; d.begin(capChar, capWord); d.setTiming(100, true); resetCapture();
  std::mt19937 rng(3);
  Style slow; slow.dit = 100; slow.jitter = 0.05;
  Style fast; fast.dit = 48; fast.jitter = 0.05;
  play(d, render("PARIS PARIS", slow, rng));
  resetCapture();
  play(d, render("TEST TEST PARIS PARIS", fast, rng));
  printf("  got \"%s\" wpm %.1f\n", g_text.c_str(), g_last_wpm);
  CHECK(g_text.size() >= 12 && g_text.substr(g_text.size() - 12) == "PARIS PARIS ", "recovers");
}

static void testDecoderRunTogether() {
  printf("decoder: rushed char gap (1.9 dits) between C and Q\n");
  CwDecoder d; d.begin(capChar, capWord); d.setTiming(60, false); resetCapture();
  std::vector<Seg> s;
  auto el = [&](const char* p) {
    for (size_t k = 0; p[k]; k++) {
      s.push_back({true, p[k] == '-' ? 180.0 : 60.0});
      if (p[k + 1]) s.push_back({false, 60});
    }
  };
  el("-.-."); s.push_back({false, 114}); el("--.-"); s.push_back({false, 1200});
  play(d, s);
  printf("  got \"%s\" conf C=%.2f Q=%.2f\n", g_text.c_str(), g_conf[0], g_conf[1]);
  CHECK(g_text == "CQ ", "text");
  CHECK(g_conf[0] > 0.95f, "C clean");
  CHECK(g_conf[1] < 0.7f, "Q flagged (%.2f)", g_conf[1]);
  CHECK(g_gaps.size() == 2 && std::fabs(g_gaps[1] - 1.9f) < 0.05f, "gap before Q reported as 1.9 dits");
}

static void testDecoderFarnsworthSending() {
  float k = farnsworthGapScale(20, 10);
  printf("decoder: Farnsworth sending 20/10 (gap scale %.2f)\n", k);
  CHECK(std::fabs(farnsworthGapScale(20, 20) - 1) < 1e-6 && std::fabs(farnsworthGapScale(20, 0) - 1) < 1e-6, "off = 1");
  CHECK(std::fabs(3 * 60 * k - 653.7) < 1.0, "letter gap %.1f ms (ARRL 3ta/19)", 3 * 60 * k);
  CwDecoder d; d.begin(capChar, capWord); d.setTiming(60, false);
  std::mt19937 rng(7);
  Style st; st.char_gap = 3 * k; st.word_gap = 7 * k;
  // Standard decoder: stretched letter gaps (9 dits) read as word breaks
  resetCapture(); play(d, render("CQ CQ", st, rng));
  printf("  scale 1: \"%s\"\n", g_text.c_str());
  CHECK(g_text == "C Q C Q ", "unscaled splits every letter");
  // With the gap scale the same sending decodes right, and gaps report as ~3 / ~7
  d.setGapScale(k); resetCapture(); play(d, render("CQ CQ", st, rng));
  printf("  scale %.2f: \"%s\" gaps", k, g_text.c_str());
  for (float g : g_gaps) printf(" %.2f", g);
  printf("\n");
  CHECK(g_text == "CQ CQ ", "scaled decodes words");
  CHECK(g_gaps.size() == 4 && std::fabs(g_gaps[1] - 3) < 0.05f && std::fabs(g_gaps[2] - 7) < 0.05f, "gaps in stretched dits");
  // A standard 3-dit gap is now "rushed" (about 1 stretched dit) but still separates letters
  Style s3; resetCapture(); play(d, render("CQ", s3, rng));
  CHECK(g_text == "CQ " && g_gaps.size() == 2 && g_gaps[1] < 1.1f, "standard spacing reads as short (%.2f)", g_gaps.size() > 1 ? g_gaps[1] : -1);
}

static void testDecoderBadMark() {
  printf("decoder: ambiguous mark (1.8 dits) in K\n");
  CwDecoder d; d.begin(capChar, capWord); d.setTiming(60, false); resetCapture();
  std::vector<Seg> s = {{true, 180}, {false, 60}, {true, 108}, {false, 60}, {true, 180}, {false, 1200}};
  play(d, s);
  printf("  got \"%s\" conf %.2f\n", g_text.c_str(), g_conf.empty() ? -1 : g_conf[0]);
  CHECK(!g_conf.empty() && g_conf[0] < 0.3f, "low conf");
}

static void testDecoderProsignAndUnknown() {
  printf("decoder: <KN>, 8 dits, unknown pattern\n");
  CwDecoder d; d.begin(capChar, capWord); d.setTiming(60, false); resetCapture();
  std::vector<Seg> s;
  auto el = [&](const char* p) {
    for (size_t k = 0; p[k]; k++) {
      s.push_back({true, p[k] == '-' ? 180.0 : 60.0});
      s.push_back({false, p[k + 1] ? 60.0 : 600.0});
    }
  };
  el("-.--."); el("........"); el("..--");
  play(d, s);
  printf("  got \"%s\"\n", g_text.c_str());
  CHECK(g_words.size() == 3 && g_words[0] == "<KN>" && g_words[1] == "<HH>" && g_words[2] == "*",
        "outputs");
}

// ---------- keyer tests ----------
// Runs the keyer for `ms` with paddle states from f(t); returns marks as "." / "-".
template <class F>
static std::string runKeyer(Keyer& k, int ms, F f) {
  std::string out;
  bool prev = false;
  int start = 0;
  for (int t = 0; t < ms; t++) {
    bool dit, dah;
    f(t, dit, dah);
    bool on = k.update(1000 + t, dit, dah);
    if (on && !prev) start = t;
    if (!on && prev) out += (t - start >= 2 * (int)k.ditMs()) ? '-' : '.';
    prev = on;
  }
  return out;
}

static void testKeyer() {
  printf("keyer\n");
  Keyer k; k.setWpm(20);  // dit = 60 ms

  k.setMode(KeyerMode::IambicB);
  std::string s = runKeyer(k, 600, [](int t, bool& d, bool& h) { d = t < 450; h = false; });
  printf("  hold dit 450 ms -> %s\n", s.c_str());
  CHECK(s == "....", "4 dits (got %s)", s.c_str());

  k.setMode(KeyerMode::IambicB);
  s = runKeyer(k, 1000, [](int t, bool& d, bool& h) { d = h = t < 500; });
  printf("  squeeze 500 ms -> %s\n", s.c_str());
  CHECK(s.size() >= 4 && s.substr(0, 4) == ".-.-", "alternates (got %s)", s.c_str());

  // Squeeze during the first dit, release both before it ends.
  auto brief = [](int t, bool& d, bool& h) { d = t < 40; h = t >= 20 && t < 40; };
  k.setMode(KeyerMode::IambicB);
  s = runKeyer(k, 600, brief);
  printf("  brief squeeze, mode B -> %s\n", s.c_str());
  CHECK(s == ".-", "B sends dit+dah (got %s)", s.c_str());
  k.setMode(KeyerMode::IambicA);
  s = runKeyer(k, 600, brief);
  printf("  brief squeeze, mode A -> %s\n", s.c_str());
  CHECK(s == ".-", "A remembers the touch too (got %s)", s.c_str());

  // Both sides down from the start, let go during the dah (the second element).
  // A stops there: the dit side was held, not newly touched. B adds a dit.
  auto held = [](int t, bool& d, bool& h) { d = h = t < 200; };
  k.setMode(KeyerMode::IambicA);
  s = runKeyer(k, 900, held);
  printf("  squeeze let go during the dah, mode A -> %s\n", s.c_str());
  CHECK(s == ".-", "A stops after the dah (got %s)", s.c_str());
  k.setMode(KeyerMode::IambicB);
  s = runKeyer(k, 900, held);
  printf("  squeeze let go during the dah, mode B -> %s\n", s.c_str());
  CHECK(s == ".-.", "B adds a dit (got %s)", s.c_str());

  // Switchpoint: the dit side lingers 20 ms into the dah (which starts at 120).
  auto linger = [](int t, bool& d, bool& h) { d = t < 140; h = t >= 30 && t < 200; };
  k.setMode(KeyerMode::IambicB);
  s = runKeyer(k, 900, linger);
  CHECK(s == ".-.", "standard B adds a dit for a late release (got %s)", s.c_str());
  k.setSwitchPct(50);  // 30 ms at 20 WPM
  k.setMode(KeyerMode::IambicB);
  s = runKeyer(k, 900, linger);
  printf("  dit side 20 ms late, B with switchpoint 50%% -> %s\n", s.c_str());
  CHECK(s == ".-", "before the switchpoint it adds nothing (got %s)", s.c_str());
  s = runKeyer(k, 900, held);
  CHECK(s == ".-.", "a squeeze held past the switchpoint still adds (got %s)", s.c_str());
  k.setSwitchPct(0);

  // Tap dah during a long dit run, mode B: dah is remembered.
  k.setMode(KeyerMode::IambicB);
  s = runKeyer(k, 800, [](int t, bool& d, bool& h) { d = t < 100; h = t >= 70 && t < 90; });
  printf("  dah tap during dits, mode B -> %s\n", s.c_str());
  CHECK(s == "..-" || s == ".-", "dah inserted (got %s)", s.c_str());

  // Element timing: hold dah, check exact mark/space lengths.
  k.setMode(KeyerMode::IambicB);
  std::vector<int> edges;
  bool prev = false;
  for (int t = 0; t < 800; t++) {
    bool on = k.update(5000 + t, false, t < 400);
    if (on != prev) edges.push_back(t);
    prev = on;
  }
  printf("  hold dah edges:");
  for (int e : edges) printf(" %d", e);
  printf("\n");
  CHECK(edges.size() >= 4 && edges[1] - edges[0] == 180 && edges[2] - edges[1] == 60,
        "dah 180 ms, gap 60 ms");
}

static void testKeyerIntoDecoder() {
  printf("keyer -> decoder: paddle sends 'CQ' with human char spacing\n");
  Keyer k; k.setWpm(20); k.setMode(KeyerMode::IambicB);
  CwDecoder d; d.begin(capChar, capWord); d.setTiming(k.ditMs(), false); resetCapture();
  // C = squeeze starting dah-first: hold dah, add dit; simpler: script per element.
  // Script: press paddles for exactly the element windows the keyer will sample.
  struct Press { int from, to; bool dit; };
  // C (-.-.): dah 0-180, gap, dit 240-300, gap, dah 360-540, gap, dit 600-660
  // Q (--.-) starts after a 3-dit char gap at 660+60+120 = 840 (keyer adds 1 gap itself).
  std::vector<Press> ps = {
    {0, 170, false}, {190, 290, true}, {310, 530, false}, {550, 650, true},
    {840, 1010, false}, {1030, 1190, false}, {1210, 1250, true}, {1330, 1500, false},
  };
  for (int t = 0; t < 3000; t++) {
    bool dit = false, dah = false;
    for (auto& p : ps) if (t >= p.from && t < p.to) (p.dit ? dit : dah) = true;
    d.update(1000 + t, k.update(1000 + t, dit, dah));
  }
  printf("  got \"%s\" min conf %.2f\n", g_text.c_str(), minConf());
  CHECK(g_text == "CQ ", "text");
}


// ---------- player ----------
static std::vector<std::pair<int, int>> playEdges(MorsePlayer& p, int max_ms) {
  std::vector<std::pair<int, int>> marks;  // (start, end) ms
  bool prev = false;
  int st = 0;
  for (int t = 0; t < max_ms && (p.busy() || prev); t++) {
    bool on = p.update(1000 + t);
    if (on && !prev) st = t;
    if (!on && prev) marks.push_back({st, t});
    prev = on;
  }
  return marks;
}

static void testPlayer() {
  printf("player\n");
  MorsePlayer p;
  p.start("KM", 1000, 20, 20);
  auto m = playEdges(p, 5000);
  std::vector<std::pair<int, int>> want = {{0, 180}, {240, 300}, {360, 540}, {720, 900}, {960, 1140}};
  printf("  KM @20:");
  for (auto& e : m) printf(" %d-%d", e.first, e.second);
  printf("\n");
  CHECK(m == want, "KM timing");
  CHECK(!p.busy(), "finished");

  p.start("E E", 1000, 20, 10);
  m = playEdges(p, 10000);
  printf("  'E E' Farnsworth 20/10: word gap %.0f ms (char gap %.0f)\n", p.wordGapMs(), p.charGapMs());
  CHECK(m.size() == 2 && std::abs((m[1].first - m[0].second) - (int)p.wordGapMs()) <= 1, "word gap");
  CHECK(p.charGapMs() > 600 && p.charGapMs() < 700, "char gap ~654 ms");

  printf("  player -> decoder round trip\n");
  CwDecoder d; d.begin(capChar, capWord); d.setTiming(60, false); resetCapture();
  p.start("cq de k0jin <kn>", 1000, 20, 20);
  uint32_t t = 1000;
  for (; p.busy(); t++) d.update(t, p.update(t));
  for (int k = 0; k < 1000; k++, t++) d.update(t, false);
  printf("  got \"%s\"\n", g_text.c_str());
  CHECK(g_text == "CQ DE K0JIN <KN> ", "round trip");
}

static void testMorse() {
  printf("morse table\n");
  char r[40];
  morseRhythm("-.-.", r, sizeof r);
  CHECK(std::string(r) == "dah-di-dah-dit", "rhythm %s", r);
  morseRhythm("--", r, sizeof r);
  CHECK(std::string(r) == "dah-dah", "rhythm %s", r);
  size_t used;
  const char* p = morseFromText("<sk> x", &used);
  CHECK(p && std::string(p) == "...-.-" && used == 4, "prosign parse");
  CHECK(std::string(morseToText("-.-")) == "K", "K");
}

// ---------- tutor ----------
static std::string g_tout, g_played;
static void tPrint(const char* s) { g_tout += s; }
static void tPlay(const char* s) { g_played = s; }

static const char* pat(char c) { size_t u; char s[2] = {c, 0}; return morseFromText(s, &u); }

// Sends `text` letter by letter with the given gap (dits) between letters.
static void tutorSend(Tutor& tu, const std::string& text, float gap, uint32_t& now) {
  for (size_t i = 0; i < text.size(); i++) {
    char s[2] = {text[i], 0};
    tu.onChar(s, pat(text[i]), i ? gap : -1, now);
    now += 400;
  }
}

// Answers the current target correctly, straight away (no hints), and moves to the next one.
static void answerClean(Tutor& tu, uint32_t& now, float gap = 3.2f) {
  std::string t = tu.target();
  tutorSend(tu, t, gap, now);       // the check comes with the last letter
  now += 1000; tu.update(now);      // next target
}

static void testTutor() {
  printf("tutor\n");
  Tutor tu;
  tu.begin(tPrint, tPlay, 12345);
  tu.setLevel(2);
  tu.setGroup(2);
  uint32_t now = 0;
  g_tout.clear();
  g_played.clear();
  tu.start(now);
  CHECK(g_tout.find("New letter: M  dah-dah") != std::string::npos, "intro M");

  // First sight of a letter: played straight away, with its rhythm shown.
  CHECK(g_played == "M", "a new letter is played the first time (got %s)", g_played.c_str());
  CHECK(tu.hintShown(), "and its rhythm is shown");
  CHECK(tu.phase() == Tutor::Phase::Playing, "playing");
  tu.onPlayDone(now);
  tutorSend(tu, "M", 3, now);
  CHECK(tu.phase() == Tutor::Phase::Result && tu.lastOk(), "the check comes the moment the letter is sent");
  CHECK(tu.know(1) == 0, "right after hearing it doesn't count as knowing it (know %d)", tu.know(1));
  now += 1000; tu.update(now);

  // Second time: shown only. Nothing sent -> rhythm after 3 s, sound 3 s after that, never the other way round.
  g_played.clear();
  CHECK(std::string(tu.target()) == "M", "the new letter comes up alone again");
  CHECK(tu.phase() == Tutor::Phase::Listening && g_played.empty(), "not played the second time");
  CHECK(!tu.hintShown(), "no rhythm at first");
  now += 2900; tu.update(now);
  CHECK(!tu.hintShown() && g_played.empty(), "still nothing at 2.9 s");
  now += 200; tu.update(now);
  CHECK(tu.hintShown() && g_played.empty(), "rhythm at 3 s, before any sound");
  CHECK(g_tout.find("Hint: dah-dah") != std::string::npos, "hint text on serial");
  now += 2800; tu.update(now);
  CHECK(g_played.empty(), "no sound yet 2.9 s after the rhythm");
  now += 200; tu.update(now);
  CHECK(g_played == "M", "sound 3 s after the rhythm");
  tu.onPlayDone(now);
  // Left alone, it plays twice more (8 s apart) and then waits quietly.
  int plays = 1;
  for (int i = 0; i < 60; i++) {
    g_played.clear();
    now += 1000; tu.update(now);
    if (!g_played.empty()) { plays++; tu.onPlayDone(now); }
  }
  CHECK(plays == 3, "played 3 times in all, then quiet (got %d)", plays);
  tutorSend(tu, "M", 3, now);
  CHECK(tu.lastOk() && tu.know(1) == 0, "right after the sound: not counted as known");
  now += 1000; tu.update(now);

  // Third time alone, answered straight away: that counts.
  g_played.clear();
  answerClean(tu, now);
  CHECK(tu.know(1) == 1, "right with no help raises know (got %d)", tu.know(1));
  CHECK(strlen(tu.target()) == 2, "then pairs (got %s)", tu.target());
  CHECK(g_played.empty(), "pairs are not played");

  // Nothing is ever marked wrong: a wrong letter just sits there, however long you wait.
  std::string target = tu.target();
  g_tout.clear();
  tutorSend(tu, "R", 3, now);
  for (int i = 0; i < 60; i++) { now += 1000; tu.update(now); }
  CHECK(tu.phase() == Tutor::Phase::Listening && tu.sentCount() == 1, "a wrong letter: still listening a minute later");
  CHECK(g_played.empty() && g_tout.find("X ") == std::string::npos && g_tout.find("Try again") == std::string::npos,
        "no sound and no 'wrong' message");
  // Then the group, sent right: the check, at once. Right, but not first go.
  tutorSend(tu, target, 3, now);
  CHECK(tu.phase() == Tutor::Phase::Result && tu.lastOk(), "the group after a wrong letter: check");
  CHECK(tu.recentTotal() == 1 && tu.recentGood() == 0, "counted, but not as right first go");
  now += 1000; tu.update(now);

  // Short gap: correct, with a note.
  g_tout.clear();
  target = tu.target();
  tutorSend(tu, target, 2.0f, now);
  printf("  short-gap feedback: %s", g_tout.substr(g_tout.find("OK")).c_str());
  CHECK(g_tout.find("Correct") != std::string::npos && g_tout.find("short, aim for 3") != std::string::npos,
        "correct with short-gap note");
  now += 1000; tu.update(now);

  // The better you know the letters, the later the rhythm appears.
  for (int i = 0; i < 4; i++) answerClean(tu, now);
  int weakest = tu.know(0) < tu.know(1) ? tu.know(0) : tu.know(1);
  CHECK(weakest >= 2, "know rises with clean answers (K %d, M %d)", tu.know(0), tu.know(1));
  uint32_t t0 = now;
  now = t0 + 3000 + 1500 * (uint32_t)weakest - 200; tu.update(now);
  CHECK(!tu.hintShown(), "no rhythm before 3 s + 1.5 s per point");
  now = t0 + 3000 + 1500 * 5 + 100; tu.update(now);
  CHECK(tu.hintShown() && g_played.empty(), "rhythm by the longest delay, still no sound");
  // A hinted answer is right but doesn't count towards the next letter.
  g_tout.clear();
  int goodBefore = tu.recentGood();
  answerClean(tu, now);
  CHECK(g_tout.find("Correct") != std::string::npos && tu.recentGood() == goodBefore, "hinted answer is correct, not counted");

  // Nine of ten right first go with no help -> level up to 3 (R), which is played because it's new.
  g_tout.clear();
  g_played.clear();
  for (int i = 0; i < 12 && tu.level() == 2; i++) answerClean(tu, now);
  CHECK(tu.level() == 3, "level up (level %d)", tu.level());
  CHECK(g_tout.find("without hints") != std::string::npos, "score counts unhinted answers");
  CHECK(g_tout.find("New letter: R  di-dah-dit") != std::string::npos, "intro R");
  now += 2000; tu.update(now);
  CHECK(g_played == "R" && tu.phase() == Tutor::Phase::Playing, "R played because it's new");
  // Keying over the example is fine: it doesn't make you wait for it.
  tutorSend(tu, "R", 3, now);
  CHECK(tu.phase() == Tutor::Phase::Result && tu.lastOk(), "keyed over the example: taken");

  // A restart doesn't replay a letter you already know; it does for one you don't.
  Tutor t2;
  t2.begin(tPrint, tPlay, 7);
  t2.setLevel(3);
  t2.setKnow(2, 2);
  g_played.clear();
  t2.start(0);
  CHECK(g_played.empty(), "known newest letter: nothing played at start");
  t2.setKnow(2, 0);
  t2.start(0);
  CHECK(g_played == "R", "unknown newest letter: played at start");

  // Every letter of the group, but not as the group: a check too, then the same group once more.
  Tutor t3;
  t3.begin(tPrint, tPlay, 99);
  t3.setLevel(3);
  t3.setGroup(2);
  for (int i = 0; i < 3; i++) t3.setKnow(i, 3);
  now = 0;
  t3.start(now);
  while (t3.target()[0] == t3.target()[1]) t3.skip(now);
  std::string pair = t3.target();
  std::string swapped = {pair[1], pair[0]};
  g_tout.clear();
  g_played.clear();
  tutorSend(t3, std::string(1, pair[1]), 3, now);
  CHECK(t3.hits() == 2, "the second letter sent first: it lights up (hits %d)", t3.hits());
  tutorSend(t3, std::string(1, pair[0]), 3, now);
  CHECK(t3.hits() == 3 && t3.phase() == Tutor::Phase::Listening, "both letters, wrong order: still listening");
  now += 700; t3.update(now);
  CHECK(t3.phase() == Tutor::Phase::Result && !t3.lastOk(), "a second of silence: the smaller check");
  CHECK(g_tout.find("All the letters") != std::string::npos, "says so on serial");
  // Keying during that pause goes straight to the same group.
  now += 50;
  tutorSend(t3, pair, 3, now);
  CHECK(std::string(t3.target()) == pair && t3.lastOk(), "same group, sent right during the pause: the full check");
  now += 1000; t3.update(now);
  // Wrong then right in one go: the last letters are the answer, no waiting in between.
  while (t3.target()[0] == t3.target()[1]) t3.skip(now);
  pair = t3.target();
  swapped = {pair[1], pair[0]};
  int total = t3.recentTotal(), good = t3.recentGood();
  tutorSend(t3, swapped + pair, 3, now);
  CHECK(t3.lastOk() && t3.recentTotal() == total + 1 && t3.recentGood() == good, "wrong then right: the check, not counted as first go");
  now += 1000; t3.update(now);
  // Having trouble: after three groups' worth of letters the rhythm appears. Never the sound.
  for (int i = 0; i < 5; i++) tutorSend(t3, "S", 3, now);
  CHECK(!t3.hintShown(), "five stray letters: no rhythm yet");
  tutorSend(t3, "S", 3, now);
  CHECK(t3.hintShown(), "six: the rhythm appears");
  for (int i = 0; i < 60; i++) { now += 1000; t3.update(now); }
  CHECK(g_played.empty() && t3.phase() == Tutor::Phase::Listening, "and nothing is played, however long you wait");
  for (int i = 0; i < 20; i++) tutorSend(t3, "S", 3, now);
  tutorSend(t3, t3.target(), 3, now);
  CHECK(t3.lastOk(), "the group after a long run of strays: still the check");
  CHECK(g_tout.find("X ") == std::string::npos && g_tout.find("Try again") == std::string::npos, "nothing was ever called wrong");

  // Your own pace: nothing on a timer; help only when asked for.
  Tutor t4;
  t4.begin(tPrint, tPlay, 5);
  t4.setLevel(3);
  t4.setGroup(2);
  for (int i = 0; i < 3; i++) t4.setKnow(i, 1);
  t4.setOwnPace(true);
  now = 0;
  g_played.clear();
  t4.start(now);
  for (int i = 0; i < 600; i++) { now += 1000; t4.update(now); }
  CHECK(!t4.hintShown() && g_played.empty(), "own pace: ten minutes idle, no hint and no sound");
  // Half an answer waits for you instead of being marked wrong.
  std::string tgt = t4.target();
  tutorSend(t4, tgt.substr(0, 1), 3, now);
  for (int i = 0; i < 120; i++) { now += 1000; t4.update(now); }
  CHECK(t4.phase() == Tutor::Phase::Listening && t4.sentCount() == 1, "own pace: a half-sent answer waits");
  // Asking for help clears what was sent and shows the rhythm; asking again plays it.
  t4.help(now);
  CHECK(t4.sentCount() == 0 && t4.hintShown() && g_played.empty(), "help: cleared, rhythm shown, not played");
  t4.help(now);
  CHECK(g_played == tgt, "help again: played");
  t4.onPlayDone(now);
  tutorSend(t4, tgt, 3, now);
  now += 1100; t4.update(now);
  CHECK(t4.lastOk(), "right after help");
  now += 1300; t4.update(now);
  // Spaced repetition: a letter you get wrong comes back often, one you get right at longer gaps.
  Tutor t8;
  t8.begin(tPrint, tPlay, 4242);
  t8.setLevel(6);
  t8.setGroup(2);
  t8.setAdvance(0);
  for (int i = 0; i < 6; i++) t8.setKnow(i, 3);
  now += 5000;
  t8.start(now);
  int seen[6] = {0}, rSeen = 0, repeats = 0;
  std::string prev;
  auto round8 = [&](bool missR) {
    std::string g = t8.target();
    for (char c : g) seen[strchr(Tutor::kKochOrder, c) - Tutor::kKochOrder]++;
    for (char c : g) if (c != 'R' && prev.find(c) != std::string::npos) repeats++;
    prev = g;
    if (missR && g.find('R') != std::string::npos) {
      std::string wrongR = g;
      wrongR[g.find('R')] = 'S';
      tutorSend(t8, wrongR + g, 3, now);
    } else {
      tutorSend(t8, g, 3, now);
    }
    now += 1000; t8.update(now);
  };
  for (int i = 0; i < 40; i++) round8(true);
  rSeen = seen[2];
  int others = 0;
  for (int i = 0; i < 6; i++) if (i != 2 && seen[i] > others) others = seen[i];
  printf("  40 rounds missing R: seen K %d M %d R %d S %d U %d A %d\n", seen[0], seen[1], seen[2], seen[3], seen[4], seen[5]);
  CHECK(rSeen > others && rSeen >= 15, "the letter going wrong comes up most (R %d, next %d)", rSeen, others);
  CHECK(t8.weak(2) && t8.know(2) <= 1, "and is marked as needing work (know %d)", t8.know(2));
  CHECK(repeats == 0, "a letter sent right doesn't come straight back (%d did)", repeats);
  for (int i = 0; i < 6; i++) CHECK(seen[i] >= 4, "every letter still comes round (letter %d: %d)", i, seen[i]);
  for (int i = 0; i < 6; i++) seen[i] = 0;
  for (int i = 0; i < 30; i++) round8(false);   // R right from now on
  for (int i = 0; i < 6; i++) seen[i] = 0;
  for (int i = 0; i < 40; i++) round8(false);
  printf("  40 rounds all right:  seen K %d M %d R %d S %d U %d A %d\n", seen[0], seen[1], seen[2], seen[3], seen[4], seen[5]);
  CHECK(!t8.weak(2) && seen[2] < rSeen, "once R goes right its gaps grow (was %d, now %d)", rSeen, seen[2]);

  // A letter still wrong 3 in 10 holds back the next letter.
  Tutor t9;
  t9.begin(tPrint, tPlay, 77);
  t9.setLevel(3);
  t9.setGroup(2);
  for (int i = 0; i < 3; i++) t9.setKnow(i, 2);
  for (int i = 0; i < 3; i++) t9.setHistory(i, 0x7);
  CHECK(t9.weak(0), "three wrong of the last ten: needs work");
  t9.start(now);
  for (int i = 0; i < 10; i++) answerClean(t9, now);
  CHECK(t9.level() == 3, "ten right, but a letter still needs work: no new letter yet");
  for (int i = 0; i < 40 && t9.level() == 3; i++) answerClean(t9, now);
  CHECK(t9.level() == 4 && !t9.weak(0) && !t9.weak(1) && !t9.weak(2), "added once every letter's record is clean again");

  // Stuck on a pair with one letter never sent: drop to that letter, then the pair again.
  Tutor t10;
  t10.begin(tPrint, tPlay, 31);
  t10.setLevel(3);
  t10.setGroup(2);
  for (int i = 0; i < 3; i++) t10.setKnow(i, 2);
  t10.start(now);
  while (t10.target()[0] == t10.target()[1]) t10.skip(now);
  pair = t10.target();
  g_played.clear();
  for (int i = 0; i < 3; i++) tutorSend(t10, std::string(1, pair[0]) + "S", 3, now);
  CHECK(std::string(t10.target()) == std::string(1, pair[1]) && t10.hintShown() && g_played.empty(),
        "one letter never sent: just that letter, rhythm shown, not played (got %s)", t10.target());
  CHECK(t10.phase() == Tutor::Phase::Listening && t10.sentCount() == 0, "and it's ready for it");
  tutorSend(t10, std::string(1, pair[1]), 3, now);
  CHECK(t10.lastOk(), "the single letter: check");
  now += 1000; t10.update(now);
  CHECK(std::string(t10.target()) == pair && t10.hintShown(), "then the pair again (got %s)", t10.target());
  tutorSend(t10, pair, 3, now);
  now += 1000; t10.update(now);
  CHECK(t10.lastOk() && t10.recentTotal() == 1 && t10.recentGood() == 0, "the pair, right: moves on, counted once, not as first go");
  // All its letters sent but never as the group: it stays a group (the rhythm appears).
  while (t10.target()[0] == t10.target()[1]) t10.skip(now);
  pair = t10.target();
  for (int i = 0; i < 3; i++) { tutorSend(t10, std::string(1, pair[1]) + "S", 3, now); tutorSend(t10, std::string(1, pair[0]), 3, now); if (t10.phase() != Tutor::Phase::Listening) break; }
  CHECK(std::string(t10.target()) == pair, "both letters sent: stays the pair");

  // A longer run before a letter is added (setAdvance), and never.
  Tutor t5;
  t5.begin(tPrint, tPlay, 6);
  for (int i = 0; i < 2; i++) t5.setKnow(i, 1);
  t5.setAdvance(20);
  now += 5000;
  t5.start(now);
  for (int i = 0; i < 19; i++) answerClean(t5, now);
  CHECK(t5.level() == 2 && t5.recentTotal() == 19, "advance 20: 19 right, no new letter yet (level %d, %d counted)", t5.level(), t5.recentTotal());
  answerClean(t5, now);
  CHECK(t5.level() == 3, "advance 20: new letter after 20 (level %d)", t5.level());
  Tutor t6;
  t6.begin(tPrint, tPlay, 7);
  for (int i = 0; i < 2; i++) t6.setKnow(i, 1);
  t6.setAdvance(0);
  t6.start(now);
  for (int i = 0; i < 60; i++) answerClean(t6, now);
  CHECK(t6.level() == 2 && t6.recentTotal() == 10, "advance 0: no letter added (level %d)", t6.level());
  t6.setAdvance(5);
  CHECK(t6.advance() == 10 && t6.recentTotal() == 0, "advance is at least 10; changing it restarts the count");

  // Stream: a line of letters; sending the one at the head clears it at once.
  Tutor t7;
  t7.begin(tPrint, tPlay, 99);
  t7.setLevel(3);
  for (int i = 0; i < 3; i++) t7.setKnow(i, 2);
  t7.setStream(true);
  now += 5000;
  g_played.clear();
  t7.start(now);
  std::string cur = t7.target(), nxt = t7.next();
  CHECK(cur.size() == 1 && (int)nxt.size() == Tutor::kAhead && cur[0] != nxt[0] && t7.phase() == Tutor::Phase::Listening,
        "stream: one letter to send and a line behind it (%s, %s)", cur.c_str(), nxt.c_str());
  tutorSend(t7, nxt.substr(0, 1), 3, now);  // the next letter sent early: not what is being asked for
  CHECK(cur == t7.target() && t7.sentCount() == 1 && t7.phase() == Tutor::Phase::Listening, "stream: another letter leaves it where it is");
  t7.onChar("#", "-.---", 3, now);  // two letters run together decode as something else
  CHECK(cur == t7.target() && nxt == t7.next() && t7.clearedCount() == 0, "stream: letters run together clear nothing");
  tutorSend(t7, cur, 3, now);
  CHECK(nxt[0] == t7.target()[0] && nxt.substr(1) == std::string(t7.next()).substr(0, Tutor::kAhead - 1) && t7.clearedCount() == 1 &&
        t7.sentCount() == 0 && t7.phase() == Tutor::Phase::Listening,
        "stream: sent, so it clears and the line moves up at once");
  CHECK(t7.recentTotal() == 1 && t7.recentGood() == 0, "stream: that one wasn't right first go");
  int twice = 0, broken = 0;
  for (int i = 0; i < 8; i++) {
    cur = t7.target(); nxt = t7.next();
    if (cur[0] == nxt[0]) twice++;
    for (int j = 1; j < Tutor::kAhead; j++) if (nxt[j] == nxt[j - 1]) twice++;
    tutorSend(t7, cur, 3, now);
    if (nxt[0] != t7.target()[0]) broken++;
  }
  CHECK(twice == 0 && broken == 0, "stream: never the same letter twice running, and the line comes in the order shown");
  CHECK(g_played.empty() && t7.level() == 3, "stream: nothing played, no new letter yet");
  // 9 of the last 10 right first go: the new letter joins the end of the line, and has its rhythm showing when it reaches the head.
  for (int i = 0; i < 30 && t7.level() == 3; i++) tutorSend(t7, t7.target(), 3, now);
  CHECK(t7.level() == 4 && t7.next()[Tutor::kAhead - 1] == 'S' && g_played.empty() && t7.phase() == Tutor::Phase::Listening,
        "stream: the new letter joins the end of the line, not played yet (level %d, line %s)", t7.level(), t7.next());
  for (int i = 0; i < Tutor::kAhead - 1; i++) tutorSend(t7, t7.target(), 3, now);
  CHECK(g_played.empty() && t7.next()[0] == 'S', "stream: still not played while it is behind the head");
  tutorSend(t7, t7.target(), 3, now);
  CHECK(std::string(t7.target()) == "S" && g_played.empty() && t7.phase() == Tutor::Phase::Listening && t7.hintShown(),
        "stream: its rhythm is showing when it reaches the head, and nothing is played");
  uint16_t before = t7.clearedCount();
  tutorSend(t7, "S", 3, now);
  CHECK(t7.clearedCount() == before + 1 && std::string(t7.target()) != "S", "stream: and it clears like any other");
  // The line's speed settles to yours; a break doesn't count.
  t7.setAdvance(0);  // no more new letters for the rest of this
  for (int i = 0; i < 30; i++) { now += 600; tutorSend(t7, t7.target(), 3, now); }  // a letter a second
  uint32_t flow = t7.streamMs();
  CHECK(flow > 950 && flow < 1100, "stream: a letter a second, so the line settles to one a second (%u ms)", (unsigned)flow);
  uint32_t slow = t7.streamMs();
  now += 3000; tutorSend(t7, t7.target(), 3, now);
  slow = t7.streamMs();
  CHECK(slow > flow && slow < flow + 500, "stream: one slow letter moves the speed only a little (%u ms)", (unsigned)slow);
  for (int i = 0; i < 30; i++) { now += 600; tutorSend(t7, t7.target(), 3, now); }
  flow = t7.streamMs();
  // Nothing sent: nothing happens. No rhythm, no sound, however long.
  g_played.clear();
  for (int i = 0; i < 600; i++) { now += 1000; t7.update(now); }
  CHECK(!t7.hintShown() && g_played.empty() && t7.phase() == Tutor::Phase::Listening, "stream: ten minutes away, no rhythm and nothing played");
  tutorSend(t7, t7.target(), 3, now);
  CHECK(t7.streamMs() == flow, "stream: the break isn't taken as your pace");
  // Help is still there when asked for, and the rhythm appears quietly after a few misses.
  cur = t7.target();
  t7.help(now);
  CHECK(t7.hintShown() && g_played.empty(), "stream: help shows the rhythm");
  t7.help(now);
  CHECK(g_played.empty() && t7.phase() == Tutor::Phase::Listening, "stream: help again plays nothing");
  tutorSend(t7, cur.c_str(), 3, now);
  tutorSend(t7, "E", 3, now);
  t7.showHint();
  CHECK(t7.hintShown() && t7.sentCount() == 1 && g_played.empty(), "stream: the head at the end of the screen shows the rhythm and keeps what was sent");
  tutorSend(t7, t7.target(), 3, now);
  before = t7.clearedCount();
  t7.skip(now);
  CHECK(t7.clearedCount() == before && t7.sentCount() == 0 && !t7.hintShown(), "stream: a skipped letter isn't counted as cleared");
  // Back to groups: no line.
  t7.setStream(false);
  t7.start(now);
  CHECK(std::string(t7.next()).empty(), "groups: no line of letters");

  // Stream with a weak letter (wrong 3 of its last 10): it holds back the next letter, says
  // so (holding()), and comes back at a short, steady gap until its record improves.
  Tutor t11;
  t11.begin(tPrint, tPlay, 4242);
  t11.setLevel(10);
  for (int i = 0; i < 10; i++) t11.setKnow(i, 1);
  const char weakc = Tutor::kKochOrder[4];
  t11.setKnow(4, 0);
  t11.setHistory(4, 0x7);  // the last three times: wrong
  t11.setStream(true);
  CHECK(t11.holding() == weakc, "stream: the weak letter is the one holding (%c)", t11.holding() ? t11.holding() : '-');
  t11.start(now);
  int last = -1, maxGap = 0, seenW = 0, clearedAt = -1, addedAt = -1;
  for (int i = 0; i < 200 && addedAt < 0; i++) {
    if (t11.target()[0] == weakc && clearedAt < 0) {
      if (last >= 0 && i - last > maxGap) maxGap = i - last;
      last = i;
      seenW++;
    }
    tutorSend(t11, t11.target(), 3, now);
    if (clearedAt < 0 && !t11.holding()) clearedAt = i;
    if (t11.level() == 11) addedAt = i;
  }
  printf("  weak letter: %d times, longest gap %d letters, clear after %d, new letter after %d\n", seenW, maxGap, clearedAt, addedAt);
  CHECK(maxGap > 0 && maxGap <= Tutor::kAhead + 3, "stream: a weak letter comes back every few letters (longest gap %d)", maxGap);
  CHECK(clearedAt >= 0 && addedAt >= clearedAt, "stream: once its record improves, the next letter is added (%d, %d)", clearedAt, addedAt);
}

// ---------- self-test scripts ----------
// Runs one case the way the board's keyer task does (1 ms steps): pin levels ->
// Debounce (5 ms) -> Keyer -> CwDecoder. `wobble` moves every press edge by a
// random -1..+1 ms, standing in for the board's tick jitter.
static std::string runSelfTest(int i, int wobble_seed) {
  static StPress p[selftest::kMaxPress];
  uint32_t end = 0;
  int n = selftest::build(i, p, selftest::kMaxPress, &end);
  if (n < 0) return "<overflow>";
  if (wobble_seed) {
    std::mt19937 rng(wobble_seed);
    std::uniform_int_distribution<int> w(-1, 1);
    for (int k = 0; k < n; k++) {
      p[k].on += 2 + w(rng);
      p[k].off += 2 + w(rng);
      if (p[k].off <= p[k].on) p[k].off = p[k].on + 1;
    }
  }
  const StCase& c = selftest::info(i);
  Keyer k;
  k.setWpm(c.wpm);
  k.setMode(c.mode == 'A' ? KeyerMode::IambicA : c.mode == 'B' ? KeyerMode::IambicB : KeyerMode::Straight);
  k.setSwitchPct(c.sp);
  CwDecoder d;
  d.begin(capChar, capWord);
  d.setTiming(k.ditMs(), c.mode == 'S');
  Debounce tip(5), ring(5);
  resetCapture();
  const uint32_t t0 = 1000;
  for (uint32_t now = 0; now < t0 + end + 1500; now++) {
    bool dit = false, dah = false;
    if (now >= t0) selftest::levels(p, n, now - t0, &dit, &dah);
    bool t = tip.update(dit, now), r = ring.update(dah, now);
    bool key = c.mode == 'S' ? k.update(now, t, false) : k.update(now, t, r);
    d.update(now, key);
  }
  std::string got = g_text;
  while (!got.empty() && got.back() == ' ') got.pop_back();
  return got;
}

static void testSelfTestScripts() {
  printf("self-test scripts (keyer + decoder model):\n");
  for (int i = 0; i < selftest::count(); i++) {
    const StCase& c = selftest::info(i);
    std::string got = runSelfTest(i, 0);
    int wobble_fail = 0;
    for (int seed = 1; seed <= 20; seed++) if (runSelfTest(i, seed) != got) wobble_fail++;
    printf("  %-28s %c  expect %-6s got %-8s%s\n", c.id, c.mode, c.expect, got.c_str(),
           wobble_fail ? "  (unstable with 1 ms wobble!)" : "");
    CHECK(got == c.expect, "self-test %s: expected '%s', got '%s'", c.id, c.expect, got.c_str());
    CHECK(wobble_fail == 0, "self-test %s: %d of 20 wobbled runs differ", c.id, wobble_fail);
  }
}

// ---------- random Iambic B sending ----------
struct RandomResult {
  int groups = 0, wrong = 0, built = 0;
  uint32_t chars = 0;
  uint16_t tight = 0;
  std::string tight_text, first_bad;
};

// Keys random groups for `seconds` of keying time through pin levels -> Debounce ->
// Keyer -> CwDecoder, the way the board's `z b` does. The pins are given the
// board's faults: every edge lands up to 1 ms early or late, and a release takes
// up to 2 ms more to be seen (the pull-up raising the line).
static RandomResult runRandom(double seconds, uint32_t seed, uint8_t wpm, uint8_t sp, KeyerMode mode = KeyerMode::IambicB,
                              int keyer_sp = -1) {
  RandomResult res;
  RandomKeying rk;
  rk.begin(seed, wpm, sp);
  Keyer k;
  k.setWpm(wpm);
  k.setSwitchPct((uint8_t)(keyer_sp < 0 ? sp : keyer_sp));
  k.setMode(mode);
  CwDecoder d;
  d.begin(capChar, capWord);
  d.setTiming(k.ditMs(), false);
  Debounce tip(5), ring(5);
  std::mt19937 rng(seed * 7919u + 1);
  std::uniform_int_distribution<int> w(-1, 1), rise(0, 2);
  static StPress p[selftest::kMaxPress];
  uint32_t now = 0;
  double keyed = 0;
  while (keyed < seconds * 1000) {
    char text[RandomKeying::kTextMax];
    uint32_t end = 0;
    int n = rk.next(p, selftest::kMaxPress, text, sizeof(text), &end);
    if (n < 0) { res.built++; break; }
    for (int i = 0; i < n; i++) {
      p[i].on += 2 + w(rng);
      p[i].off += 2 + w(rng) + rise(rng);
    }
    resetCapture();
    const uint32_t t0 = now + 500, stop = t0 + end + 12 * k.ditMs() + 300;
    for (; now < stop; now++) {
      bool dit = false, dah = false;
      if (now >= t0) selftest::levels(p, n, now - t0, &dit, &dah);
      d.update(now, k.update(now, tip.update(dit, now), ring.update(dah, now)));
    }
    std::string got = g_text;
    while (!got.empty() && got.back() == ' ') got.pop_back();
    res.groups++;
    if (got != text) {
      res.wrong++;
      if (res.first_bad.empty()) res.first_bad = std::string("group ") + std::to_string(res.groups) + " sent " + text + " got " + got;
    }
    keyed += end;
  }
  res.chars = rk.chars();
  res.tight = rk.tightMs();
  res.tight_text = rk.tightText();
  return res;
}

// seconds = keying time per speed and switchpoint (./test/run.sh <seconds> for a longer soak).
static void testRandomKeying(double seconds) {
  printf("random Iambic B sending (%.0f s of keying per row)\n", seconds);
  const uint8_t wpms[] = {5, 12, 20, 28, 40}, sps[] = {0, 50, 100};
  uint32_t seed = 1;
  for (uint8_t wpm : wpms) {
    for (uint8_t sp : sps) {
      RandomResult r = runRandom(seconds, seed, wpm, sp);
      printf("  %2u WPM, switchpoint %3u%%: %5u characters, %d wrong, tightest window %3u ms (%s)\n", (unsigned)wpm,
             (unsigned)sp, (unsigned)r.chars, r.wrong, (unsigned)r.tight, r.tight_text.c_str());
      CHECK(r.built == 0, "random keying: a group couldn't be planned (seed %u, %u WPM, sp %u)", (unsigned)seed, (unsigned)wpm, (unsigned)sp);
      CHECK(r.wrong == 0, "random keying, seed %u, %u WPM, sp %u: %d of %d groups wrong; first: %s", (unsigned)seed,
            (unsigned)wpm, (unsigned)sp, r.wrong, r.groups, r.first_bad.c_str());
      CHECK(r.chars >= morseCount() || seconds < 120, "random keying: every character sent");
      seed++;
    }
  }
  // The same seed gives the same presses.
  RandomKeying a, b;
  a.begin(99, 20, 0);
  b.begin(99, 20, 0);
  static StPress pa[selftest::kMaxPress], pb[selftest::kMaxPress];
  char ta[RandomKeying::kTextMax], tb[RandomKeying::kTextMax];
  uint32_t ea, eb;
  int na = a.next(pa, selftest::kMaxPress, ta, sizeof(ta), &ea), nb = b.next(pb, selftest::kMaxPress, tb, sizeof(tb), &eb);
  CHECK(na == nb && na > 0 && !strcmp(ta, tb) && !memcmp(pa, pb, sizeof(StPress) * na), "random keying repeats for a seed");
  // The test must be able to fail: the same presses into a keyer with other rules come out wrong.
  RandomResult ra = runRandom(60, 5, 20, 0, KeyerMode::IambicA);
  printf("  the same sending into Iambic A: %d of %d groups wrong (expected: B's squeezes need B)\n", ra.wrong, ra.groups);
  CHECK(ra.wrong > 0, "random B keying should not survive Iambic A");
  RandomResult rs = runRandom(60, 5, 20, 100, KeyerMode::IambicB, 0);
  printf("  sending planned for switchpoint 100%% into standard B: %d of %d groups wrong\n", rs.wrong, rs.groups);
  CHECK(rs.wrong > 0, "sending that relies on the switchpoint should not survive standard B");
}

int main(int argc, char** argv) {
  double random_seconds = argc > 1 ? atof(argv[1]) : 300;
  testRandomKeying(random_seconds);
  testSelfTestScripts();
  testMorse();
  testPlayer();
  testTutor();
  testKeyer();
  testKeyerIntoDecoder();
  testDecoderExact();
  testDecoderStraightAdaptive();
  testDecoderSpeedChange();
  testDecoderRunTogether();
  testDecoderFarnsworthSending();
  testDecoderBadMark();
  testDecoderProsignAndUnknown();
  printf(failures ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", failures);
  return failures ? 1 : 0;
}
