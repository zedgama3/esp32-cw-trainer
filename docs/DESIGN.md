# DIY ESP32 CW Trainer / QSO Simulator — Build Plan

**Status (2026-12-03):** Phases 1 and 2 (keyer, decoder, tutor, training page, BLE link; tested from a PC, phone next) work on an **ESP32-C6 Super Mini**; the pin map below was planned for a DevKitC-1, and `firmware/main/config.h` has the pins in use. Next is Phase 3, the scripted QSO partner. A second small board (probably a XIAO ESP32C6) is set aside for the portable Phase 2 build. Development is moving into a Claude Code project; `CLAUDE.md` there summarizes this doc.

## Goal
Build a small, battery-powered, wireless CW (Morse) device with adjustable pitch. You key on the ESP32 and hear your own sidetone from it. Your sending also goes to the phone over BLE. The phone produces the other half of the QSO, either simulated or a real station over the internet, and the ESP32 plays that half back as audio.

Stretch goals:
- An LLM QSO partner that gets confused by poor sending and asks for repeats ("PSE AGN", "QRS").
- A fully self-contained version that runs the agent and a tiny model on the ESP32, with no phone (see **Agent memory / hybrid architecture**). This needs an ESP32 with PSRAM (S3/P4), not the C6.

## Prior art (build on these, don't reinvent them)
- **Morserino-32** (OE1WKL): ESP32 trainer/keyer/decoder/LoRa transceiver. Firmware is open source on GitHub (oe1wkl/Morserino-32). Hardware design is "all rights reserved." QRP Labs sells the licensed M32 Pocket.
- **Vail Adapter** (Vail-CW/vail-adapter): an open-source dongle that turns a key into a USB HID keyboard (L-Ctrl/R-Ctrl) or USB MIDI device. The keyer and sidetone run on the adapter so latency stays low. Uses a SAMD21 (XIAO or TRRS Trinkey). Works with VBand, the Vail repeater, Morse-It and Morse Invaders. **Reuse its MIDI spec** so existing apps work with this device.
- **HAMCUBE Mini/Pro** (commercial reference): 2.8" screen, Koch lessons at 10–50 WPM, 8 memory slots, echo/follow-along/games. The Pro version also decodes CW from radio audio with DSP. About $60–160.

## Design decisions
1. **Everything that depends on timing runs on the ESP32:** paddle input, iambic keyer, sidetone, decoding your sending, and playback of the other station. BLE plus Android audio adds tens to hundreds of ms of delay, so a sidetone made on the phone would be unusable above about 15 WPM.
2. **Only text and metadata cross BLE.** The ESP32 turns received text into Morse locally. Both halves of the QSO play from one speaker at the same pitch.
3. **Where the LLM runs:**
   - A general-purpose LLM runs on the phone or in the cloud. CW is slow, so response time isn't a problem.
   - An ESP32 can only run a **tiny model trained only on QSOs**. That works only inside the hybrid agent architecture below, never as a general chatbot.
4. **"Confusion" comes from the decoder first.** The ESP32 reports a confidence score for each character and timing stats (dit/dah ratio, spacing, WPM). The QSO partner reacts to that data:
   - Garbled call → `PSE AGN UR CALL?`
   - Run-together words → `QRM? AGN`
   - Sending faster than your skill → `PSE QRS`
5. **Scripted partner first, model second.** A state machine covers a standard QSO: CQ → call exchange → RST/name/QTH → rig/WX → 73. A model is added later only to vary the wording. The state machine is the agent below; it's needed either way.

### Draft BLE message format
```json
// ESP32 → phone (after each word or at the end of a transmission)
{"text":"UR RST 579","wpm":18,"conf":[0.98,0.95,0.6,...],"ratio":3.1}
// phone → ESP32
{"text":"R R TNX FER RPT","wpm":18,"pitch":600}
```

## Agent memory / hybrid architecture
**Core rule: the model never invents facts; the agent holds them.** The model only produces wording and decides when to ask for something. Calls, names, RST and other facts come from the agent's state. The state uses a few KB of RAM, so it fits on an ESP32 next to a tiny model, or runs alone with templates (the scripted version).

### State (one struct per QSO)
```c
typedef struct { char val[16]; float conf; bool need_rpt; } slot_t;

typedef struct {
  // User (pulled from decoded sending)
  slot_t ur_call, ur_name, ur_qth, ur_rst_given, ur_rig;
  // Partner persona (randomly picked when the QSO starts, then fixed)
  char my_call[12], my_name[12], my_qth[24], my_rig[24], my_ant[24], my_wx[24];
  char rst_to_send[4];          // based on decode quality/WPM
  // Conversation
  enum { CQ, CALLED, EXCH, RAGCHEW, CLOSING, DONE } stage;
  bool my_turn;
  uint8_t asked_mask;           // which fields have been asked about
  float avg_conf, user_wpm;
} qso_state_t;
```

### Each turn
1. **Pull out facts** from your decoded text using patterns:
   - Callsign regex: `[A-Z0-9]{1,2}[0-9][A-Z]{1,4}`
   - Name: `NAME (IS|HR)?`, `OP`
   - Location: `QTH`
   - Report: `RST|UR` followed by `[1-5][1-9N][1-9N]`
   - Rig and antenna: `RIG`, `ANT`
2. **Check confidence.** If a detail decodes below threshold (e.g., conf < 0.7), set `need_rpt` instead of saving a guess.
3. **Give the model the state** as a short header line:
   `[MY=W5ABC UR=K0JIN UR_NAME=? STAGE=EXCH NEED=NAME CONF=0.62]`
4. **The model writes placeholders, not facts:**
   `R R {URCALL} DE {MYCALL} TNX FER CALL. PSE AGN UR NAME? {URCALL} DE {MYCALL} KN`
   The agent swaps in the real values, so the model can never misspell a call or name.
5. **Update the state.** Move the stage forward, clear answered `need_rpt` flags, and set `my_turn`.

Placeholders: `{URCALL} {URNAME} {MYCALL} {MYNAME} {MYQTH} {RST} {MYRIG} {MYANT} {WX}`

### Long-term memory (in flash)
- Store a small log in LittleFS/NVS: calls worked, name, date, average WPM, average confidence.
- Repeat contacts: `GUD TO CU AGN {URNAME}`.
- Adaptive pacing: if your accuracy dropped last session, the partner sends slower or with Farnsworth spacing.

### Self-contained model (optional, later)
- **Hardware (estimates, not measured):**
  - ESP32-S3 with 8 MB PSRAM: a model of roughly 1–5M parameters is practical.
  - ESP32-P4 with up to 32 MB PSRAM: perhaps 10–30M parameters.
  - The C6 has no PSRAM, so it's agent + templates only.
  - Speed is limited by PSRAM bandwidth, because every token reads all the weights.
- **Why it's feasible:**
  - CW at 20 WPM is under 2 characters per second, so 3–5 tokens/sec at character level stays ahead of playback.
  - The vocabulary is tiny: about 45 symbols plus the placeholder tokens.
  - QSOs are formulaic.
- **Training plan:**
  1. Generate tens of thousands of synthetic QSOs (from a big LLM or templates) **using the header + placeholder format above**. Include garbled exchanges and the right "PSE AGN" responses.
  2. Train a character-level nanoGPT on a PC.
  3. Quantize to int8 and run it with a llama2.c-style port on the ESP32.
- **How reliable each design would be:**
  - Templates only: very reliable, but repetitive.
  - **Hybrid (recommended):** the agent controls the structure and the facts; the model only words things differently.
  - Model only: drifts, repeats itself, invents callsigns. Not recommended.
- **Not achievable on an ESP32:** remembering long ragchews, real-world knowledge, answering arbitrary questions.
- **For real conversation without a phone:** a Raspberry Pi 5 running a 0.5–1B-parameter quantized model with llama.cpp. Bigger device, much more battery.

## Build order
1. ESP32 keyer + sidetone + decoder, with output to the serial monitor (done)
2. BLE text link to a minimal phone client (Chrome on Android supports Web Bluetooth, so a web page works for the first version) ← **current step** (works from a PC; Android test next)
3. Agent + templates (the scripted QSO partner). This can run on the phone or on the ESP32.
4. LLM wording: on the phone or cloud with a full LLM, and/or a tiny QSO-only model on an S3/P4
5. Internet QSOs (Vail repeater or peer-to-peer) with the phone as the relay

## Parts

### Phase 1: proof of concept
- [x] Key / paddle
- [x] 3.5mm stereo (TRS) jack breakout
- [x] **ESP32-C6-DevKitC-1**: single-core RISC-V 160 MHz, BLE 5, LEDC PWM. No PSRAM, no capacitive touch, no DAC. (The Arduino and Propeller on hand have no BLE, so they're not used.)
- [x] Passive piezo buzzer. Test with 3.3 V across it: a click means passive (good), a steady tone means active (fixed pitch, won't work).
- [ ] Breadboard + jumper wires, if not on hand

### Phase 2: portable device
- Small board on hand (probably a Seeed XIAO ESP32C6, which has LiPo charging built in). Confirm with the chip marking or esptool's chip ID. Use an XIAO ESP32-S3 Sense (8 MB PSRAM) instead if an on-device model is wanted.
- MAX98357A I2S amp + 8 Ω speaker (28–40 mm), **or** a PCM5102A I2S DAC + headphone jack
- EC11 rotary encoder with push button (WPM, pitch, volume)
- 3.7 V LiPo, 500–1000 mAh, JST-PH 2.0. **Check the plug polarity.**
- Slide power switch
- 2× 100 kΩ resistors for a battery-voltage divider into an ADC pin
- Optional: 0.96" SSD1306 OLED
- Perfboard, headers, wire, enclosure (3D print)

### Phase 3: keying a real rig (e.g., IC-7300MK2)
- PC817 optocoupler (or 2N7000 MOSFET) + resistor + a second 3.5mm jack. Keeps the ESP32's ground isolated from the radio's.

## Phase 1 wiring
**Update 2026-12-01:** the board actually plugged in is an **ESP32-C6 Super Mini** (C6FH4, 4 MB flash in the chip), not a DevKitC-1. GPIO10 isn't broken out on it, so the piezo moved to **GPIO18**. The tables below and in `CLAUDE.md` reflect that.

| Signal | GPIO | Notes |
|---|---|---|
| Jack tip (dit) | GPIO2 | INPUT_PULLUP, active LOW |
| Jack ring (dah) | GPIO3 | INPUT_PULLUP, active LOW |
| Jack sleeve | GND | |
| Piezo | GPIO18 | LEDC tone; other leg to GND |

- **Avoid:** GPIO 4, 5, 8, 9, 15 (strapping/boot), 12/13 (USB), 16/17 (UART0).
- Toolchain: **ESP-IDF** (decided 2026-12-01; Arduino dropped). Firmware is in `firmware/`.
- Expect volume to vary with pitch. A piezo resonates around 2–4 kHz, while CW is usually 500–800 Hz. The Phase 2 I2S speaker fixes this.
- Debounce the inputs (about 5 ms) and implement Iambic A/B. Timing: 1 dit = 1200 / WPM ms.
- First milestone: send with the paddle and see the decoded text in the serial monitor.

### Smoke test sketch (Arduino; historical, superseded by the ESP-IDF firmware)
```cpp
const int DIT = 2, DAH = 3, BUZ = 10;
int pitch = 600;

void setup() {
  pinMode(DIT, INPUT_PULLUP);
  pinMode(DAH, INPUT_PULLUP);
  ledcAttach(BUZ, pitch, 8);
  Serial.begin(115200);
}

void loop() {
  bool dit = !digitalRead(DIT), dah = !digitalRead(DAH);
  ledcWriteTone(BUZ, (dit || dah) ? pitch : 0);
  static bool last = false;
  if ((dit || dah) != last) {
    last = dit || dah;
    Serial.printf("%s %s\n", dit ? "DIT" : "", dah ? "DAH" : "");
  }
}
```
If dit and dah are reversed, swap GPIO2 and GPIO3 in `config.h`.

## Open questions
- ~~Arduino vs ESP-IDF vs PlatformIO~~ Decided: ESP-IDF
- Phone side: web page (Web Bluetooth) vs native Android app
- Where the agent runs first: phone (easier to iterate) vs ESP32 (self-contained)
- Which LLM: on-device Android model vs cloud API vs a tiny custom model on an S3/P4
- Optional: CW over LoRa/Meshtastic hardware (915 MHz is inside the 33 cm ham band)
