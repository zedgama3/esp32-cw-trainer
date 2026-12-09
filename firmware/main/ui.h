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
  bool pace;        // tutor at your own pace (no timed hints)
  uint8_t level;
  uint8_t group;
};

struct UiTutor {
  uint8_t phase;    // 0 off, 1 playing it for you, 2 your turn, 3 result
  bool ok;          // result: right
  bool hint;        // show the rhythm under the letters (the tutor decides when)
  char target[8];   // letters to send back
  char sent[40];    // what you sent, space separated
  char note[40];    // "Listen", "Your turn", "Try again", ...
  uint8_t good, total;  // recent rounds right / counted
};

#ifdef BOARD_HAS_SCREEN
void uiInit(const char* version);
void uiState(const UiState& s);             // settings page and status
void uiTutor(const UiTutor& t);             // tutor page
void uiDecoded(const char* s);              // adds decoded text to the Decode page
void uiLog(const char* s);                  // adds a line to the Test page (messages, self-test results)
bool uiReadCommand(char* line, size_t max); // next command from a touch; false if none
#else
inline void uiInit(const char*) {}
inline void uiState(const UiState&) {}
inline void uiTutor(const UiTutor&) {}
inline void uiDecoded(const char*) {}
inline void uiLog(const char*) {}
inline bool uiReadCommand(char*, size_t) { return false; }
#endif
