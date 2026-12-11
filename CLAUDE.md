# CW Trainer / QSO Simulator — ESP32-C6

Firmware for a small, wireless CW (Morse) trainer. The ESP32 handles the paddle, keyer, sidetone and decoder. A phone, connected over BLE, provides the other half of a simulated or internet QSO. Full design: `docs/DESIGN.md`. Read it before making architecture changes.

These are the rules Claude Code follows in this repo. They apply to human contributors too.

## Hardware (current)
- Board: **ESP32-C6 Super Mini** (ESP32-C6FH4, 4 MB flash in the chip; single-core RISC-V 160 MHz, BLE 5, **no PSRAM, no capacitive touch, no DAC**). Identified 2026-12-01; the plan originally assumed a DevKitC-1. Pins broken out: 0–9, 12–23 (GPIO10/11 are not). On-board WS2812 RGB LED on GPIO8, LED on GPIO15.
- Paddle: iambic, on a 3.5mm TRS jack. A straight key uses tip and sleeve only.
- Sidetone: 3-pin passive buzzer module (VCC→3V3, GND, I/O→GPIO18), driven by LEDC PWM. Confirmed passive 2026-12-01 with the `t` test (click on steady levels, tones at 600 Hz and 2.5 kHz); silent when the pin idles LOW.

| Signal | GPIO | Notes |
|---|---|---|
| Dit (jack tip) | 2 | INPUT_PULLUP, active LOW |
| Dah (jack ring) | 3 | INPUT_PULLUP, active LOW |
| Piezo | 18 | LEDC tone, other leg to GND |
| Jack sleeve | GND | |

### Charger and battery pads
- Charger: SOT23-5 linear Li-ion charger marked **LTH7** (LTC4054-4.2 or the Fuman LTH7R clone; same pinout, 4.2 V float). Datasheets are in Google Drive under `Hobbies/Electronics/ESP32-C6 Super Mini` (reviewed 2026-12-08). There is no board schematic there, so the wiring below is inferred, not confirmed.
- **The green LED is the charger's CHRG status output, not a GPIO.** Firmware can't control it. It flashes constantly with no battery attached: the charge cycle ends as soon as the BAT capacitor reaches 4.2 V and restarts when it sags about 100–150 mV. Harmless. With a LiPo it should be on while charging and off when full.
- Battery: the **B+ / B- pads are the only connection the board charges** (no JST socket). The 5V pin (regulated 5 V) and 3V3 pin (regulated 3.3 V only, never a bare LiPo) bypass the charger.
- The charger only charges: neither datasheet lists over-discharge, short-circuit or reverse-battery protection. Use a protected cell and check polarity before soldering.
- Charge current is set by the resistor on PROG (pin 5): I ≈ 1000 / R, up to 500 mA (LTH7R) or 800 mA (LTC4054). The value on this board hasn't been read; check it before using a cell under about 300 mAh.

**Don't use:** GPIO 4, 5, 8, 9, 15 (strapping/boot; 8 = RGB LED, 15 = LED), 12/13 (USB), 16/17 (UART0). Free for new parts: 14, 19–23.

## Second board: the watch (port started 2026-12-09, branch `s3-watch`)
- **Waveshare ESP32-S3-Touch-LCD-1.69 V2** (ESP32-S3R8: dual core, 16 MB flash, 8 MB PSRAM, native USB 303a:1001 like the C6). On board: 240×280 ST7789V2 LCD, CST816T touch, QMI8658C motion sensor, PCF85063 clock, passive buzzer, Li-ion charger. Schematics, datasheets and the factory firmware dump are in Google Drive under `Hobbies/Electronics/ESP32-S3-Touch-LCD-1.69 (Waveshare watch)` and in `~/git/esp32-watch/docs/`.
- One codebase, one build per chip: `config.h` picks the pins from the target; per-chip settings are in `firmware/sdkconfig.defaults.<target>`. Build the watch with `idf.py -B build-s3 -D SDKCONFIG=sdkconfig.s3 -D IDF_TARGET=esp32s3 build`. Keep the C6 build working.
- Watch pins: dit 2 (pad TP8), dah 3 (TP9), buzzer 42, SYS_EN 41 (held HIGH to stay on when on battery), SYS_OUT 40 (PWR button), LCD DC/CS/SCL/SDA/RST/BL 4/5/6/7/8/15, I2C SCL/SDA 10/11, touch RST/INT 13/14, battery ADC 1. Spare pads: GPIO17, 18. **The buzzer pin must idle LOW** or the board heats up.
- No pin header, only solder pads. Paddle not soldered yet; the self-test (`z`) passes 20/20 on GPIO2/3 without it. Screen: `ui.*` (LVGL 9 through `esp_lvgl_port`, S3 build only; other boards get empty functions). Home is four tiles (Tutor, Decode, Settings, Test); the Tutor page shows the target letters large; the rhythm under them (bars, words or never: `h b|w|o`) appears when the tutor says so. The tutor stays plain C++ and exposes the round through read-only accessors (`phase()`, `target()`, `note()`, `rev()`); the serial text is unchanged.
- Screen rule: the UI never changes settings itself. A touch queues the same command line the serial console takes (`w 20`, `e`, `r`) and the console task runs it; `uiPrint` mirrors tutor and decoded text to the screen. The LVGL task is low priority on core 1 so it can't delay the keyer.
- Power: the console task's `powerUpdate` (main.cpp) runs the sleep timer and the PWR button (SYS_OUT, GPIO40, LOW while pressed). Not used for `i <0-60>` minutes (Sleep row in Settings, NVS `sleep`, default 5, 0 = never): the backlight goes off first (after 1 min, or half the time if sooner), then settings are saved and SYS_EN is dropped. Holding PWR 1.5 s does the same at once. On USB the board can't turn off (VBUS feeds the regulator), so it stays dark and any use (paddle, touch, PWR, command, playback: `g_activeMs`) lights it and latches SYS_EN again. The touch that wakes a dark screen is swallowed in `touchRead`, and the paddle press that wakes it is swallowed in the keyer task (`g_dark`, until the paddle is let go): no tone, nothing decoded (user's request, 2026-12-09). Nothing tells the firmware whether USB power is present (VBUS and the charger's STAT pin reach no GPIO).
- Power latch: on battery the PWR button powers the board only while pressed (it pulls Q5's gate low); SYS_EN HIGH (T2) keeps it on. `firmware/bootloader_components/power_latch` drives SYS_EN HIGH at the start of the bootloader (added 2026-12-09, so a short press is enough; not yet confirmed on battery), and `app_main` does it again. After adding or removing a bootloader component, delete `build-s3/bootloader*` so the bootloader is rebuilt with it.
- Battery (added 2026-12-09): GPIO1 reads a third of the battery voltage (200K/100K divider, per the schematic). `batteryUpdate` in the console task (main.cpp) reads it every 2 s, smooths it and turns it into a percentage from a typical Li-ion curve; `uiBattery` draws a symbol in the top right of every page and the percentage on Home (red at 15% or under); `b` prints the voltage. It reads high while charging, and with no battery on USB it reads full. `usb_serial_jtag_is_connected()` shows a USB symbol when a computer is connected (a plain charger isn't seen). There is no low-battery turn-off yet.
- Every reset drops the board from WSL; keep `usbipd.exe attach --wsl --busid <id> --auto-attach` running in Windows.
- Rule 6 (no on-device LLM) is about the C6; the watch has PSRAM, so it could be revisited there. Ask first.

## Firmware tutor (changed 2026-12-09)
The firmware tutor is no longer an echo tutor. It shows the letters and you send them. **Nothing is ever marked wrong** (user's rule, 2026-12-09: give the learner as many chances at a green check as possible and nothing that reads as failure; they can see what they sent). It keeps listening: the moment the last letters sent are the group, that is the check and a new group follows. Every letter of the group sent but with extras or out of order (each letter turns green on the watch as it's hit, `hits()`) gets a smaller check after a second of silence and the same group again. Help fades as you learn: a new letter is played once, the first time it comes up; after that the rhythm hint appears only if you send nothing for a while (3 s + 1.5 s per point of `know`, 0–5, of the weakest letter), and the sound 3 s after the hint, never before it. Once anything has been sent for a group it is never played unless asked for (the user found repeated examples infuriating); the hint appears quietly after three groups' worth of letters with no match. Keying over an example is accepted. Stuck on a group (three groups' worth of letters, no match) with one of its letters never sent, the tutor drops to that single letter ("Just this one"), then brings the group back. Only groups right first go with no help count towards the next letter (9 of the last 10). The 10 is a setting (`d <10-50>`, `d 0` = never add; the Pace row in the watch's Settings; NVS `tadv`) for learners who want longer on what they know. Which letters come up is spaced repetition, tracked silently per letter (user's request, 2026-12-09): `know` is the letter's Leitner box. Right first go with no help moves it up a box and it returns after a longer gap (2, 3, 5, 8, 12, 18 rounds); wrong first go, or needing the sound, drops it two boxes and it returns after one round's break; a letter wrong 3 or more of its last 10 times (`history()`, `weak()`) is held in the low boxes and blocks a new letter until its record improves. No letter appears two rounds running. `know` and the history are saved in NVS (`tknow`, `thist`). Help on request (`r`, or a tap on the watch's Tutor page) clears what was sent and shows the hint; asked again, it plays the target. Own-pace mode (`a 1`, the Mode button) turns the idle timers off. Stream mode (`a 2`, the Mode button's third choice, added 2026-12-11; NVS `pace` = 2) shows one letter with the next one smaller on its right (`next()`); sending it clears it at once (shown small and green on the left, `cleared()`) with no check or pause, so the learner sets the speed. Anything else sent leaves the letter where it is, and two letters run together are an error like any other (user's decision, 2026-12-11: there is supposed to be a space between characters). Hints, help and the spaced repetition are the same as in the other modes; the group size isn't used; a new letter first shows as the next one and is played when its turn comes; single letters count towards a new letter in place of groups, with the same Pace setting. The web page's tutor is separate and unchanged.

## Toolchain
- **ESP-IDF** (5.3 or newer), C++. ESP-IDF was chosen over Arduino: **don't use Arduino.** Use the IDF drivers directly: `driver/ledc.h`, `driver/gpio.h`, NVS, `driver/usb_serial_jtag.h`, and NimBLE for BLE.
- To switch toolchains again (PlatformIO, Zephyr, Rust), ask first.

## Non-negotiable design rules
1. **Everything timing-critical stays on the ESP32:** keyer, sidetone, your sending decoded, and playback of the partner's text as Morse. Never route sidetone through the phone, because BLE and Android audio add too much delay.
2. **Only text and metadata cross BLE**, as JSON:
   - ESP32 → phone: `{"text":"UR RST 579","wpm":18,"conf":[...],"ratio":3.1}`
   - phone → ESP32: `{"text":"R R TNX FER RPT","wpm":18,"pitch":600}`
3. **The agent holds facts; models only produce wording.** Calls, names, RST etc. live in `qso_state_t`. Model or template output uses placeholders (`{URCALL} {URNAME} {MYCALL} {MYNAME} {MYQTH} {RST} {MYRIG} {MYANT} {WX}`), and the agent fills them in.
4. **The decoder reports per-character confidence.** Low-confidence fields get flagged `need_rpt` rather than stored as a guess, which is what drives "PSE AGN".
5. **Timing:** 1 dit = 1200 / WPM ms. Dah = 3 dits, gap between elements = 1 dit, between characters = 3, between words = 7. Debounce inputs about 5 ms. Support Iambic A and B.
   - Keyer rules (changed 2026-12-10, after checking them against morsecode.world/iambic.html): both modes remember a new touch of the other side made during an element or its gap. Iambic B also remembers the other side when it is simply still held during the element. Its switchpoint (`y <0-100>`, % of a dit, NVS `swpt`, the "B wait" row on the watch, default 0 = standard B) is how far into the element that starts to count. Most radios have plain A or B only, so the default stays standard.
6. On-device LLM is **out of scope for the C6** (no PSRAM). Templates and the agent are fine.

## Build order
1. Keyer + sidetone + decoder → text on the serial monitor (done; plus a tutor in Koch order; the page focuses on letter spacing, the most common beginner problem)
2. BLE text link to a minimal phone client (Web Bluetooth page in Chrome on Android) ← **current step** (started 2026-12-01: NimBLE NUS link carrying the same console lines as USB; `out.*` sends console output to USB + BLE, `ble.*` is the NimBLE side; the page's Bluetooth button. Still to do: test on the phone; the page is hosted at k0jin.com under Projects)
3. Agent + templates (the scripted QSO partner)
4. LLM wording on the phone or in the cloud
5. Internet QSOs through the phone (Vail repeater / peer-to-peer)

## Layout and commands
- ESP-IDF project: `firmware/` (`main/` holds the code; `sdkconfig.defaults` sets the target, 1 ms ticks and the USB console). Build and flash steps are in `README.md`.
- Tasks: the `keyer` task (every 1 ms, high priority) must never block. It sends decoder output to the `console` task through a queue. Settings and text to play flow the other way through length-1 queues. During playback a new paddle press stops the playback (break-in) and is keyed normally; a side already held when playback started counts only after it's let go. The tutor lives in the console task.
- Keep `keyer.*`, `decoder.*`, `morse.*` (shared table), `player.*` (text → Morse, Farnsworth), `tutor.*` (tutor), `selftest.*` (scripted paddle cases), `randkey.*` (random Iambic B sending) and `debounce.h` free of ESP-IDF calls. Run `./test/run.sh` (desktop g++ tests) after changing them.
- The board is plugged into the C6's **native USB** (303a:1001, `/dev/ttyACM0` in WSL via usbipd), so the console is USB-Serial/JTAG.
- Phase 2 testing: the desktop (Chrome on Windows) stands in for the Android phone. The same page should later work on Android.
- **Web page**: see `web/CLAUDE.md` (transports, settings, Practice tab, keying analysis). Console output in the firmware goes through `outf`/`outc`/`outs`/`outFlush` (never printf) so it reaches both USB and BLE.
- Self-test: paddle pins are input + open-drain output, so the self-test (`z`, Settings → Diagnostics) pulls them low itself and runs pin → debounce → keyer → decoder. Every case also runs in `test/desktop_test.cpp` (with ±1 ms wobble) and must give the same text. Released pins take 1–2 ms to rise on this board (internal pull-up + cable capacitance), so scripted chatter gaps are 2 ms.
- Random Iambic B test (added 2026-12-10): `z b <seconds> [seed]` on the board, `./test/run.sh [seconds]` on the desktop. `randkey.*` sends every character in shuffled order, keyed with the fewest paddle movements and each press and release drawn at random from the window the keyer's rules allow (less 6 ms at each end). A wrong character is therefore a real fault. It runs at the board's current speed and switchpoint, and the same seed gives the same presses on the board and the desktop.
- Two boards joined by a TRS cable check each other: the one running `z` or `z b` is the paddle for the other, which keys and decodes the same presses with its own clock (set it to the same speed, mode and switchpoint).

## Versions and deploys
- **Every deployed version is on GitHub and stays there** (AGPL: the hosted page links to the exact source it runs). Deploy only committed work. web-k0jin's `tools/sync-cw-trainer.sh` enforces this: it refuses a dirty tree, pushes `main`, and for any other branch pushes it plus a `deploy/<rev>` tag that keeps the commit reachable. Never delete `deploy/*` tags or force-push `main`.
- Release tags are `vMAJOR.MINOR.PATCH` (0.x for now), one tag for firmware and page together. Versions shown come from `git describe --tags --match 'v*'` (firmware: `firmware/CMakeLists.txt`; page: stamped by the sync script), so `deploy/*` tags never show.

## Conventions
- Keep keyer timing non-blocking: a state machine driven by `esp_timer_get_time()`, with no `vTaskDelay`, blocking queue sends or `printf` in the keyer path.
- Pins and tunables in one `config.h`.
- License: AGPL-3.0-or-later (`LICENSE`). Every new source file starts with the two-line SPDX header (`SPDX-License-Identifier: AGPL-3.0-or-later` and the copyright line) used in the existing files.
- Target client: Chrome on Android (Web Bluetooth). iOS browsers have no Web Bluetooth, so don't design around iOS.
