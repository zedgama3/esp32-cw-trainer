// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
// CW Trainer (ESP-IDF): keyer + sidetone + decoder + echo tutor, on the serial monitor.
//
// Tasks:
//   keyer   (KEYER_PRIORITY, every 1 ms): paddles, keyer, Morse playback, sidetone,
//           decoder. Never blocks; output goes into g_events without waiting.
//   console (low priority): prints decoder output, runs the tutor, reads commands,
//           saves settings. Sends settings (g_settings) and text to play (g_play)
//           to the keyer task.
//
// Commands (type in `idf.py monitor`, end with Enter):
//   w <5-40>      WPM (keyer, and character speed of playback)
//   f <wpm>       Farnsworth: overall playback speed, slower than w (0 = off).
//                 Your sending uses the same value unless set apart with k.
//   k <wpm> | k = Farnsworth expected in your sending, separate from f (decoder word
//                 breaks and reported gaps use the stretched spacing); k = re-links to f
//   p <200-2000>  sidetone pitch, Hz
//   m a|b|s       Iambic A, Iambic B, straight key (tip; ring when swapped)
//   y <0-100>     Iambic B switchpoint: how far into an element (% of a dit) before a
//                 held other side counts. 0 = standard B; higher forgives a late release.
//   x             swap dit/dah paddles
//   j             toggle the JSON line printed after each word
//   t             buzzer test (tells an active buzzer from a passive one)
//   e             start the echo tutor;  r replay, n skip, q quit
//   l <n>         tutor level (letters known, Koch order)
//   g <1-5>       tutor group size
//   s <text>      play text as Morse ("s" alone stops playback)
//   z | z 0       self-test: plays scripted paddle presses on the paddle pins (open
//                 drain) and checks what the keyer + decoder make of them; z 0 stops.
//                 Hands off the paddle while it runs (about 40 s).
//   z b [s] [seed] random Iambic B test for s seconds (default 60): every character in
//                 shuffled order, keyed with random timing inside what the keyer's
//                 rules allow, at the current speed and switchpoint. The same seed
//                 repeats the same presses (also in ./test/run.sh).
//   o 1 | o 0     web mode on/off: output becomes one JSON object per line (for the
//                 web page; see web/PROTOCOL.md). Not saved: a reset turns it off.
//   i <0-60>      the watch: minutes without use before it turns itself off (0 = never).
//                 Holding its PWR button turns it off at any time.
//   ?             show settings

#include <atomic>
#include <cstdarg>
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_app_desc.h"
#include "esp_err.h"
#ifdef CONFIG_IDF_TARGET_ESP32S3
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#endif
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "config.h"
#include "ble.h"
#include "debounce.h"
#include "decoder.h"
#include "keyer.h"
#include "out.h"
#include "player.h"
#include "randkey.h"
#include "selftest.h"
#include "tutor.h"
#include "ui.h"

namespace {

struct Settings {
  uint8_t wpm;
  uint8_t farns;   // overall playback WPM; 0 or >= wpm = no Farnsworth
  uint16_t pitch;
  char mode;       // 'A', 'B', 'S'
  bool swap;
  bool json;
  uint8_t fsend;   // Farnsworth overall WPM expected in your sending (used when !flink)
  bool flink;      // sending uses the same Farnsworth as playback
  uint8_t pace;    // tutor: 0 timed hints, 1 your own pace (no timed hints), 2 stream (one letter, the next shown)
  char hint;       // screen only: rhythm under the tutor's letters, 'B' bars, 'W' words, 'O' off
  uint8_t sleep;   // the watch: minutes without use before it turns off (0 = never)
  uint8_t sp;      // Iambic B switchpoint, % of a dit (0 = standard B)
};

uint8_t sendFarns(const Settings& s) { return s.flink ? s.farns : s.fsend; }

float sendGapScale(const Settings& s) { return farnsworthGapScale(s.wpm, sendFarns(s)); }

struct Event {
  enum Type : uint8_t { Char, Word, PlayDone, SelfTest, RandTest } type;
  char s[8];
  char pat[10];
  float conf;
  float gap;
  CwDecoder::Word word;
  int16_t st;      // SelfTest: case index; -1 = started, -2 = finished, -3 = aborted
  uint8_t st_ok;   // SelfTest: case passed / number passed (finished); PlayDone: 1 = paddle break-in
  char st_got[24]; // SelfTest: decoded text
  // RandTest: st = group number (from 0), -2 = finished, -3 = stopped; st_ok and st_got as above
  char st_exp[RandomKeying::kTextMax];  // the group as sent
  uint32_t st_chars;                    // finished: characters sent
  uint16_t st_groups, st_wrong;         // finished: groups sent, groups that came out wrong
  uint16_t st_tight;                    // finished: narrowest timing window used, ms
  char st_tightc[8];                    //           and its character
};

struct Edge {
  uint32_t ts;     // ms since boot
  uint8_t down;    // 1 = tone on / contact closed
  char src;        // tone: 'k' = you, 'p' = playback; contacts: 'd' = dit side, 'h' = dah side
  uint8_t bounce;  // contacts: chatter (raw changes the debounce ignored) since the last edge
};

struct PlayReq {
  char text[MorsePlayer::kMaxText + 1];  // empty = stop playback
};

QueueHandle_t g_events;    // keyer -> console
QueueHandle_t g_settings;  // console -> keyer (length 1, overwritten)
QueueHandle_t g_play;      // console -> keyer (length 1, overwritten)
QueueHandle_t g_edges;     // keyer -> console, web mode only
std::atomic<bool> g_web{false};  // JSON output for the web page
Settings g_cfg;            // owned by the console task after startup
nvs_handle_t g_nvs;
std::atomic<bool> g_buzzerTest{false};  // console -> keyer: run the buzzer test
std::atomic<int> g_selfTestCmd{0};      // console -> keyer: 1 = start the self-test, 2 = stop, 3 = start the random test
std::atomic<uint32_t> g_randSecs{60};   // random test: how long, and its seed
std::atomic<uint32_t> g_randSeed{1};
std::atomic<bool> g_selfTestBusy{false};
std::atomic<bool> g_dark{false};        // console -> keyer: the screen is dark, so a paddle press only wakes it
std::atomic<uint32_t> g_activeMs{0};    // when the device was last used (paddle, playback, touch, command): the sleep timer

// Self-test capture (keyer task only): decoded text goes here instead of to the console.
bool g_stCapture = false;
char g_stGot[24];
size_t g_stLen = 0;
void stAppend(const char* t) {
  for (; *t && g_stLen + 1 < sizeof(g_stGot); t++) g_stGot[g_stLen++] = *t;
  g_stGot[g_stLen] = 0;
}
Tutor g_tutor;             // console task only

uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

KeyerMode modeFrom(char m) {
  switch (m) {
    case 'A': return KeyerMode::IambicA;
    case 'S': return KeyerMode::Straight;
    default:  return KeyerMode::IambicB;
  }
}

// ---------- board pins that only need a fixed level ----------
[[maybe_unused]] void boardPinHold(int pin, int level) {
  gpio_set_level((gpio_num_t)pin, level);
  gpio_set_direction((gpio_num_t)pin, GPIO_MODE_OUTPUT);
  gpio_set_level((gpio_num_t)pin, level);
}

// ---------- sidetone (LEDC) ----------
const ledc_mode_t kLedcMode = LEDC_LOW_SPEED_MODE;
const ledc_timer_t kLedcTimer = LEDC_TIMER_0;
const ledc_channel_t kLedcChannel = LEDC_CHANNEL_0;

void toneInit() {
  ledc_timer_config_t t = {};
  t.speed_mode = kLedcMode;
  t.duty_resolution = (ledc_timer_bit_t)LEDC_RES_BITS;
  t.timer_num = kLedcTimer;
  t.freq_hz = DEFAULT_PITCH_HZ;
  t.clk_cfg = LEDC_USE_XTAL_CLK;  // 40 MHz keeps the divider in range down to ~153 Hz at 8 bits
  ESP_ERROR_CHECK(ledc_timer_config(&t));

  ledc_channel_config_t c = {};
  c.gpio_num = PIN_BUZZER;
  c.speed_mode = kLedcMode;
  c.channel = kLedcChannel;
  c.timer_sel = kLedcTimer;
  c.duty = 0;
  c.hpoint = 0;
  ESP_ERROR_CHECK(ledc_channel_config(&c));
}

void toneDuty(uint32_t duty) {
  ledc_set_duty(kLedcMode, kLedcChannel, duty);
  ledc_update_duty(kLedcMode, kLedcChannel);
}

void toneSet(bool on) { toneDuty(on ? (1u << (LEDC_RES_BITS - 1)) : 0); }

void tonePitch(uint16_t hz) {
  esp_err_t err = ledc_set_freq(kLedcMode, kLedcTimer, hz);
  if (err != ESP_OK) printf("\npitch %u Hz failed: %s\n", (unsigned)hz, esp_err_to_name(err));
}

// ---------- decoder callbacks (run in the keyer task; must not block) ----------
void onChar(const CwDecoder::Char& c) {
  if (g_stCapture) { stAppend(c.text); return; }
  Event e = {};
  e.type = Event::Char;
  snprintf(e.s, sizeof(e.s), "%s", c.text);
  snprintf(e.pat, sizeof(e.pat), "%s", c.pattern);
  e.conf = c.conf;
  e.gap = c.gap_before;
  xQueueSend(g_events, &e, 0);
}

void onWord(const CwDecoder::Word& w) {
  if (g_stCapture) { stAppend(" "); return; }
  Event e = {};
  e.type = Event::Word;
  e.word = w;
  xQueueSend(g_events, &e, 0);
}

// ---------- keyer task ----------
void keyerTask(void*) {
  gpio_config_t io = {};
  io.pin_bit_mask = (1ULL << PIN_DIT) | (1ULL << PIN_DAH);
  // Input + open-drain output: the output idles released (high-Z, pulled up), so the
  // paddle works as normal; the self-test pulls a pin low exactly like the paddle does.
  gpio_set_level((gpio_num_t)PIN_DIT, 1);
  gpio_set_level((gpio_num_t)PIN_DAH, 1);
  io.mode = GPIO_MODE_INPUT_OUTPUT_OD;
  io.pull_up_en = GPIO_PULLUP_ENABLE;
  io.pull_down_en = GPIO_PULLDOWN_DISABLE;
  io.intr_type = GPIO_INTR_DISABLE;
  ESP_ERROR_CHECK(gpio_config(&io));
  gpio_set_level((gpio_num_t)PIN_DIT, 1);
  gpio_set_level((gpio_num_t)PIN_DAH, 1);

  Debounce tip(DEBOUNCE_MS), ring(DEBOUNCE_MS);
  Keyer keyer;
  CwDecoder decoder;
  decoder.begin(onChar, onWord);
  MorsePlayer player;

  Settings cur = {};
  bool have = false, toneOn = false;
  bool lastDit = false, lastDah = false;  // contacts as last reported (after swap)
  bool wakePress = false;                 // this press woke the screen: it keys nothing, until the paddle is let go

  // Self-test state
  static StPress stP[selftest::kMaxPress];
  int stIdx = -1, stN = 0, stPass = 0;
  uint32_t stT0 = 0, stEnd = 0;
  // Random test (shares the self-test's pin driving and capture)
  static RandomKeying rk;
  static char rtText[RandomKeying::kTextMax];
  bool stRand = false;
  uint32_t rtUntil = 0;
  uint16_t rtGroups = 0, rtWrong = 0;

  auto applySettings = [&](const Settings& s) {
    keyer.setWpm(s.wpm);
    keyer.setSwitchPct(s.sp);
    keyer.setMode(modeFrom(s.mode));
    // Keyer marks are exact, so the decoder uses the keyer's timing.
    // A straight key needs the decoder to learn the sender's timing.
    decoder.setTiming(keyer.ditMs(), keyer.mode() == KeyerMode::Straight);
    decoder.setGapScale(sendGapScale(s));
  };
  auto stPost = [&](int16_t idx, uint8_t ok, const char* got) {
    Event e = {};
    e.type = Event::SelfTest;
    e.st = idx;
    e.st_ok = ok;
    snprintf(e.st_got, sizeof(e.st_got), "%s", got ? got : "");
    xQueueSend(g_events, &e, 0);
  };
  auto stBegin = [&](int i, uint32_t now) {
    const StCase& c = selftest::info(i);
    keyer.setWpm(c.wpm);
    keyer.setSwitchPct(c.sp);
    keyer.setMode(modeFrom(c.mode));
    decoder.setTiming(keyer.ditMs(), c.mode == 'S');
    decoder.setGapScale(1);
    uint32_t end = 0;
    stN = selftest::build(i, stP, selftest::kMaxPress, &end);
    if (stN < 0) stN = 0;
    stT0 = now + 500;                        // let the previous case's last word flush
    stEnd = stT0 + end + (c.mode == 'S' ? 1500 : 12 * keyer.ditMs() + 300);
    stIdx = i;
  };
  // Random test: the next group, keyed at the user's speed and switchpoint in Iambic B.
  auto rtBegin = [&](uint32_t now) {
    uint32_t end = 0;
    stN = rk.next(stP, selftest::kMaxPress, rtText, sizeof(rtText), &end);
    if (stN < 0) { stN = 0; snprintf(rtText, sizeof(rtText), "(not built)"); }
    stT0 = now + 500;
    stEnd = stT0 + end + 12 * keyer.ditMs() + 300;
    stIdx = 0;
  };
  auto stFinish = [&](bool aborted) {
    gpio_set_level((gpio_num_t)PIN_DIT, 1);
    gpio_set_level((gpio_num_t)PIN_DAH, 1);
    g_stCapture = false;
    stIdx = -1;
    applySettings(cur);
    if (stRand) {
      Event e = {};
      e.type = Event::RandTest;
      e.st = aborted ? -3 : -2;
      e.st_chars = rk.chars();
      e.st_groups = rtGroups;
      e.st_wrong = rtWrong;
      e.st_tight = rk.tightMs();
      snprintf(e.st_tightc, sizeof(e.st_tightc), "%s", rk.tightText());
      xQueueSend(g_events, &e, 0);
      stRand = false;
    } else {
      stPost(aborted ? -3 : -2, (uint8_t)stPass, nullptr);
    }
    g_selfTestBusy = false;
  };
  int testStep = -1;        // buzzer test: -1 = off, else 0..3
  uint32_t testStart = 0;
  TickType_t last = xTaskGetTickCount();

  auto setTone = [&](bool on, char src, uint32_t now) {
    if (on != toneOn) {
      toneOn = on;
      toneSet(on);
      if (g_web) {
        Edge e = {now, (uint8_t)on, src, 0};
        xQueueSend(g_edges, &e, 0);
      }
    }
  };

  for (;;) {
    Settings s;
    if (xQueueReceive(g_settings, &s, 0) == pdTRUE) {
      if (stIdx >= 0) {
        // Self-test running: keep its keyer settings; ours apply when it ends.
      } else if (!have || s.wpm != cur.wpm || s.mode != cur.mode) {
        applySettings(s);
      } else {
        keyer.setSwitchPct(s.sp);
        decoder.setGapScale(sendGapScale(s));
      }
      if (!have || s.pitch != cur.pitch) tonePitch(s.pitch);
      cur = s;
      have = true;
    }

    uint32_t now = nowMs();

    // Text to play (from the tutor, later from the phone).
    PlayReq req;
    if (xQueueReceive(g_play, &req, 0) == pdTRUE) {
      if (req.text[0]) {
        player.start(req.text, now, cur.wpm, cur.farns);
        keyer.setMode(keyer.mode());  // drop any half-finished element
      } else {
        player.stop();
      }
    }

    // Self-test: start / stop requests, then drive the pins from the script.
    int cmd = g_selfTestCmd.exchange(0);
    if (cmd == 1 && stIdx < 0) {
      player.stop();
      stPass = 0;
      g_selfTestBusy = true;
      stPost(-1, (uint8_t)selftest::count(), nullptr);
      stBegin(0, now);
    } else if (cmd == 3 && stIdx < 0) {
      player.stop();
      g_selfTestBusy = true;
      stRand = true;
      rtGroups = rtWrong = 0;
      rk.begin(g_randSeed, cur.wpm, cur.sp);
      rtUntil = now + g_randSecs * 1000u;
      keyer.setMode(KeyerMode::IambicB);
      decoder.setTiming(keyer.ditMs(), false);
      decoder.setGapScale(1);
      rtBegin(now);
    } else if (cmd == 2 && stIdx >= 0) {
      stFinish(true);
    }
    if (stIdx >= 0) {
      // Set the levels for the next tick: a released pin needs time for the pull-up
      // to raise it, so it's read 1 ms after it's set, like a real contact.
      bool dit = false, dah = false;
      if (now >= stT0 && !g_stCapture) { g_stCapture = true; g_stLen = 0; g_stGot[0] = 0; }
      if (now + 1 >= stT0) selftest::levels(stP, stN, now + 1 - stT0, &dit, &dah);
      gpio_set_level((gpio_num_t)PIN_DIT, dit ? 0 : 1);
      gpio_set_level((gpio_num_t)PIN_DAH, dah ? 0 : 1);
      if (now >= stEnd) {
        g_stCapture = false;
        while (g_stLen && g_stGot[g_stLen - 1] == ' ') g_stGot[--g_stLen] = 0;
        if (stRand) {
          Event e = {};
          e.type = Event::RandTest;
          e.st = (int16_t)(rtGroups % 30000);
          e.st_ok = strcmp(g_stGot, rtText) == 0;
          snprintf(e.st_got, sizeof(e.st_got), "%s", g_stGot);
          snprintf(e.st_exp, sizeof(e.st_exp), "%s", rtText);
          xQueueSend(g_events, &e, 0);
          rtGroups++;
          if (!e.st_ok) rtWrong++;
          if ((int32_t)(now - rtUntil) >= 0 || stN == 0) stFinish(false);
          else rtBegin(now);
        } else {
          bool ok = strcmp(g_stGot, selftest::info(stIdx).expect) == 0;
          if (ok) stPass++;
          stPost((int16_t)stIdx, ok, g_stGot);
          if (stIdx + 1 < selftest::count()) stBegin(stIdx + 1, now);
          else stFinish(false);
        }
      }
    }

    // Buzzer test (paddles ignored): steady HIGH, steady LOW, 600 Hz, 2500 Hz, 1.5 s each.
    if (g_buzzerTest.exchange(false)) {
      testStart = now;
      testStep = -2;  // forces step 0 to be applied below
    }
    if (testStep != -1) {
      int step = (int)((now - testStart) / 1500);
      if (step != testStep) {
        testStep = step;
        switch (step) {
          case 0: tonePitch(cur.pitch); toneDuty(1u << LEDC_RES_BITS); break;  // 100% = steady HIGH
          case 1: toneDuty(0); break;                                         // steady LOW
          case 2: tonePitch(600); toneSet(true); break;
          case 3: tonePitch(2500); toneSet(true); break;
          default:
            toneSet(false);
            tonePitch(cur.pitch);
            toneOn = false;
            testStep = -1;
        }
      }
      xTaskDelayUntil(&last, 1);
      continue;
    }

    // Paddles are read every tick, even during playback, so a press can break in.
    bool t = tip.update(gpio_get_level((gpio_num_t)PIN_DIT) == 0, now);
    bool r = ring.update(gpio_get_level((gpio_num_t)PIN_DAH) == 0, now);
    bool swap = cur.swap && stIdx < 0;     // the self-test drives the pins unswapped
    bool dit = swap ? r : t, dah = swap ? t : r;
    if (g_dark && (dit || dah)) {
      wakePress = true;
      g_activeMs = now;
    } else if (!dit && !dah) {
      wakePress = false;
    }
    if (wakePress) dit = dah = false;
    // A side newly closed (a straight key only keys with the dit side).
    bool pressed = (dit && !lastDit) || (dah && !lastDah && keyer.mode() != KeyerMode::Straight);

    // Report each contact separately (web mode), so the page can see what the hand did.
    if (dit != lastDit || dah != lastDah) {
      if (g_web) {
        if (dit != lastDit) {
          Edge e = {now, (uint8_t)dit, 'd', (swap ? ring : tip).takeBounces()};
          xQueueSend(g_edges, &e, 0);
        }
        if (dah != lastDah) {
          Edge e = {now, (uint8_t)dah, 'h', (swap ? tip : ring).takeBounces()};
          xQueueSend(g_edges, &e, 0);
        }
      }
      lastDit = dit;
      lastDah = dah;
      g_activeMs = now;
    }

    // Playback. The decoder sees silence, not our own sending. A new paddle press
    // stops it (break-in) and is keyed normally from this same tick; a side already
    // held when playback started counts only once it's let go and pressed again.
    if (player.busy()) {
      g_activeMs = now;  // playing counts as use
      if (pressed) {
        player.stop();
        setTone(false, 'p', now);
      } else {
        setTone(player.update(now), 'p', now);
      }
      if (!player.busy()) {
        Event e = {};
        e.type = Event::PlayDone;
        e.st_ok = pressed;  // 1 = stopped by a paddle press
        xQueueSend(g_events, &e, 0);
      }
      if (!pressed) {
        decoder.update(now, false);
        xTaskDelayUntil(&last, 1);
        continue;
      }
    }

    // Straight key: one contact keys the tone (tip, or ring when swapped).
    bool key = keyer.mode() == KeyerMode::Straight ? keyer.update(now, dit, false) : keyer.update(now, dit, dah);

    setTone(key, 'k', now);
    decoder.update(now, key);

    xTaskDelayUntil(&last, 1);
  }
}

// ---------- settings ----------
void loadSettings() {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);
  ESP_ERROR_CHECK(nvs_open("cw", NVS_READWRITE, &g_nvs));

  g_cfg = {DEFAULT_WPM, DEFAULT_FARNSWORTH, DEFAULT_PITCH_HZ, DEFAULT_MODE, false, true, DEFAULT_FARNSWORTH, true, false, 'B', DEFAULT_SLEEP_MIN, 0};
  uint8_t u8;
  uint16_t u16;
  int8_t i8;
  if (nvs_get_u8(g_nvs, "wpm", &u8) == ESP_OK && u8 >= MIN_WPM && u8 <= MAX_WPM) g_cfg.wpm = u8;
  if (nvs_get_u8(g_nvs, "farns", &u8) == ESP_OK && u8 <= MAX_WPM) g_cfg.farns = u8;
  if (nvs_get_u16(g_nvs, "pitch", &u16) == ESP_OK && u16 >= MIN_PITCH && u16 <= MAX_PITCH) g_cfg.pitch = u16;
  if (nvs_get_i8(g_nvs, "mode", &i8) == ESP_OK && (i8 == 'A' || i8 == 'B' || i8 == 'S')) g_cfg.mode = (char)i8;
  if (nvs_get_u8(g_nvs, "swap", &u8) == ESP_OK) g_cfg.swap = u8;
  if (nvs_get_u8(g_nvs, "json", &u8) == ESP_OK) g_cfg.json = u8;
  if (nvs_get_u8(g_nvs, "fsendw", &u8) == ESP_OK && u8 <= MAX_WPM) g_cfg.fsend = u8;
  if (nvs_get_u8(g_nvs, "flink", &u8) == ESP_OK) g_cfg.flink = u8;
  if (nvs_get_u8(g_nvs, "pace", &u8) == ESP_OK) g_cfg.pace = u8 <= 2 ? u8 : 0;
  g_tutor.setOwnPace(g_cfg.pace == 1);
  g_tutor.setStream(g_cfg.pace == 2);
  if (nvs_get_u8(g_nvs, "hint", &u8) == ESP_OK && (u8 == 'B' || u8 == 'W' || u8 == 'O')) g_cfg.hint = (char)u8;
  if (nvs_get_u8(g_nvs, "sleep", &u8) == ESP_OK && u8 <= MAX_SLEEP_MIN) g_cfg.sleep = u8;
  if (nvs_get_u8(g_nvs, "swpt", &u8) == ESP_OK && u8 <= 100) g_cfg.sp = u8;
  if (nvs_get_u8(g_nvs, "tlevel", &u8) == ESP_OK) g_tutor.setLevel(u8);
  if (nvs_get_u8(g_nvs, "tgroup", &u8) == ESP_OK) g_tutor.setGroup(u8);
  if (nvs_get_u8(g_nvs, "tadv", &u8) == ESP_OK) g_tutor.setAdvance(u8);
  uint8_t know[Tutor::kMaxLetters];
  size_t len = sizeof(know);
  if (nvs_get_blob(g_nvs, "tknow", know, &len) == ESP_OK)
    for (size_t i = 0; i < len; i++) g_tutor.setKnow((int)i, know[i]);
  uint16_t hist[Tutor::kMaxLetters];
  len = sizeof(hist);
  if (nvs_get_blob(g_nvs, "thist", hist, &len) == ESP_OK)
    for (size_t i = 0; i < len / sizeof(hist[0]); i++) g_tutor.setHistory((int)i, hist[i]);
}

void saveSettings() {
  nvs_set_u8(g_nvs, "wpm", g_cfg.wpm);
  nvs_set_u8(g_nvs, "farns", g_cfg.farns);
  nvs_set_u16(g_nvs, "pitch", g_cfg.pitch);
  nvs_set_i8(g_nvs, "mode", (int8_t)g_cfg.mode);
  nvs_set_u8(g_nvs, "swap", g_cfg.swap);
  nvs_set_u8(g_nvs, "json", g_cfg.json);
  nvs_set_u8(g_nvs, "fsendw", g_cfg.fsend);
  nvs_set_u8(g_nvs, "flink", g_cfg.flink);
  nvs_set_u8(g_nvs, "hint", (uint8_t)g_cfg.hint);
  nvs_set_u8(g_nvs, "pace", g_cfg.pace);
  nvs_set_u8(g_nvs, "sleep", g_cfg.sleep);
  nvs_set_u8(g_nvs, "swpt", g_cfg.sp);
  nvs_set_u8(g_nvs, "tlevel", (uint8_t)g_tutor.level());
  nvs_set_u8(g_nvs, "tgroup", (uint8_t)g_tutor.group());
  nvs_set_u8(g_nvs, "tadv", (uint8_t)g_tutor.advance());
  uint8_t know[Tutor::kMaxLetters];
  for (int i = 0; i < Tutor::kMaxLetters; i++) know[i] = (uint8_t)g_tutor.know(i);
  nvs_set_blob(g_nvs, "tknow", know, sizeof(know));  // each letter's box (hint delays, how often it comes up)
  uint16_t hist[Tutor::kMaxLetters];
  for (int i = 0; i < Tutor::kMaxLetters; i++) hist[i] = g_tutor.history(i);
  nvs_set_blob(g_nvs, "thist", hist, sizeof(hist));  // each letter's recent right/wrong record
  nvs_commit(g_nvs);
}

// ---------- battery (the watch) ----------
// A third of the battery voltage reaches PIN_BAT_ADC. The percentage is read off a
// typical Li-ion curve at a light load, so it is a rough guide. While USB charges the
// cell the voltage (and so the percentage) reads higher than the cell really is, and
// with no battery fitted the charger's own 4.2 V reads as full. Nothing tells the
// firmware whether it is charging (the charger's STAT pin reaches no GPIO); the
// most it can see is a computer on the USB port.
#ifdef PIN_BAT_ADC
adc_oneshot_unit_handle_t g_batAdc;
adc_cali_handle_t g_batCali;
adc_channel_t g_batChan;
int g_batMv = 0;  // smoothed battery voltage; 0 = not read yet

int batteryPercent(int mv) {
  static const struct { int mv, pct; } curve[] = {
    {4150, 100}, {4050, 90}, {3970, 80}, {3900, 70}, {3840, 60}, {3790, 50},
    {3750, 40},  {3720, 30}, {3680, 20}, {3620, 10}, {3500, 5},  {3300, 0}};
  const int n = sizeof(curve) / sizeof(curve[0]);
  if (mv >= curve[0].mv) return 100;
  for (int i = 1; i < n; i++) {
    if (mv >= curve[i].mv)
      return curve[i].pct + (mv - curve[i].mv) * (curve[i - 1].pct - curve[i].pct) / (curve[i - 1].mv - curve[i].mv);
  }
  return 0;
}

int batteryReadMv() {  // one reading, the average of 8 samples; 0 if the ADC fails
  int sum = 0;
  for (int i = 0; i < 8; i++) {
    int raw = 0, mv = 0;
    if (adc_oneshot_read(g_batAdc, g_batChan, &raw) != ESP_OK) return 0;
    if (g_batCali) adc_cali_raw_to_voltage(g_batCali, raw, &mv);
    else mv = raw * 3100 / 4095;  // no calibration data in the chip: nominal full scale at 12 dB
    sum += mv;
  }
  return sum / 8 * BAT_DIVIDER;
}

void batteryInit() {
  adc_unit_t unit;
  ESP_ERROR_CHECK(adc_oneshot_io_to_channel(PIN_BAT_ADC, &unit, &g_batChan));
  adc_oneshot_unit_init_cfg_t uc = {};
  uc.unit_id = unit;
  ESP_ERROR_CHECK(adc_oneshot_new_unit(&uc, &g_batAdc));
  adc_oneshot_chan_cfg_t cc = {};
  cc.atten = ADC_ATTEN_DB_12;
  cc.bitwidth = ADC_BITWIDTH_DEFAULT;
  ESP_ERROR_CHECK(adc_oneshot_config_channel(g_batAdc, g_batChan, &cc));
  adc_cali_curve_fitting_config_t cal = {};
  cal.unit_id = unit;
  cal.chan = g_batChan;
  cal.atten = ADC_ATTEN_DB_12;
  cal.bitwidth = ADC_BITWIDTH_DEFAULT;
  if (adc_cali_create_scheme_curve_fitting(&cal, &g_batCali) != ESP_OK) g_batCali = nullptr;
  g_batMv = batteryReadMv();
}

// Console task: reads the voltage now and then and tells the screen when what it shows changes.
void batteryUpdate(uint32_t now) {
  static uint32_t at = 0;
  static int shownPct = -1;
  static bool shownUsb = false;
  if (now - at < BAT_READ_MS && shownPct >= 0) return;
  at = now;
  int mv = batteryReadMv();
  if (mv) g_batMv = g_batMv ? (g_batMv * 7 + mv) / 8 : mv;
  if (!g_batMv) return;
  int pct = batteryPercent(g_batMv);
  bool usb = usb_serial_jtag_is_connected();
  // A step of 1% either way is noise; the ends always show.
  bool moved = shownPct < 0 || abs(pct - shownPct) >= 2 || ((pct == 0 || pct == 100) && pct != shownPct);
  if (!moved && usb == shownUsb) return;
  if (moved) shownPct = pct;
  shownUsb = usb;
  uiBattery(shownPct, usb);
}

void printBattery() {
  if (!g_batMv) { outf("[battery: no reading]\n"); return; }
  outf("[battery %d.%02d V, about %d%%%s]\n", g_batMv / 1000, g_batMv % 1000 / 10, batteryPercent(g_batMv),
       usb_serial_jtag_is_connected() ? ", USB connected (reads high while charging)" : "");
}
#else
void batteryInit() {}
void batteryUpdate(uint32_t) {}
#endif

void printSettings() {
  if (g_web) {
    outf("{\"t\":\"cfg\",\"wpm\":%u,\"farns\":%u,\"pitch\":%u,\"mode\":\"%c\",\"sp\":%u,\"swap\":%d,\"fsend\":%u,\"flink\":%d,\"gk\":%.3f}\n",
           (unsigned)g_cfg.wpm, (unsigned)g_cfg.farns, (unsigned)g_cfg.pitch, g_cfg.mode, (unsigned)g_cfg.sp, g_cfg.swap ? 1 : 0,
           (unsigned)sendFarns(g_cfg), g_cfg.flink ? 1 : 0, (double)sendGapScale(g_cfg));
    return;
  }
  char mode[40];
  if (g_cfg.mode == 'B' && g_cfg.sp) snprintf(mode, sizeof(mode), "Iambic B (switchpoint %u%%)", (unsigned)g_cfg.sp);
  else snprintf(mode, sizeof(mode), "%s", g_cfg.mode == 'A' ? "Iambic A" : g_cfg.mode == 'S' ? "Straight" : "Iambic B");
  auto fw = [](char* buf, size_t n, uint8_t f) {
    if (f && f < g_cfg.wpm) snprintf(buf, n, "%u WPM", (unsigned)f);
    else snprintf(buf, n, "off");
  };
  char farns[48], hear[12], send[12];
  fw(hear, sizeof(hear), g_cfg.farns);
  fw(send, sizeof(send), sendFarns(g_cfg));
  if (g_cfg.flink) snprintf(farns, sizeof(farns), "%s (hear+send)", hear);
  else snprintf(farns, sizeof(farns), "hear %s, send %s", hear, send);
  char adv[40];
  if (g_tutor.advance()) snprintf(adv, sizeof(adv), "new letter after %d of %d", g_tutor.advance() * 9 / 10, g_tutor.advance());
  else snprintf(adv, sizeof(adv), "no new letters");
  outf("\n[%u WPM (dit %u ms), Farnsworth %s, %u Hz, %s, paddles %s, JSON %s, "
         "tutor level %d (%.*s), groups of %d, %s]\n",
         (unsigned)g_cfg.wpm, (unsigned)(1200 / g_cfg.wpm), farns, (unsigned)g_cfg.pitch, mode,
         g_cfg.swap ? "swapped" : "normal", g_cfg.json ? "on" : "off",
         g_tutor.level(), g_tutor.level(), Tutor::kKochOrder, g_tutor.group(), adv);
#ifdef PIN_SYS_EN
  if (g_cfg.sleep) outf("[turns off after %u min without use]\n", (unsigned)g_cfg.sleep);
  else outf("[never turns itself off]\n");
#endif
#ifdef PIN_BAT_ADC
  printBattery();
#endif
}

// ---------- power (the watch): sleep timer and the PWR button ----------
// Without use the screen goes dark, then the power latch is let go. On battery that
// turns the board off (PWR turns it on again, a fresh boot). On USB the board can't
// turn off (USB feeds the regulator directly): it stays dark until it's used again.
#ifdef PIN_SYS_EN
void powerInit() {
  gpio_config_t io = {};
  io.pin_bit_mask = 1ULL << PIN_PWR_BTN;
  io.mode = GPIO_MODE_INPUT;
  io.pull_up_en = GPIO_PULLUP_ENABLE;  // the board also pulls it up (10k)
  gpio_config(&io);
}

void powerUpdate(uint32_t now) {
  enum { Awake, Dark, Off };
  static int st = Awake;
  static uint32_t seen = 0;     // g_activeMs when the screen went dark: any change wakes it
  static uint32_t touches = 0;
  static bool btnWas = true;    // the press that turned the board on doesn't count: PWR must be let go first
  static bool btnArmed = false;
  static uint32_t btnAt = 0;

  uint32_t t = uiTouches();
  if (t != touches) {
    touches = t;
    g_activeMs = now;
  }
  bool btn = gpio_get_level((gpio_num_t)PIN_PWR_BTN) == 0;
  bool held = false;            // PWR held long enough: turn off
  if (btn && !btnWas) {
    btnAt = now;
    btnArmed = true;
    g_activeMs = now;           // a press wakes a dark screen
  }
  if (!btn) btnArmed = false;
  if (btnArmed && now - btnAt >= PWR_HOLD_MS) {
    held = true;
    btnArmed = false;
  }
  btnWas = btn;

  uint32_t active = g_activeMs;
  if (st != Awake && active != seen) {
    if (st == Off) gpio_set_level((gpio_num_t)PIN_SYS_EN, 1);
    uiScreen(true);
    g_dark = false;
    st = Awake;
  }
  int32_t idle = (int32_t)(now - active);  // the keyer task may have set it after `now` was read
  if (idle < 0) idle = 0;
  uint32_t limit = (uint32_t)g_cfg.sleep * 60000u;
  uint32_t dark = limit / 2 < SCREEN_OFF_MS ? limit / 2 : SCREEN_OFF_MS;
  if (st != Off && (held || (limit && (uint32_t)idle >= limit))) {
    uiScreen(false);
    g_dark = true;
    saveSettings();
    if (!g_web) outf("\nTurning off (%s). On USB power it stays on with the screen dark; any use wakes it.\n",
                     held ? "PWR held" : "not used");
    outFlush();
    gpio_set_level((gpio_num_t)PIN_SYS_EN, 0);  // on battery the board is off once PWR is let go
    seen = g_activeMs;
    st = Off;
  } else if (st == Awake && limit && (uint32_t)idle >= dark) {
    uiScreen(false);
    g_dark = true;
    seen = active;
    st = Dark;
  }
}
#else
void powerInit() {}
void powerUpdate(uint32_t) {}
#endif

// ---------- tutor hooks (console task) ----------
void tutorPrint(const char* s) { outs(s); }

void tutorPlay(const char* text) {
  PlayReq r = {};
  snprintf(r.text, sizeof(r.text), "%s", text);
  xQueueOverwrite(g_play, &r);
}

void stopPlayback() {
  PlayReq r = {};
  xQueueOverwrite(g_play, &r);
}

// ---------- console task ----------
void printWord(const CwDecoder::Word& w) {
  if (g_web) {
    outf("{\"t\":\"w\",\"text\":\"");
    for (size_t i = 0; i < w.len; i++) {
      char c = w.text[i];
      if (c == '"' || c == '\\') outc('\\');
      outc(c);
    }
    outf("\",\"wpm\":%.1f,\"conf\":[", (double)w.wpm);
    for (size_t i = 0; i < w.len; i++) outf(i ? ",%.2f" : "%.2f", (double)w.conf[i]);
    outf("],\"ratio\":%.2f}\n", (double)w.ratio);
    return;
  }
  if (!g_cfg.json) {
    outc(' ');
    return;
  }
  outf("\n{\"text\":\"");
  for (size_t i = 0; i < w.len; i++) {
    char c = w.text[i];
    if (c == '"' || c == '\\') outc('\\');
    outc(c);
  }
  outf("\",\"wpm\":%.1f,\"conf\":[", (double)w.wpm);
  for (size_t i = 0; i < w.len; i++) outf(i ? ",%.2f" : "%.2f", (double)w.conf[i]);
  outf("],\"ratio\":%.2f}\n", (double)w.ratio);
}

void jsonStr(const char* p) {
  outc('"');
  for (; *p; p++) {
    if (*p == '"' || *p == '\\') outc('\\');
    outc(*p);
  }
  outc('"');
}

void printRandTest(const Event& e) {
  if (e.st >= 0) {  // one group
    if (g_web) {
      outf("{\"t\":\"rt\",\"i\":%d,\"exp\":", e.st);
      jsonStr(e.st_exp);
      outf(",\"got\":");
      jsonStr(e.st_got);
      outf(",\"ok\":%u}\n", (unsigned)e.st_ok);
    } else if (e.st_ok) {
      outf("  ok   %s\n", e.st_exp);
    } else {
      outf("  FAIL sent %s  got %s  (group %d)\n", e.st_exp, e.st_got, e.st + 1);
    }
    if (!e.st_ok) {
      char line[72];
      snprintf(line, sizeof(line), "FAIL %s > %s\n", e.st_exp, e.st_got);
      uiLog(line);
    }
    return;
  }
  bool aborted = e.st == -3;
  char line[96];
  snprintf(line, sizeof(line), "%s: %u characters, %u of %u groups wrong\n", aborted ? "Stopped" : "Done", (unsigned)e.st_chars,
           (unsigned)e.st_wrong, (unsigned)e.st_groups);
  uiLog(line);
  if (g_web) {
    outf("{\"t\":\"rt\",\"done\":1,\"chars\":%u,\"groups\":%u,\"wrong\":%u,\"tight\":%u,\"tightc\":", (unsigned)e.st_chars,
         (unsigned)e.st_groups, (unsigned)e.st_wrong, (unsigned)e.st_tight);
    jsonStr(e.st_tightc);
    outf(",\"seed\":%" PRIu32 ",\"abort\":%d}\n", g_randSeed.load(), aborted ? 1 : 0);
  } else {
    outf("Random test %s: %u characters in %u groups, %u wrong. Narrowest timing window used: %u ms (%s). Seed %" PRIu32 ".\n",
         aborted ? "stopped" : "done", (unsigned)e.st_chars, (unsigned)e.st_groups, (unsigned)e.st_wrong, (unsigned)e.st_tight,
         e.st_tightc, g_randSeed.load());
  }
}

void printSelfTest(const Event& e) {
  int n = selftest::count();
  {
    char line[72];
    if (e.st == -1) snprintf(line, sizeof(line), "\nSelf-test, %d cases, about 40 s\n", n);
    else if (e.st < 0) snprintf(line, sizeof(line), "%s: %u of %d passed\n", e.st == -3 ? "Stopped" : "Done", (unsigned)e.st_ok, n);
    else snprintf(line, sizeof(line), "%s %s\n", e.st_ok ? "ok" : "FAIL", selftest::info(e.st).title);
    uiLog(line);
  }
  if (e.st == -1) {
    if (g_web) outf("{\"t\":\"st\",\"start\":1,\"n\":%d}\n", n);
    else outf("\nSelf-test: %d cases, about 40 s. Hands off the paddle. (z 0 stops)\n", n);
    return;
  }
  if (e.st < 0) {
    bool aborted = e.st == -3;
    if (g_web) outf("{\"t\":\"st\",\"done\":1,\"pass\":%u,\"n\":%d,\"abort\":%d}\n", (unsigned)e.st_ok, n, aborted ? 1 : 0);
    else outf("Self-test %s: %u passed.\n", aborted ? "stopped" : "done", (unsigned)e.st_ok);
    return;
  }
  const StCase& c = selftest::info(e.st);
  if (g_web) {
    outf("{\"t\":\"st\",\"i\":%d,\"id\":", e.st);
    jsonStr(c.id);
    outf(",\"title\":");
    jsonStr(c.title);
    outf(",\"mode\":\"%c\",\"wpm\":%u,\"exp\":", c.mode, (unsigned)c.wpm);
    jsonStr(c.expect);
    outf(",\"got\":");
    jsonStr(e.st_got);
    outf(",\"ok\":%u}\n", (unsigned)e.st_ok);
  } else {
    outf("  %s %-28s expected %-6s got %s\n", e.st_ok ? "PASS" : "FAIL", c.id, c.expect, e.st_got);
  }
}

// Prints a message: plain text, or {"t":"err","s":...} in web mode.
void report(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void report(const char* fmt, ...) {
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  uiLog(buf);
  uiLog("\n");
  if (!g_web) {
    outf("\n%s\n", buf);
    return;
  }
  outf("{\"t\":\"err\",\"s\":\"");
  for (const char* p = buf; *p; p++) {
    if (*p == '"' || *p == '\\') outc('\\');
    outc(*p);
  }
  outf("\"}\n");
}

void handleCommand(const char* line) {
  char cmd = (char)tolower((unsigned char)line[0]);
  long v = atol(line + 1);
  char arg = 0;
  for (const char* p = line + 1; *p; p++) {
    if (*p != ' ') { arg = (char)toupper((unsigned char)*p); break; }
  }
  uint32_t now = nowMs();
  g_activeMs = now;

  switch (cmd) {
    case 'w':
      if (v < MIN_WPM || v > MAX_WPM) { report("WPM must be %d-%d", MIN_WPM, MAX_WPM); return; }
      g_cfg.wpm = (uint8_t)v;
      break;
    case 'f':
      if (v < 0 || v > MAX_WPM) { report("Farnsworth must be 0 (off) to %d", MAX_WPM); return; }
      g_cfg.farns = (uint8_t)v;
      break;
    case 'p':
      if (v < MIN_PITCH || v > MAX_PITCH) { report("Pitch must be %d-%d Hz", MIN_PITCH, MAX_PITCH); return; }
      g_cfg.pitch = (uint16_t)v;
      break;
    case 'm':
      if (arg != 'A' && arg != 'B' && arg != 'S') { report("Mode must be a, b or s"); return; }
      g_cfg.mode = arg;
      break;
    case 'y':
      if (!isdigit((unsigned char)arg) || v < 0 || v > 100) { report("y <0-100> = Iambic B switchpoint, %% of a dit (0 = standard B)"); return; }
      g_cfg.sp = (uint8_t)v;
      break;
    case 'x': g_cfg.swap = !g_cfg.swap; break;
    case 'k':
      if (arg == '=') { g_cfg.flink = true; break; }
      if (!isdigit((unsigned char)(line[1] == ' ' ? line[2] : line[1])) || v < 0 || v > MAX_WPM) {
        report("k <0-%d> = Farnsworth for your sending (separate from playback), k = = same as f", MAX_WPM);
        return;
      }
      g_cfg.fsend = (uint8_t)v;
      g_cfg.flink = false;
      break;
    case 'j': g_cfg.json = !g_cfg.json; break;
    case 'h':
      if (arg != 'B' && arg != 'W' && arg != 'O') { report("Hints (on the screen) must be b (bars), w (words) or o (off)"); return; }
      g_cfg.hint = arg;
      break;
    case 't':
      outf("\nBuzzer test, 1.5 s each: [1] I/O steady HIGH  [2] I/O steady LOW  [3] 600 Hz  [4] 2500 Hz\n"
             "Active buzzer: beeps by itself in step 1 or 2. Passive: only clicks there, plays tones in 3 and 4.\n");
      g_buzzerTest = true;
      return;
    case 'z': {
      if (arg == 'B') {
        if (g_selfTestBusy) { report("A test is already running (z 0 stops it)"); return; }
        long secs = 60;
        unsigned long seed = 0;
        sscanf(line + 1, " %*c %ld %lu", &secs, &seed);
        if (secs < 1 || secs > 36000) { report("z b <seconds> [seed]: 1 to 36000 seconds"); return; }
        if (!seed) seed = (esp_random() % 99999u) + 1;
        if (g_tutor.active()) { stopPlayback(); g_tutor.stop(); }
        g_randSecs = (uint32_t)secs;
        g_randSeed = (uint32_t)seed;
        if (g_web) {
          outf("{\"t\":\"rt\",\"start\":1,\"secs\":%ld,\"seed\":%lu,\"wpm\":%u,\"sp\":%u}\n", secs, seed, (unsigned)g_cfg.wpm, (unsigned)g_cfg.sp);
        } else {
          outf("\nRandom Iambic B test: %ld s at %u WPM, switchpoint %u%%, seed %lu. Hands off the paddle. (z 0 stops)\n", secs,
               (unsigned)g_cfg.wpm, (unsigned)g_cfg.sp, seed);
        }
        uiLog("\nRandom Iambic B test\n");
        g_selfTestCmd = 3;
        return;
      }
      if (line[1] && v == 0) { g_selfTestCmd = 2; return; }
      if (g_selfTestBusy) { report("A test is already running (z 0 stops it)"); return; }
      if (g_tutor.active()) { stopPlayback(); g_tutor.stop(); }
      g_selfTestCmd = 1;
      return;
    }
    case 'e':
      if (g_selfTestBusy) { report("Wait for the self-test to finish"); return; }
      if (g_web) { report("The serial tutor is off in web mode (the page has its own)"); return; }
      g_tutor.start(now);
      return;
    case 's': {
      const char* text = line + 1;
      while (*text == ' ') text++;
      if (g_selfTestBusy) { report("Wait for the self-test to finish"); return; }
      if (*text) tutorPlay(text);
      else stopPlayback();
      return;
    }
    case 'o':
      if (v != 0 && v != 1) { report("o 1 = web mode on, o 0 = off"); return; }
      if (v == 1) {
        if (g_tutor.active()) { stopPlayback(); g_tutor.stop(); }
        g_web = true;
        const esp_app_desc_t* app = esp_app_get_description();
        // ver: the git commit the firmware was built from (from git describe; -dirty = uncommitted changes).
        outf("\n{\"t\":\"hello\",\"fw\":\"cw-trainer\",\"proto\":1,\"ver\":\"%s\",\"built\":\"%s %s\",\"board\":\"%s\"}\n",
             app->version, app->date, app->time, BOARD_NAME);
      } else {
        g_web = false;
        outf("\nWeb mode off.\n");
      }
      printSettings();
      return;
    case 'q':
      if (!g_tutor.active()) { report("Tutor isn't running (e starts it)"); return; }
      stopPlayback();
      g_tutor.stop();
      saveSettings();
      return;
    case 'r':
      if (v == 1) g_tutor.showHint();  // the watch: the stream's head has reached the end
      else g_tutor.help(now);
      return;
    case 'a':
      if (v < 0 || v > 2) { report("a 0 = timed hints, a 1 = your own pace (no timed hints), a 2 = stream (one letter at a time, the next shown)"); return; }
      g_cfg.pace = (uint8_t)v;
      g_tutor.setOwnPace(v == 1);
      if (g_tutor.stream() != (v == 2)) {
        g_tutor.setStream(v == 2);
        if (g_tutor.active()) { stopPlayback(); g_tutor.start(now); }
      }
      break;
    case 'n':
      g_tutor.skip(now);
      return;
    case 'l':
      if (v < 2 || v > Tutor::maxLevel()) { report("Level must be 2-%d", Tutor::maxLevel()); return; }
      g_tutor.setLevel((int)v);
      if (g_tutor.active()) g_tutor.start(now);
      break;
    case 'g':
      if (v < 1 || v > Tutor::kMaxGroup) { report("Group size must be 1-%d", Tutor::kMaxGroup); return; }
      g_tutor.setGroup((int)v);
      break;
    case 'd':
      if (!isdigit((unsigned char)(line[1] == ' ' ? line[2] : line[1])) || (v != 0 && (v < 10 || v > Tutor::kMaxAdvance))) {
        report("d <10-%d> = first attempts looked at before the tutor adds a letter (9 in 10 right; more = slower), d 0 = never add", Tutor::kMaxAdvance);
        return;
      }
      g_tutor.setAdvance((int)v);
      break;
    case 'i':
#ifdef PIN_SYS_EN
      if (!isdigit((unsigned char)(line[1] == ' ' ? line[2] : line[1])) || v < 0 || v > MAX_SLEEP_MIN) {
        report("i <1-%d> = minutes without use before it turns off, i 0 = never", MAX_SLEEP_MIN);
        return;
      }
      g_cfg.sleep = (uint8_t)v;
      break;
#else
      report("This board has no sleep timer");
      return;
#endif
    case 'b':
#ifdef PIN_BAT_ADC
      if (g_web) { report("battery %d.%02d V, about %d%%", g_batMv / 1000, g_batMv % 1000 / 10, batteryPercent(g_batMv)); return; }
      outc('\n');
      printBattery();
      return;
#else
      report("This board can't read its battery");
      return;
#endif
    case '?': break;
    default:
      if (g_web) { report("unknown command"); return; }
      outf("\nCommands: w <wpm>, f <wpm> (Farnsworth), k <wpm>|= (sending Farnsworth, = links to f), p <hz>, m a|b|s, y <0-100> (Iambic B switchpoint), x (swap), j (JSON), h b|w|o (screen hints), t (buzzer test),\n"
             "          z (self-test), z b <seconds> [seed] (random Iambic B test),\n"
             "          e (tutor), r (hint, again = hear it), n (skip), q (quit tutor), a 0|1|2 (timed, own pace, stream), l <level>, g <group>, d <n> (rounds before a new letter, 0 = never),\n"
             "          s <text> (play), o 1|0 (web mode), i <min> (the watch: turn off when not used, 0 = never), b (the watch: battery), ?\n");
      return;
  }
  saveSettings();
  xQueueOverwrite(g_settings, &g_cfg);
  printSettings();
}

// Prints queued key edges (web mode); otherwise just empties the queue.
void drainEdges() {
  Edge ed;
  while (xQueueReceive(g_edges, &ed, 0) == pdTRUE) {
    if (!g_web) continue;
    if (ed.src == 'd' || ed.src == 'h')
      outf("{\"t\":\"c\",\"p\":\"%c\",\"d\":%u,\"ts\":%" PRIu32 ",\"b\":%u}\n", ed.src, (unsigned)ed.down, ed.ts,
             (unsigned)ed.bounce);
    else
      outf("{\"t\":\"k\",\"d\":%u,\"s\":\"%c\",\"ts\":%" PRIu32 "}\n", (unsigned)ed.down, ed.src, ed.ts);
  }
}

// Sends the screen what it shows, when any of it changed.
void uiSync() {
  static UiState shown = {};
  UiState s = {};
  s.wpm = g_cfg.wpm;
  s.farns = g_cfg.farns;
  s.pitch = g_cfg.pitch;
  s.mode = g_cfg.mode;
  s.swap = g_cfg.swap;
  s.hint = g_cfg.hint;
  s.pace = g_cfg.pace;
  s.level = (uint8_t)g_tutor.level();
  s.group = (uint8_t)g_tutor.group();
  s.advance = (uint8_t)g_tutor.advance();
  s.sleep = g_cfg.sleep;
  s.sp = g_cfg.sp;
  if (memcmp(&s, &shown, sizeof(s)) != 0) {
    shown = s;
    uiState(s);
  }

  static int rev = -1;
  if (rev == g_tutor.rev()) return;
  rev = g_tutor.rev();
  UiTutor u = {};
  u.phase = (uint8_t)g_tutor.phase();
  u.ok = g_tutor.lastOk();
  u.hint = g_tutor.hintShown();
  if (g_tutor.active()) {
    snprintf(u.target, sizeof(u.target), "%s", g_tutor.target());
    u.stream = g_tutor.stream();
    snprintf(u.next, sizeof(u.next), "%s", g_tutor.next());
    u.cleared = g_tutor.clearedCount();
    u.streamMs = (uint16_t)g_tutor.streamMs();
    size_t n = 0;
    int first = g_tutor.sentCount() > 6 ? g_tutor.sentCount() - 6 : 0;  // the newest few: what fits on a line
    for (int i = first; i < g_tutor.sentCount() && n + 8 < sizeof(u.sent); i++)
      n += (size_t)snprintf(u.sent + n, sizeof(u.sent) - n, i > first ? " %s" : "%s", g_tutor.sentText(i));
    u.hits = g_tutor.hits();
  }
  snprintf(u.note, sizeof(u.note), "%s", g_tutor.note());
  u.good = (uint8_t)g_tutor.recentGood();
  u.total = (uint8_t)g_tutor.recentTotal();
  u.holding = g_tutor.holding();
  u.sessGood = (uint16_t)g_tutor.sessionGood();
  u.sessTotal = (uint16_t)g_tutor.sessionTotal();
  uiTutor(u);
}

// Collects one command line from one link (USB or BLE each have their own).
struct LineIn {
  char line[MorsePlayer::kMaxText + 4];
  size_t n = 0;

  // echo: the serial monitor doesn't echo locally, so echo here (not for the web page).
  void feed(char c, bool echo) {
    if (c == '\r' || c == '\n') {
      if (n) {
        line[n] = 0;
        handleCommand(line);
        n = 0;
      }
    } else if (c == '\b' || c == 0x7f) {
      if (n) {
        n--;
        if (echo && !g_web) outs("\b \b");
      }
    } else if (n < sizeof(line) - 1 && isprint((unsigned char)c)) {
      if (echo && !g_web) {
        if (n == 0) outc('\n');  // start the command on its own line
        outc(c);
      }
      line[n++] = c;
    }
  }
};

void consoleTask(void*) {
  static LineIn usbLine, bleLine;
  int savedLevel = g_tutor.level();
  for (;;) {
    drainEdges();
    Event e;
    while (xQueueReceive(g_events, &e, pdMS_TO_TICKS(10)) == pdTRUE) {
      uint32_t now = nowMs();
      drainEdges();  // key edges always come before the event they led to
      if (g_web) {
        if (e.type == Event::Char) {
          outf("{\"t\":\"ch\",\"c\":\"");
          for (const char* p = e.s; *p; p++) {
            if (*p == '"' || *p == '\\') outc('\\');
            outc(*p);
          }
          outf("\",\"p\":\"%s\",\"conf\":%.2f,\"gap\":%.2f}\n", e.pat, (double)e.conf, (double)e.gap);
        } else if (e.type == Event::Word) {
          printWord(e.word);
        } else if (e.type == Event::SelfTest) {
          printSelfTest(e);
        } else if (e.type == Event::RandTest) {
          printRandTest(e);
        } else {
          outs(e.st_ok ? "{\"t\":\"pd\",\"brk\":1}\n" : "{\"t\":\"pd\"}\n");
        }
      } else if (e.type == Event::SelfTest) {
        printSelfTest(e);
      } else if (e.type == Event::RandTest) {
        printRandTest(e);
      } else if (g_tutor.active()) {
        // The tutor prints what you send and ignores word boundaries.
        if (e.type == Event::Char) g_tutor.onChar(e.s, e.pat, e.gap, now);
        else if (e.type == Event::PlayDone) g_tutor.onPlayDone(now);
      } else if (e.type == Event::Char) {
        outs(e.s);
        uiDecoded(e.s);
      } else if (e.type == Event::Word) {
        printWord(e.word);
        uiDecoded(" ");
      }
    }
    g_tutor.update(nowMs());
    if (g_tutor.level() != savedLevel) {  // progress survives a reboot
      savedLevel = g_tutor.level();
      saveSettings();
    }

    char touch[16];
    while (uiReadCommand(touch, sizeof(touch))) handleCommand(touch);
    uiSync();
    powerUpdate(nowMs());
    batteryUpdate(nowMs());

    uint8_t buf[32];
    int got = usbRead(buf, sizeof(buf));
    for (int i = 0; i < got; i++) usbLine.feed((char)buf[i], true);
    got = (int)bleRead(buf, sizeof(buf));
    for (int i = 0; i < got; i++) bleLine.feed((char)buf[i], false);
    outFlush();
  }
}

}  // namespace

extern "C" void app_main(void) {
  // Console output goes to USB and BLE through out.*; the rare printf (logs, a
  // pitch error in the keyer task) still reaches USB through the driver.
#ifdef PIN_SYS_EN
  boardPinHold(PIN_SYS_EN, 1);  // first thing: latch the power on
#endif
#ifdef PIN_LCD_BL
  boardPinHold(PIN_LCD_BL, 0);
#endif
  outInit();
  usb_serial_jtag_vfs_use_driver();

  g_tutor.begin(tutorPrint, tutorPlay, esp_random());
  loadSettings();
  toneInit();
  uiInit(esp_app_get_description()->version);
  powerInit();
  batteryInit();
  bleInit(BLE_NAME);

  g_events = xQueueCreate(16, sizeof(Event));
  g_settings = xQueueCreate(1, sizeof(Settings));
  g_play = xQueueCreate(1, sizeof(PlayReq));
  g_edges = xQueueCreate(160, sizeof(Edge));
  xQueueOverwrite(g_settings, &g_cfg);

  outf("\nCW trainer ready (firmware %s). Type ? and Enter for settings, e to start the tutor.\n",
       esp_app_get_description()->version);
  printSettings();
  outFlush();

  xTaskCreate(keyerTask, "keyer", 4096, nullptr, KEYER_PRIORITY, nullptr);
  xTaskCreate(consoleTask, "console", 6144, nullptr, 3, nullptr);
}
