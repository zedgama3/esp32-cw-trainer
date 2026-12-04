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

**Don't use:** GPIO 4, 5, 8, 9, 15 (strapping/boot; 8 = RGB LED, 15 = LED), 12/13 (USB), 16/17 (UART0). Free for new parts: 14, 19–23.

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
6. On-device LLM is **out of scope for the C6** (no PSRAM). Templates and the agent are fine.

## Build order
1. Keyer + sidetone + decoder → text on the serial monitor (done; plus an echo tutor in Koch order; the page focuses on letter spacing, the most common beginner problem)
2. BLE text link to a minimal phone client (Web Bluetooth page in Chrome on Android) ← **current step** (started 2026-12-01: NimBLE NUS link carrying the same console lines as USB; `out.*` sends console output to USB + BLE, `ble.*` is the NimBLE side; the page's Bluetooth button. Still to do: test on the phone; the page is hosted at k0jin.com under Projects)
3. Agent + templates (the scripted QSO partner)
4. LLM wording on the phone or in the cloud
5. Internet QSOs through the phone (Vail repeater / peer-to-peer)

## Layout and commands
- ESP-IDF project: `firmware/` (`main/` holds the code; `sdkconfig.defaults` sets the target, 1 ms ticks and the USB console). Build and flash steps are in `README.md`.
- Tasks: the `keyer` task (every 1 ms, high priority) must never block. It sends decoder output to the `console` task through a queue. Settings and text to play flow the other way through length-1 queues. During playback a new paddle press stops the playback (break-in) and is keyed normally; a side already held when playback started counts only after it's let go. The tutor lives in the console task.
- Keep `keyer.*`, `decoder.*`, `morse.*` (shared table), `player.*` (text → Morse, Farnsworth), `tutor.*` (echo tutor), `selftest.*` (scripted paddle cases) and `debounce.h` free of ESP-IDF calls. Run `./test/run.sh` (desktop g++ tests) after changing them.
- The board is plugged into the C6's **native USB** (303a:1001, `/dev/ttyACM0` in WSL via usbipd), so the console is USB-Serial/JTAG.
- Phase 2 testing: the desktop (Chrome on Windows) stands in for the Android phone. The same page should later work on Android.
- **Web page**: see `web/CLAUDE.md` (transports, settings, Practice tab, keying analysis). Console output in the firmware goes through `outf`/`outc`/`outs`/`outFlush` (never printf) so it reaches both USB and BLE.
- Self-test: paddle pins are input + open-drain output, so the self-test (`z`, Settings → Diagnostics) pulls them low itself and runs pin → debounce → keyer → decoder. Every case also runs in `test/desktop_test.cpp` (with ±1 ms wobble) and must give the same text. Released pins take 1–2 ms to rise on this board (internal pull-up + cable capacitance), so scripted chatter gaps are 2 ms.

## Versions and deploys
- **Every deployed version is on GitHub and stays there** (AGPL: the hosted page links to the exact source it runs). Deploy only committed work. web-k0jin's `tools/sync-cw-trainer.sh` enforces this: it refuses a dirty tree, pushes `main`, and for any other branch pushes it plus a `deploy/<rev>` tag that keeps the commit reachable. Never delete `deploy/*` tags or force-push `main`.
- Release tags are `vMAJOR.MINOR.PATCH` (0.x for now), one tag for firmware and page together. Versions shown come from `git describe --tags --match 'v*'` (firmware: `firmware/CMakeLists.txt`; page: stamped by the sync script), so `deploy/*` tags never show.

## Conventions
- Keep keyer timing non-blocking: a state machine driven by `esp_timer_get_time()`, with no `vTaskDelay`, blocking queue sends or `printf` in the keyer path.
- Pins and tunables in one `config.h`.
- License: AGPL-3.0-or-later (`LICENSE`). Every new source file starts with the two-line SPDX header (`SPDX-License-Identifier: AGPL-3.0-or-later` and the copyright line) used in the existing files.
- Target client: Chrome on Android (Web Bluetooth). iOS browsers have no Web Bluetooth, so don't design around iOS.
