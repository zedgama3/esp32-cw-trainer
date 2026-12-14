// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
// Screen and touch for the Waveshare ESP32-S3-Touch-LCD-1.69: ST7789V2 240x280
// over SPI, CST816T touch over I2C, drawn with LVGL. See ui.h.
#include "ui.h"

#ifdef BOARD_HAS_SCREEN
#include <atomic>
#include <cstdio>
#include <cstring>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "morse.h"

namespace {

const int kW = 240, kH = 280;

QueueHandle_t g_cmds;  // touch -> console: command lines
struct Cmd { char line[12]; };

i2c_master_dev_handle_t g_touch;
std::atomic<bool> g_dark{false};       // backlight off: a touch only wakes the screen
std::atomic<uint32_t> g_touches{0};    // counts polls with a finger down (the console task's sign of use)

enum Page { PageHome, PageTutor, PageDecode, PageSettings, PageTest, PageCount };
lv_obj_t* g_page[PageCount];
Page g_cur = PageHome;

UiState g_st = {};

// Battery indicator: one label per page. Home shows the percentage too; the
// other pages only have room for the symbol, in the top right corner.
lv_obj_t* g_batt[PageCount];
UiTutor g_tu = {};

// Tutor page
lv_obj_t* g_tuStatus;
lv_obj_t* g_tuRow;    // one column per target letter: the letter, its rhythm under it
lv_obj_t* g_tuSent;
lv_obj_t* g_tuNote;
lv_obj_t* g_paceLbl;  // Mode button: timed hints, your own pace, or the stream

// Decode page
const size_t kDecMax = 240;
char g_decText[kDecMax + 1];
lv_obj_t* g_decBox;
lv_obj_t* g_dec;

// Test page
const size_t kLogMax = 500;
char g_logText[kLogMax + 1];
lv_obj_t* g_logBox;
lv_obj_t* g_log;

// Settings rows: label showing the value, and what the -/+ buttons send.
enum Row { RowWpm, RowFarns, RowPitch, RowLevel, RowGroup, RowAdvance, RowSleep, RowSwitch, RowCount };
lv_obj_t* g_rowVal[RowCount];
lv_obj_t* g_modeLbl;
lv_obj_t* g_swapLbl;
lv_obj_t* g_hintLbl;

void send(const char* fmt, int v = 0) {
  Cmd c;
  snprintf(c.line, sizeof(c.line), fmt, v);
  xQueueSend(g_cmds, &c, 0);
}

// ---- touch ----
void touchRead(lv_indev_t*, lv_indev_data_t* data) {
  static int16_t x = 0, y = 0;
  static bool swallow = false;  // this touch woke the screen: it presses nothing, until the finger lifts
  uint8_t reg = 0x02, b[5];
  data->state = LV_INDEV_STATE_RELEASED;
  // The controller doesn't answer while it sleeps (no finger): that reads as "released".
  // Every so often it answers with all FF bytes instead (seen every 10-30 s): not a finger.
  bool down = i2c_master_transmit_receive(g_touch, &reg, 1, b, sizeof(b), 20) == ESP_OK && b[0] >= 1 && b[0] <= 2;
  int16_t tx = (int16_t)(((b[1] & 0x0F) << 8) | b[2]), ty = (int16_t)(((b[3] & 0x0F) << 8) | b[4]);
  if (down && tx < kW && ty < kH) {
    g_touches++;
    if (g_dark) swallow = true;
    x = tx;
    y = ty;
    if (!swallow) data->state = LV_INDEV_STATE_PRESSED;
  } else {
    swallow = false;
  }
  data->point.x = x;
  data->point.y = y;
}

void touchInit() {
  gpio_set_direction((gpio_num_t)PIN_TP_RST, GPIO_MODE_OUTPUT);
  gpio_set_level((gpio_num_t)PIN_TP_RST, 0);
  vTaskDelay(pdMS_TO_TICKS(10));
  gpio_set_level((gpio_num_t)PIN_TP_RST, 1);
  vTaskDelay(pdMS_TO_TICKS(60));

  i2c_master_bus_config_t bus = {};
  bus.i2c_port = I2C_NUM_0;
  bus.sda_io_num = (gpio_num_t)PIN_I2C_SDA;
  bus.scl_io_num = (gpio_num_t)PIN_I2C_SCL;
  bus.clk_source = I2C_CLK_SRC_DEFAULT;
  bus.glitch_ignore_cnt = 7;
  bus.flags.enable_internal_pullup = true;  // the board also has 2.2k pull-ups
  i2c_master_bus_handle_t h;
  ESP_ERROR_CHECK(i2c_new_master_bus(&bus, &h));

  i2c_device_config_t dev = {};
  dev.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dev.device_address = 0x15;
  dev.scl_speed_hz = 400000;
  ESP_ERROR_CHECK(i2c_master_bus_add_device(h, &dev, &g_touch));

  // Keep the controller awake so every poll gets an answer (it would otherwise
  // sleep after a few seconds and only wake on a touch). Ignored if it fails.
  uint8_t noSleep[2] = {0xFE, 0x01};
  i2c_master_transmit(g_touch, noSleep, sizeof(noSleep), 20);
}

// ---- text boxes ----
// Appends to a fixed buffer shown by a label, dropping the oldest text when full.
void append(char* buf, size_t max, const char* s, lv_obj_t* label, lv_obj_t* box) {
  size_t have = strlen(buf), add = strlen(s);
  if (add > max) { s += add - max; add = max; }
  if (have + add > max) {
    size_t cut = have + add - max + max / 4;
    if (cut > have) cut = have;
    const char* nl = strchr(buf + cut, '\n');
    if (nl) cut = (size_t)(nl - buf) + 1;
    memmove(buf, buf + cut, have - cut + 1);
    have -= cut;
  }
  memcpy(buf + have, s, add + 1);
  lv_label_set_text_static(label, buf);
  lv_obj_update_layout(box);
  lv_obj_scroll_to_y(box, LV_COORD_MAX, LV_ANIM_OFF);
}

// ---- tutor page ----
lv_color_t green() { return lv_palette_main(LV_PALETTE_LIGHT_GREEN); }
lv_color_t grey() { return lv_palette_lighten(LV_PALETTE_GREY, 1); }

// Montserrat's 0 is close to its O, so a label of Morse text draws a slash through each 0, as
// hams write it. The font has no slashed zero, so the slash is drawn over the glyph's box.
void onSlashZeros(lv_event_t* e) {
  lv_obj_t* l = (lv_obj_t*)lv_event_get_target(e);
  const char* txt = lv_label_get_text(l);
  if (!txt || !strchr(txt, '0')) return;
  const lv_font_t* f = lv_obj_get_style_text_font(l, LV_PART_MAIN);
  lv_font_glyph_dsc_t g;
  if (!lv_font_get_glyph_dsc(f, &g, '0', 0) || !g.box_w) return;
  lv_area_t c;
  lv_obj_get_content_coords(l, &c);
  lv_draw_line_dsc_t d;
  lv_draw_line_dsc_init(&d);
  d.color = lv_obj_get_style_text_color_filtered(l, LV_PART_MAIN);
  d.opa = lv_obj_get_style_text_opa(l, LV_PART_MAIN);
  d.width = g.box_w / 7 > 2 ? g.box_w / 7 : 2;  // about Montserrat Medium's stroke
  d.round_start = d.round_end = 1;
  uint32_t id = 0;  // character index, counting UTF-8 sequences as one
  for (const char* p = txt; *p; p++) {
    if ((*p & 0xC0) == 0x80) continue;
    if (*p == '0') {
      lv_point_t pos;
      lv_label_get_letter_pos(l, id, &pos);
      int32_t x1 = c.x1 + pos.x + g.ofs_x;
      int32_t y1 = c.y1 + pos.y + (f->line_height - f->base_line) - g.box_h - g.ofs_y;
      int32_t in = g.box_w / 6;
      d.p1.x = x1 + in;
      d.p1.y = y1 + g.box_h - 1 - in / 2;
      d.p2.x = x1 + g.box_w - 1 - in;
      d.p2.y = y1 + in / 2;
      lv_draw_line(lv_event_get_layer(e), &d);
    }
    id++;
  }
}

void slashZeros(lv_obj_t* label) { lv_obj_add_event_cb(label, onSlashZeros, LV_EVENT_DRAW_POST, nullptr); }

// Rhythm as bars drawn to time: dit 1 unit, dah 3, gaps 1.
lv_obj_t* bars(lv_obj_t* parent, const char* pat, int unit) {
  lv_obj_t* r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_remove_flag(r, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(r, LV_SIZE_CONTENT, 8);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(r, unit, 0);
  lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  for (; *pat; pat++) {
    lv_obj_t* b = lv_obj_create(r);
    lv_obj_remove_style_all(b);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(b, unit * (*pat == '-' ? 3 : 1), 8);
    lv_obj_set_style_bg_color(b, grey(), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, 2, 0);
  }
  return r;
}

int patUnits(const char* pat) {
  int u = 0;
  for (const char* p = pat; *p; p++) u += (*p == '-' ? 3 : 1) + (p[1] ? 1 : 0);
  return u;
}

// ---- stream: a line of letters moving right to left ----
// The head (the letter to send) is large; the ones behind it are smaller and grey. The line
// drifts left one letter every streamMs (the rate you have been clearing them) and waits
// when the head reaches the left edge, so nothing is ever lost. Sending the head makes it
// disappear: the next letter is the head where it stands and the line carries on. Nothing
// ever jumps: clear them faster than the line moves and you wait for the next to arrive.
// The line also runs a little faster while the head is right of kStreamMid and a little
// slower while it is left of it, so at a steady pace the head settles there.
const int kStreamPitch = 56;   // px between letters
const int kStreamLeft = 40;    // head's centre when the line is waiting for you
const int kStreamMid = 110;    // where the head settles when the line matches your pace
const int kStreamRight = 150;  // where the head starts
const int kStreamOff = kW + kStreamPitch;  // head out of sight to the right: no further
const int kStreamN = 5;        // head + UiTutor::next
lv_obj_t* g_strLbl[kStreamN];
lv_obj_t* g_strHint;           // the rhythm under the head, when shown
int g_strHintW = 0;
float g_strX = kStreamRight;   // head's centre
uint16_t g_strCleared = 0;
bool g_strOn = false;          // the labels above exist
uint32_t g_strTick = 0;
bool g_strAsked = false;       // the hint has been asked for, for this head

// Your speed through the line, in wpm: a letter every 12000 / wpm ms is that speed sent
// with standard spacing (10 dits a letter, as in PARIS).
int streamWpm() { return g_tu.streamMs ? (12000 + g_tu.streamMs / 2) / g_tu.streamMs : 0; }

// Two bars along the bottom of the row. Nothing here is red.
// Speed: where your speed sits against the key's. The lighter stretch is the range to hold
// (kSpeedLo to kSpeedHi % of the key's speed): left of it there is room to go faster, right
// of it the letters are closer together than the key's speed allows for. The marker is
// green inside it.
// Progress, under it: how far the recent letters are towards the next letter being added
// (9 in 10 of the Pace window right first go, and the window full). It empties when one is.
const int kSpeedW = 200, kSpeedH = 8;
const int kSpeedMax = 150;               // % of the key's speed at the bar's right end
const int kSpeedLo = 80, kSpeedHi = 110;
const int kProgH = 5, kBarGap = 4;

// Height of the row's bottom part: the bars and the line of figures over them. It is kept
// free whether or not they are drawn yet, so nothing moves when they or the hint appear.
int streamBarsH() { return (g_st.advance ? kProgH + kBarGap : 0) + kSpeedH; }
const int kFigGap = 4;  // between the bars and the figures
int streamFootH() { return streamBarsH() + kFigGap + lv_font_get_line_height(&lv_font_montserrat_20); }

lv_obj_t* barRect(int x, int up, int w, int h, lv_color_t c) {
  lv_obj_t* o = lv_obj_create(g_tuRow);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(o, LV_OBJ_FLAG_IGNORE_LAYOUT);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_radius(o, h / 2, 0);
  lv_obj_set_style_bg_color(o, c, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_align(o, LV_ALIGN_BOTTOM_LEFT, x, -up);
  return o;
}

void streamBars() {
  const UiTutor& t = g_tu;
  const int x0 = (kW - 20 - kSpeedW) / 2;  // the row is the page less its padding
  lv_color_t track = lv_palette_darken(LV_PALETTE_GREY, 4);
  int up = 0;
  if (g_st.advance) {  // letters are being added: progress to the next one
    int win = g_st.advance, need = win * 9 / 10;
    int w = kSpeedW * (t.good < need ? t.good : need) / need;
    int full = kSpeedW * t.total / win;  // the window has to fill as well
    if (w > full) w = full;
    barRect(x0, 0, kSpeedW, kProgH, track);
    // Held back by a letter still going wrong (named in the status line): the bar dims, as
    // the count alone won't add the next letter until that one's record improves.
    if (w >= kProgH) barRect(x0, 0, w, kProgH, t.holding ? lv_palette_darken(LV_PALETTE_GREEN, 3) : green());
    up = kProgH + kBarGap;
  }
  int pct = streamWpm() * 100 / (g_st.wpm ? g_st.wpm : 1);
  if (pct > kSpeedMax) pct = kSpeedMax;
  barRect(x0, up, kSpeedW, kSpeedH, track);
  barRect(x0 + kSpeedW * kSpeedLo / kSpeedMax, up, kSpeedW * (kSpeedHi - kSpeedLo) / kSpeedMax, kSpeedH, lv_palette_darken(LV_PALETTE_GREY, 1));
  const int mw = 6;
  bool in = pct >= kSpeedLo && pct <= kSpeedHi;
  barRect(x0 + (kSpeedW - mw) * pct / kSpeedMax, up, mw, kSpeedH, in ? green() : lv_color_white());
}

// From the bottom of the row up: the bars, the figures, the head's rhythm (when shown), the
// letters. Each has its own place, so the figures stay up while the line waits with its hint.
void streamPlace() {
  int x = (int)g_strX;
  const int foot = streamFootH();
  const int headH = lv_font_get_line_height(&lv_font_montserrat_48);
  for (int i = 0; i < kStreamN; i++) {
    if (!g_strLbl[i]) continue;
    int h = lv_font_get_line_height(i == 0 ? &lv_font_montserrat_48 : &lv_font_montserrat_28);
    lv_obj_align(g_strLbl[i], LV_ALIGN_BOTTOM_LEFT, x + i * kStreamPitch - kStreamPitch / 2, -(foot + 21 + (headH - h) / 2));
  }
  if (g_strHint) {
    int hx = x - g_strHintW / 2;
    if (hx < 0) hx = 0;  // a long rhythm in words stays on the screen
    lv_obj_align(g_strHint, LV_ALIGN_BOTTOM_LEFT, hx, -(foot + (g_st.hint == 'W' ? 7 : 10)));
  }
}

void streamDraw() {
  const UiTutor& t = g_tu;
  if (!g_strOn) {  // just started: the line comes in from the right
    g_strX = kStreamRight;
    g_strCleared = t.cleared;
    g_strTick = lv_tick_get();
  }
  // Each letter cleared leaves the next one as the head, one place to the right.
  if (!g_strOn || t.cleared != g_strCleared) g_strAsked = false;
  g_strX += (float)kStreamPitch * (uint16_t)(t.cleared - g_strCleared);
  g_strCleared = t.cleared;
  if (g_strX > kStreamOff) g_strX = kStreamOff;
  g_strOn = true;
  g_strHint = nullptr;
  for (int i = 0; i < kStreamN; i++) g_strLbl[i] = nullptr;
  for (int i = 0; i < kStreamN; i++) {
    char s[2] = {i == 0 ? t.target[0] : t.next[i - 1], 0};
    if (!s[0]) break;
    lv_obj_t* l = lv_label_create(g_tuRow);
    lv_obj_add_flag(l, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_width(l, kStreamPitch);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, i == 0 ? &lv_font_montserrat_48 : &lv_font_montserrat_28, 0);
    if (i) lv_obj_set_style_text_color(l, grey(), 0);
    lv_label_set_text(l, s);
    slashZeros(l);
    g_strLbl[i] = l;
  }
  size_t used;
  const char* pat = morseFromText(t.target, &used);
  if (pat && t.hint && g_st.hint != 'O') {
    if (g_st.hint == 'W') {
      char r[40];
      morseRhythm(pat, r, sizeof(r));
      g_strHint = lv_label_create(g_tuRow);  // one line: there is no room to wrap
      lv_obj_set_style_text_color(g_strHint, grey(), 0);
      lv_label_set_text(g_strHint, r);
      lv_obj_update_layout(g_strHint);
      g_strHintW = lv_obj_get_width(g_strHint);
    } else {
      int units = patUnits(pat);
      int unit = 2 * kStreamLeft / units;
      if (unit > 5) unit = 5;
      if (unit < 1) unit = 1;
      g_strHintW = units * unit;
      g_strHint = bars(g_tuRow, pat, unit);
    }
    lv_obj_add_flag(g_strHint, LV_OBJ_FLAG_IGNORE_LAYOUT);
  }
  // Under the line: the share of recent letters right first go (over the Pace window: at 90%
  // the next letter is added), the same since the tutor started, and how many letters have
  // been cleared since then. A share waits for kShareMin letters. They stay up with the hint,
  // so they can be read while the line waits.
  if (t.total || t.cleared) {
    const int kShareMin = 5;
    lv_obj_t* l = lv_label_create(g_tuRow);
    lv_obj_add_flag(l, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(l, grey(), 0);
    char recent[8] = "-", avg[16] = "";
    if (t.total >= kShareMin) snprintf(recent, sizeof(recent), "%u%%", (unsigned)(t.good * 100 / t.total));
    if (t.sessTotal >= kShareMin) snprintf(avg, sizeof(avg), "avg %u%%   ", (unsigned)(t.sessGood * 100u / t.sessTotal));
    lv_label_set_text_fmt(l, "%s   %s" LV_SYMBOL_OK " %u", recent, avg, (unsigned)t.cleared);
    streamBars();
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -(streamBarsH() + kFigGap));
  }
  streamPlace();
}

// Moves the line along (LVGL task). It stops while the head waits at the left edge.
void onStreamTimer(lv_timer_t*) {
  uint32_t now = lv_tick_get();
  uint32_t dt = now - g_strTick;
  g_strTick = now;
  if (!g_strOn || g_cur != PageTutor || g_strX <= kStreamLeft || !g_tu.streamMs) return;
  if (dt > 200) dt = 200;
  int was = (int)g_strX;
  float gain = 1.0f + 0.6f * (g_strX - kStreamMid) / (float)(kStreamMid - kStreamLeft);  // 0.4 at the left edge
  if (gain > 2.0f) gain = 2.0f;
  g_strX -= gain * (float)kStreamPitch * (float)dt / (float)g_tu.streamMs;
  if (g_strX < kStreamLeft) g_strX = kStreamLeft;
  if ((int)g_strX != was) streamPlace();
  // The head has reached the end and is waiting: time for its rhythm.
  if (g_strX <= kStreamLeft && !g_tu.hint && !g_strAsked) {
    g_strAsked = true;
    send("r 1");
  }
}

void tutorDraw() {
  const UiTutor& t = g_tu;
  if (t.phase == 0) lv_label_set_text(g_tuStatus, "");
  else if (t.stream && t.cleared && t.holding) lv_label_set_text_fmt(g_tuStatus, "Working on %c   %d wpm", t.holding, streamWpm());
  else if (t.stream && t.cleared) lv_label_set_text_fmt(g_tuStatus, "%u letters   %d wpm", (unsigned)g_st.level, streamWpm());
  else if (t.total && !t.stream) lv_label_set_text_fmt(g_tuStatus, "%u letters   %u/%u right", (unsigned)g_st.level, (unsigned)t.good, (unsigned)t.total);
  else lv_label_set_text_fmt(g_tuStatus, "%u letters", (unsigned)g_st.level);

  lv_obj_clean(g_tuRow);
  int n = (int)strlen(t.target);
  if (!(n > 0 && t.stream)) g_strOn = false;  // its labels went with the row
  if (n > 0 && t.stream) {
    streamDraw();
  } else if (n > 0) {
    int colW = (kW - 20) / n;
    if (colW > 80) colW = 80;
    // One bar size for the whole group, so the longest letter still fits its column.
    int most = 1;
    for (int i = 0; i < n; i++) {
      char s[2] = {t.target[i], 0};
      size_t used;
      const char* pat = morseFromText(s, &used);
      if (pat && patUnits(pat) > most) most = patUnits(pat);
    }
    int unit = (colW - 4) / most;
    if (unit > 6) unit = 6;
    if (unit < 1) unit = 1;
    const lv_font_t* big = n <= 4 ? &lv_font_montserrat_48 : &lv_font_montserrat_28;
    for (int i = 0; i < n; i++) {
      lv_obj_t* col = lv_obj_create(g_tuRow);
      lv_obj_remove_style_all(col);
      lv_obj_remove_flag(col, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_size(col, colW, LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_row(col, 4, 0);
      lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);

      char s[2] = {t.target[i], 0};
      lv_obj_t* l = lv_label_create(col);
      lv_label_set_text(l, s);
      lv_obj_set_style_text_font(l, big, 0);
      slashZeros(l);
      // A letter turns green as you send it; a check turns them all green. Nothing is ever red.
      if (t.phase == 3 || (t.hits & (1u << i))) lv_obj_set_style_text_color(l, green(), 0);

      size_t used;
      const char* pat = morseFromText(s, &used);
      bool showHint = t.hint;  // the tutor decides when the rhythm appears
      if (!pat || !showHint || g_st.hint == 'O') continue;
      if (g_st.hint == 'W') {
        char r[40];
        morseRhythm(pat, r, sizeof(r));
        lv_obj_t* w = lv_label_create(col);
        lv_obj_set_width(w, colW);
        lv_label_set_long_mode(w, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(w, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(w, grey(), 0);
        lv_label_set_text(w, r);
      } else {
        bars(col, pat, unit);
      }
    }
  }

  // The full check takes the place of what you sent; the smaller one (all the letters, so the
  // same group once more) goes in the note line and what you sent stays up.
  // A stream has no note line, which leaves the row more room: its two notes ("New letter",
  // "Level up!") go where what you sent goes, until something is sent.
  bool noteUp = t.stream && t.phase && !t.sent[0] && t.note[0];
  if (t.stream && t.phase) lv_obj_add_flag(g_tuNote, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_remove_flag(g_tuNote, LV_OBJ_FLAG_HIDDEN);
  if (t.phase == 3 && t.ok) lv_label_set_text(g_tuSent, LV_SYMBOL_OK);
  else lv_label_set_text(g_tuSent, noteUp ? t.note : t.sent);
  lv_obj_set_style_text_color(g_tuSent, t.phase == 3 && t.ok ? green() : noteUp ? grey() : lv_color_white(), 0);
  if (t.phase == 3 && !t.ok) lv_label_set_text_fmt(g_tuNote, LV_SYMBOL_OK " %s", t.note);
  else lv_label_set_text(g_tuNote, t.note);
  lv_obj_set_style_text_color(g_tuNote, t.phase == 3 ? green() : grey(), 0);
}

// ---- events (LVGL task) ----
void show(Page p) {
  for (int i = 0; i < PageCount; i++) {
    if (i == p) lv_obj_remove_flag(g_page[i], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(g_page[i], LV_OBJ_FLAG_HIDDEN);
  }
  g_cur = p;
}

// Home tiles: the tutor runs while its page is open.
void onTile(lv_event_t* e) {
  Page p = (Page)(intptr_t)lv_event_get_user_data(e);
  if (p == PageTutor) {
    lv_label_set_text(g_tuNote, "");
    send("e");
  }
  show(p);
}

// Swiping right anywhere on a page goes back to Home (there is no Back button).
void onGesture(lv_event_t*) {
  lv_indev_t* indev = lv_indev_active();
  if (!indev || lv_indev_get_gesture_dir(indev) != LV_DIR_RIGHT || g_cur == PageHome) return;
  lv_indev_wait_release(indev);  // the swipe must not also press whatever it started on
  if (g_cur == PageTutor) send("q");
  show(PageHome);
}

// A tap anywhere on the tutor page that isn't a button: clear what's been sent and show the hint (again: play it).
void onTutorTap(lv_event_t*) { send("r"); }
void onPace(lv_event_t*) { send("a %d", (g_st.pace + 1) % 3); }  // timed -> my pace -> stream
void onSkip(lv_event_t*) { send("n"); }
// A tap near the tutor's two buttons but not on one (between them, above, or out to the screen's edges)
// counts as the nearer button: a near miss must not fall through to the page and ask for help instead.
void onTutorBar(lv_event_t* e) {
  lv_indev_t* indev = lv_indev_active();
  lv_point_t pt = {0, 0};
  if (indev) lv_indev_get_point(indev, &pt);
  if (pt.x < kW / 2) onPace(e);
  else onSkip(e);
}
void onMode(lv_event_t*) { send(g_st.mode == 'A' ? "m b" : g_st.mode == 'B' ? "m s" : "m a"); }
void onSwap(lv_event_t*) { send("x"); }
void onHint(lv_event_t*) { send(g_st.hint == 'B' ? "h w" : g_st.hint == 'W' ? "h o" : "h b"); }
void onSelfTest(lv_event_t*) { send("z"); }
void onBuzzer(lv_event_t*) { send("t"); }
void onClear(lv_event_t*) {
  g_decText[0] = 0;
  lv_label_set_text_static(g_dec, g_decText);
}

int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// -/+ on a settings row. user_data = row * 2 + (1 for plus).
void onStep(lv_event_t* e) {
  int id = (int)(intptr_t)lv_event_get_user_data(e);
  int dir = (id & 1) ? 1 : -1;
  switch (id / 2) {
    case RowWpm: g_st.wpm = (uint8_t)clampi(g_st.wpm + dir, MIN_WPM, MAX_WPM); send("w %d", g_st.wpm); break;
    case RowFarns: {
      // Below the lowest speed means off (0); stepping up from off starts at the lowest speed.
      int f = g_st.farns + dir;
      if (dir > 0 && g_st.farns == 0) f = MIN_WPM;
      if (f < MIN_WPM) f = 0;
      g_st.farns = (uint8_t)clampi(f, 0, MAX_WPM);
      send("f %d", g_st.farns);
      break;
    }
    case RowPitch: g_st.pitch = (uint16_t)clampi(g_st.pitch + dir * 50, MIN_PITCH, MAX_PITCH); send("p %d", g_st.pitch); break;
    case RowLevel: send("l %d", g_st.level + dir); break;
    case RowGroup: send("g %d", g_st.group + dir); break;
    case RowAdvance: {
      // 10 (quickest) .. 50, then "hold" (0): letters are added only from the Letters row.
      int a = g_st.advance;
      const int top = 50;  // Tutor::kMaxAdvance
      if (dir > 0) a = a == 0 ? 0 : a >= top ? 0 : a + 10;
      else a = a == 0 ? top : a <= 10 ? 10 : a - 10;
      send("d %d", a);
      break;
    }
    case RowSwitch: send("y %d", clampi((g_st.sp / 10 + dir) * 10, 0, 100)); break;
    case RowSleep: {
      // Minutes, then "off" (0) past the longest. A value set from the console steps to the nearest of these.
      static const uint8_t opts[] = {1, 2, 5, 10, 30, 0};
      const int n = (int)sizeof(opts);
      auto key = [](int m) { return m ? m : 1000; };
      int cur = key(g_st.sleep), pick = g_st.sleep;
      if (dir > 0) {
        for (int i = 0; i < n; i++) if (key(opts[i]) > cur) { pick = opts[i]; break; }
      } else {
        for (int i = n - 1; i >= 0; i--) if (key(opts[i]) < cur) { pick = opts[i]; break; }
      }
      if (pick == g_st.sleep) break;
      g_st.sleep = (uint8_t)pick;
      send("i %d", pick);
      break;
    }
  }
}

// ---- building the pages ----
lv_obj_t* button(lv_obj_t* parent, const char* text, lv_event_cb_t cb, void* user = nullptr, lv_obj_t** label = nullptr) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
  lv_obj_t* l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
  lv_obj_center(l);
  if (label) *label = l;
  return b;
}

lv_obj_t* box(lv_obj_t* parent) {  // plain container, no border or padding
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);  // taps fall through to the page
  return o;
}

lv_obj_t* page(lv_obj_t* scr, Page id) {
  lv_obj_t* p = box(scr);
  lv_obj_set_size(p, kW, kH);
  // The panel has rounded corners: keep content away from them.
  lv_obj_set_style_pad_hor(p, 10, 0);
  lv_obj_set_style_pad_ver(p, 14, 0);
  lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(p, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(p, 8, 0);
  if (id != PageHome) lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
  g_page[id] = p;
  return p;
}

// A page's battery indicator. It sits outside the page's layout, so it takes no room.
void battLabel(Page id) {
  lv_obj_t* l = lv_label_create(g_page[id]);
  lv_obj_add_flag(l, LV_OBJ_FLAG_IGNORE_LAYOUT);
  lv_obj_set_style_text_color(l, grey(), 0);
  lv_label_set_text(l, "");
  if (id == PageHome) lv_obj_align(l, LV_ALIGN_TOP_MID, 0, -20);  // in the space above the tiles
  else lv_obj_align(l, LV_ALIGN_TOP_RIGHT, 0, 0);
  g_batt[id] = l;
}

// Top of a page: its name in small type.
void title(lv_obj_t* p, const char* name) {
  lv_obj_t* l = lv_label_create(p);
  lv_label_set_text(l, name);
  lv_obj_set_style_text_color(l, grey(), 0);
}

void tile(lv_obj_t* parent, const char* icon, const char* name, lv_palette_t color, Page target) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_set_size(b, 105, 111);
  lv_obj_set_style_bg_color(b, lv_palette_darken(color, 2), 0);
  lv_obj_set_style_radius(b, 22, 0);
  lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(b, 8, 0);
  lv_obj_add_event_cb(b, onTile, LV_EVENT_CLICKED, (void*)(intptr_t)target);
  lv_obj_t* i = lv_label_create(b);
  lv_label_set_text(i, icon);
  lv_obj_set_style_text_font(i, &lv_font_montserrat_48, 0);
  lv_obj_t* l = lv_label_create(b);
  lv_label_set_text(l, name);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
}

void stepRow(lv_obj_t* parent, Row row, const char* name) {
  lv_obj_t* r = box(parent);
  lv_obj_set_size(r, LV_PCT(100), 48);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

  lv_obj_t* n = lv_label_create(r);
  lv_label_set_text(n, name);
  lv_obj_set_width(n, 62);

  lv_obj_t* minus = button(r, LV_SYMBOL_MINUS, onStep, (void*)(intptr_t)(row * 2));
  lv_obj_add_event_cb(minus, onStep, LV_EVENT_LONG_PRESSED_REPEAT, (void*)(intptr_t)(row * 2));
  lv_obj_set_size(minus, 50, 46);

  g_rowVal[row] = lv_label_create(r);
  lv_obj_set_width(g_rowVal[row], 52);
  lv_obj_set_style_text_align(g_rowVal[row], LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(g_rowVal[row], &lv_font_montserrat_20, 0);

  lv_obj_t* plus = button(r, LV_SYMBOL_PLUS, onStep, (void*)(intptr_t)(row * 2 + 1));
  lv_obj_add_event_cb(plus, onStep, LV_EVENT_LONG_PRESSED_REPEAT, (void*)(intptr_t)(row * 2 + 1));
  lv_obj_set_size(plus, 50, 46);
}

// A scrolling text area that fills the rest of the page.
lv_obj_t* textBox(lv_obj_t* p, const lv_font_t* font, char* buf, lv_obj_t** label) {
  lv_obj_t* b = box(p);
  lv_obj_set_width(b, LV_PCT(100));
  lv_obj_set_flex_grow(b, 1);
  lv_obj_add_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(b, LV_DIR_VER);
  *label = lv_label_create(b);
  lv_obj_set_width(*label, LV_PCT(100));
  lv_label_set_long_mode(*label, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_font(*label, font, 0);
  lv_label_set_text_static(*label, buf);
  return b;
}

void build(const char* version) {
  lv_obj_t* scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
  lv_obj_set_style_text_color(scr, lv_color_white(), 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(scr, onGesture, LV_EVENT_GESTURE, nullptr);

  // ---- home: four tiles ----
  lv_obj_t* p = page(scr, PageHome);
  lv_obj_set_flex_flow(p, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_flex_align(p, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_BETWEEN);
  lv_obj_set_style_pad_top(p, 34, 0);  // room for the battery indicator
  tile(p, LV_SYMBOL_AUDIO, "Tutor", LV_PALETTE_BLUE, PageTutor);
  tile(p, LV_SYMBOL_EDIT, "Decode", LV_PALETTE_GREEN, PageDecode);
  tile(p, LV_SYMBOL_SETTINGS, "Settings", LV_PALETTE_BLUE_GREY, PageSettings);
  tile(p, LV_SYMBOL_OK, "Test", LV_PALETTE_DEEP_ORANGE, PageTest);

  // ---- tutor: the letters to send, as large as they fit ----
  p = page(scr, PageTutor);
  lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(p, onTutorTap, LV_EVENT_CLICKED, nullptr);
  g_tuStatus = lv_label_create(p);
  lv_obj_set_style_text_color(g_tuStatus, grey(), 0);
  g_tuRow = box(p);
  lv_obj_set_size(g_tuRow, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(g_tuRow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(g_tuRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_flex_grow(g_tuRow, 1);
  lv_timer_create(onStreamTimer, 33, nullptr);
  g_tuSent = lv_label_create(p);
  lv_obj_set_style_text_font(g_tuSent, &lv_font_montserrat_28, 0);
  lv_label_set_text(g_tuSent, "");
  slashZeros(g_tuSent);
  g_tuNote = lv_label_create(p);
  lv_obj_set_style_text_font(g_tuNote, &lv_font_montserrat_20, 0);
  lv_label_set_text(g_tuNote, "");
  lv_obj_t* bar = box(p);
  lv_obj_set_size(bar, LV_PCT(100), 50);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(bar, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(bar, 16);  // down and out to the glass edges, and 16 px above the buttons
  lv_obj_add_event_cb(bar, onTutorBar, LV_EVENT_CLICKED, nullptr);
  lv_obj_set_size(button(bar, "", onPace, nullptr, &g_paceLbl), 106, 48);
  lv_obj_set_size(button(bar, "Skip " LV_SYMBOL_NEXT, onSkip), 106, 48);

  // ---- decode: what you key, in large type ----
  p = page(scr, PageDecode);
  title(p, "Decode");
  g_decBox = textBox(p, &lv_font_montserrat_28, g_decText, &g_dec);
  slashZeros(g_dec);
  lv_obj_set_size(button(p, "Clear", onClear), 120, 44);

  // ---- settings ----
  p = page(scr, PageSettings);
  lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(p, LV_DIR_VER);
  title(p, "Settings");
  stepRow(p, RowWpm, "Speed");
  stepRow(p, RowFarns, "Spacing");
  stepRow(p, RowPitch, "Pitch");
  stepRow(p, RowLevel, "Letters");
  stepRow(p, RowGroup, "Group");
  stepRow(p, RowAdvance, "Pace");
  stepRow(p, RowSleep, "Sleep");
  stepRow(p, RowSwitch, "B wait");  // Iambic B switchpoint
  lv_obj_set_size(button(p, "", onHint, nullptr, &g_hintLbl), LV_PCT(100), 46);
  lv_obj_set_size(button(p, "", onMode, nullptr, &g_modeLbl), LV_PCT(100), 46);
  lv_obj_set_size(button(p, "", onSwap, nullptr, &g_swapLbl), LV_PCT(100), 46);

  // ---- test ----
  p = page(scr, PageTest);
  title(p, "Test");
  lv_obj_t* row = box(p);
  lv_obj_set_size(row, LV_PCT(100), 46);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_size(button(row, "Self-test", onSelfTest), 116, 44);
  lv_obj_set_size(button(row, "Buzzer", onBuzzer), 96, 44);
  snprintf(g_logText, sizeof(g_logText), "Firmware %s\n%s\n", version, BOARD_NAME);
  g_logBox = textBox(p, &lv_font_montserrat_14, g_logText, &g_log);

  for (int i = 0; i < PageCount; i++) battLabel((Page)i);
}

void settingsDraw() {
  lv_label_set_text_fmt(g_rowVal[RowWpm], "%u", (unsigned)g_st.wpm);
  if (g_st.farns && g_st.farns < g_st.wpm) lv_label_set_text_fmt(g_rowVal[RowFarns], "%u", (unsigned)g_st.farns);
  else lv_label_set_text(g_rowVal[RowFarns], "off");
  lv_label_set_text_fmt(g_rowVal[RowPitch], "%u", (unsigned)g_st.pitch);
  lv_label_set_text_fmt(g_rowVal[RowLevel], "%u", (unsigned)g_st.level);
  lv_label_set_text_fmt(g_rowVal[RowGroup], "%u", (unsigned)g_st.group);
  if (g_st.advance) lv_label_set_text_fmt(g_rowVal[RowAdvance], "%u", (unsigned)g_st.advance);
  else lv_label_set_text(g_rowVal[RowAdvance], "hold");
  if (g_st.sleep) lv_label_set_text_fmt(g_rowVal[RowSleep], "%um", (unsigned)g_st.sleep);
  else lv_label_set_text(g_rowVal[RowSleep], "off");
  if (g_st.sp) lv_label_set_text_fmt(g_rowVal[RowSwitch], "%u%%", (unsigned)g_st.sp);
  else lv_label_set_text(g_rowVal[RowSwitch], "std");
  lv_label_set_text(g_paceLbl, g_st.pace == 2 ? "Stream" : g_st.pace == 1 ? "My pace" : "Timed");
  lv_label_set_text_fmt(g_hintLbl, "Hints: %s", g_st.hint == 'W' ? "words" : g_st.hint == 'O' ? "off" : "bars");
  lv_label_set_text_fmt(g_modeLbl, "Key: %s", g_st.mode == 'A' ? "Iambic A" : g_st.mode == 'S' ? "Straight" : "Iambic B");
  lv_label_set_text_fmt(g_swapLbl, "Paddles: %s", g_st.swap ? "swapped" : "normal");
}

}  // namespace

void uiInit(const char* version) {
  g_cmds = xQueueCreate(8, sizeof(Cmd));

  // ---- display ----
  spi_bus_config_t bus = {};
  bus.sclk_io_num = PIN_LCD_SCL;
  bus.mosi_io_num = PIN_LCD_SDA;
  bus.miso_io_num = -1;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = kW * 40 * 2;
  ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

  esp_lcd_panel_io_spi_config_t ioc = {};
  ioc.cs_gpio_num = (gpio_num_t)PIN_LCD_CS;
  ioc.dc_gpio_num = (gpio_num_t)PIN_LCD_DC;
  ioc.spi_mode = 0;
  ioc.pclk_hz = 40 * 1000 * 1000;
  ioc.trans_queue_depth = 10;
  ioc.lcd_cmd_bits = 8;
  ioc.lcd_param_bits = 8;
  esp_lcd_panel_io_handle_t io;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &ioc, &io));

  esp_lcd_panel_dev_config_t pc = {};
  pc.reset_gpio_num = (gpio_num_t)PIN_LCD_RST;
  pc.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
  pc.bits_per_pixel = 16;
  esp_lcd_panel_handle_t panel;
  ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &pc, &panel));
  esp_lcd_panel_reset(panel);
  esp_lcd_panel_init(panel);
  esp_lcd_panel_invert_color(panel, true);  // IPS panel
  esp_lcd_panel_set_gap(panel, 0, 20);      // 240x280 glass on a 240x320 controller
  esp_lcd_panel_disp_on_off(panel, true);

  lvgl_port_cfg_t lp = ESP_LVGL_PORT_INIT_CONFIG();
  lp.task_priority = 2;   // far below the keyer task
  lp.task_affinity = 1;   // and on the other core
  ESP_ERROR_CHECK(lvgl_port_init(&lp));

  lvgl_port_display_cfg_t dc = {};
  dc.io_handle = io;
  dc.panel_handle = panel;
  dc.buffer_size = kW * 40;
  dc.double_buffer = false;
  dc.hres = kW;
  dc.vres = kH;
  dc.color_format = LV_COLOR_FORMAT_RGB565;
  dc.flags.buff_dma = true;
  dc.flags.swap_bytes = true;
  lv_display_t* disp = lvgl_port_add_disp(&dc);

  touchInit();

  lvgl_port_lock(0);
  lv_indev_t* indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touchRead);
  lv_indev_set_display(indev, disp);
  build(version);
  lvgl_port_unlock();

  vTaskDelay(pdMS_TO_TICKS(120));  // let the first frame reach the panel before lighting it
  gpio_set_level((gpio_num_t)PIN_LCD_BL, 1);
}

void uiState(const UiState& s) {
  lvgl_port_lock(0);
  g_st = s;
  settingsDraw();
  tutorDraw();  // the hint style and letter count show there
  lvgl_port_unlock();
}

void uiTutor(const UiTutor& t) {
  lvgl_port_lock(0);
  g_tu = t;
  tutorDraw();
  lvgl_port_unlock();
}

void uiDecoded(const char* s) {
  lvgl_port_lock(0);
  append(g_decText, kDecMax, s, g_dec, g_decBox);
  lvgl_port_unlock();
}

void uiLog(const char* s) {
  lvgl_port_lock(0);
  append(g_logText, kLogMax, s, g_log, g_logBox);
  // A message while the tutor page is idle (e.g. the phone has the tutor) shows there too.
  if (g_cur == PageTutor && g_tu.phase == 0 && s[0] != '\n') lv_label_set_text(g_tuNote, s);
  lvgl_port_unlock();
}

bool uiReadCommand(char* line, size_t max) {
  Cmd c;
  if (xQueueReceive(g_cmds, &c, 0) != pdTRUE) return false;
  snprintf(line, max, "%s", c.line);
  return true;
}

void uiScreen(bool on) {
  g_dark = !on;
  gpio_set_level((gpio_num_t)PIN_LCD_BL, on ? 1 : 0);
}

uint32_t uiTouches() { return g_touches; }

void uiBattery(int percent, bool usb) {
  lvgl_port_lock(0);
  const char* sym = percent >= 88 ? LV_SYMBOL_BATTERY_FULL : percent >= 63 ? LV_SYMBOL_BATTERY_3 :
                    percent >= 38 ? LV_SYMBOL_BATTERY_2 : percent >= 13 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
  lv_color_t color = percent <= BAT_LOW_PCT ? lv_palette_main(LV_PALETTE_RED) : grey();
  for (int i = 0; i < PageCount; i++) {
    lv_obj_t* l = g_batt[i];
    if (percent < 0) lv_label_set_text(l, "");
    else if (i == PageHome) lv_label_set_text_fmt(l, "%s%s  %d%%", usb ? LV_SYMBOL_USB "  " : "", sym, percent);
    else lv_label_set_text(l, sym);
    lv_obj_set_style_text_color(l, color, 0);
  }
  lvgl_port_unlock();
}
#endif  // BOARD_HAS_SCREEN
