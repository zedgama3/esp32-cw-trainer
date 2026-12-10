// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#pragma once
#include <stddef.h>

// Shared Morse table. Plain C++.
// Patterns use '.' and '-'. Prosigns are written "<AR>", "<KN>", "<SK>", "<BT>",
// "<BK>", "<AS>", "<HH>".

// Pattern -> text ("A", "<KN>", ...), or nullptr if unknown.
const char* morseToText(const char* pattern);

// Reads one token from `s` (a character, or a prosign like "<KN>"), case-insensitive.
// Returns its pattern, or nullptr if unknown/space. *consumed = bytes read (>= 1).
const char* morseFromText(const char* s, size_t* consumed);

// The table by index (0 .. morseCount() - 1): pattern and text of each entry.
size_t morseCount();
const char* morsePatternAt(size_t i);
const char* morseTextAt(size_t i);

// "-.-." -> "dah-di-dah-dit" (the last element is "dit", inner ones "di").
void morseRhythm(const char* pattern, char* out, size_t out_size);
