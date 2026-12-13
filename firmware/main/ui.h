// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
// On-board screen and touch (the watch only). Boards without a screen get
// empty functions, so callers don't need #ifdefs.
//
// Home is four tiles: Tutor, Decode, Settings, Test; swiping right on a page
// goes back to Home. The screen never changes
// settings itself: a touch queues the same command line the serial console
// takes ("w 20", "e", "r"), and the console task runs it.
// All functions are called from the console task (uiInit from app_main).
#include <stddef.h>
#include <stdint.h>

#include "config.h"

struct UiState {
  uint8_t wpm;
  uint8_t farns;
  uint16_t pitch;
  char mode;        // 'A', 'B', 'S'
  bool swap;
  char hint;        // how the tutor's rhythm hint is drawn: 'B' bars, 'W' words, 'O' never
  uint8_t pace;     // tutor mode: 0 timed hints, 1 your own pace, 2 stream
  uint8_t level;
  uint8_t group;
  uint8_t advance;  // first attempts looked at before a letter is added (0 = never added)
  uint8_t sleep;    // minutes without use before the watch turns off (0 = never)
  uint8_t sp;       // Iambic B switchpoint, % of a dit (0 = standard B)
};

struct UiTutor {
  uint8_t phase;    // 0 off, 1 playing it for you, 2 your turn, 3 a check
  bool ok;          // the check: sent as the group (false: all its letters, so the same group once more)
  uint8_t hits;     // bit i: letter i of the target has been sent (drawn green)
  bool hint;        // show the rhythm under the letters (the tutor decides when)
  char target[8];   // letters to send back
  bool stream;      // a line of letters moving right to left: target is its head, next the letters behind it
  char next[6];
  uint16_t cleared; // goes up each time the head is sent and clears
  uint16_t streamMs;  // time for the line to move along by one letter
  char sent[40];    // what you sent, space separated
  char note[40];    // "Listen", "Your turn", "Once more", ...
  uint8_t good, total;  // recent rounds right / counted
  char holding;         // a letter still going wrong, which holds back the next new one (0: none)
  uint16_t sessGood, sessTotal;  // the same since the tutor started
};

#ifdef BOARD_HAS_SCREEN
void uiInit(const char* version);
void uiState(const UiState& s);             // settings page and status
void uiTutor(const UiTutor& t);             // tutor page
void uiDecoded(const char* s);              // adds decoded text to the Decode page
void uiLog(const char* s);                  // adds a line to the Test page (messages, self-test results)
bool uiReadCommand(char* line, size_t max); // next command from a touch; false if none
void uiScreen(bool on);                     // backlight; the touch that wakes a dark screen does nothing else
uint32_t uiTouches();                       // goes up while a finger is on the screen
void uiBattery(int percent, bool usb);      // battery indicator (percent < 0: not known yet); usb: a computer is connected
#else
inline void uiInit(const char*) {}
inline void uiState(const UiState&) {}
inline void uiTutor(const UiTutor&) {}
inline void uiDecoded(const char*) {}
inline void uiLog(const char*) {}
inline bool uiReadCommand(char*, size_t) { return false; }
inline void uiScreen(bool) {}
inline uint32_t uiTouches() { return 0; }
inline void uiBattery(int, bool) {}
#endif
