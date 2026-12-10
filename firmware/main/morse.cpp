// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "morse.h"

#include <ctype.h>
#include <string.h>

namespace {

struct Entry { const char* pat; const char* text; };

const Entry kTable[] = {
  {".-", "A"}, {"-...", "B"}, {"-.-.", "C"}, {"-..", "D"}, {".", "E"},
  {"..-.", "F"}, {"--.", "G"}, {"....", "H"}, {"..", "I"}, {".---", "J"},
  {"-.-", "K"}, {".-..", "L"}, {"--", "M"}, {"-.", "N"}, {"---", "O"},
  {".--.", "P"}, {"--.-", "Q"}, {".-.", "R"}, {"...", "S"}, {"-", "T"},
  {"..-", "U"}, {"...-", "V"}, {".--", "W"}, {"-..-", "X"}, {"-.--", "Y"},
  {"--..", "Z"},
  {"-----", "0"}, {".----", "1"}, {"..---", "2"}, {"...--", "3"}, {"....-", "4"},
  {".....", "5"}, {"-....", "6"}, {"--...", "7"}, {"---..", "8"}, {"----.", "9"},
  {".-.-.-", "."}, {"--..--", ","}, {"..--..", "?"}, {"-..-.", "/"},
  {"-....-", "-"}, {".----.", "'"}, {".-..-.", "\""}, {"---...", ":"},
  {"-.-.-.", ";"}, {".--.-.", "@"}, {"-.-.--", "!"}, {"-.--.-", ")"},
  // Prosigns
  {"-...-", "<BT>"}, {".-.-.", "<AR>"}, {"-.--.", "<KN>"}, {"...-.-", "<SK>"},
  {"-...-.-", "<BK>"}, {".-...", "<AS>"}, {"........", "<HH>"},
};
const size_t kN = sizeof(kTable) / sizeof(kTable[0]);

}  // namespace

size_t morseCount() { return kN; }
const char* morsePatternAt(size_t i) { return i < kN ? kTable[i].pat : ""; }
const char* morseTextAt(size_t i) { return i < kN ? kTable[i].text : ""; }

const char* morseToText(const char* pattern) {
  for (size_t i = 0; i < kN; i++) {
    if (strcmp(kTable[i].pat, pattern) == 0) return kTable[i].text;
  }
  return nullptr;
}

const char* morseFromText(const char* s, size_t* consumed) {
  *consumed = 1;
  if (!*s || *s == ' ') return nullptr;
  if (*s == '<') {
    const char* end = strchr(s, '>');
    if (end) {
      size_t len = (size_t)(end - s) + 1;
      *consumed = len;
      for (size_t i = 0; i < kN; i++) {
        const char* t = kTable[i].text;
        if (strlen(t) != len) continue;
        size_t k = 0;
        while (k < len && toupper((unsigned char)s[k]) == t[k]) k++;
        if (k == len) return kTable[i].pat;
      }
      return nullptr;
    }
  }
  char c = (char)toupper((unsigned char)*s);
  for (size_t i = 0; i < kN; i++) {
    if (kTable[i].text[0] == c && kTable[i].text[1] == 0) return kTable[i].pat;
  }
  return nullptr;
}

void morseRhythm(const char* pattern, char* out, size_t out_size) {
  if (!out_size) return;
  out[0] = 0;
  size_t n = 0;
  for (size_t i = 0; pattern[i]; i++) {
    const char* w = pattern[i] == '-' ? "dah" : (pattern[i + 1] ? "di" : "dit");
    if (i && n + 1 < out_size) out[n++] = '-';
    for (const char* p = w; *p && n + 1 < out_size; p++) out[n++] = *p;
  }
  out[n] = 0;
}
