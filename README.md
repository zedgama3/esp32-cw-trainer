# CW Trainer / QSO Simulator (ESP32-C6)

A small Morse code (CW) trainer built on an ESP32-C6. Plug in an iambic paddle: the board runs the keyer,
sidetone and decoder itself, so timing stays exact, and a web page in Chrome (PC or Android) shows your
sending drawn to scale, scores your letter spacing and keying, and runs a tutor in Koch order.
The longer-term goal is a QSO partner on the phone that talks back in Morse.

**Try it:** [k0jin.com/projects/cw-trainer/app](https://k0jin.com/projects/cw-trainer/app/) (Chrome on Android or a PC; you need the board).
Project page: [k0jin.com/projects/cw-trainer](https://k0jin.com/projects/cw-trainer/).

![Practice tab: live timing strip with your dits, dahs and gaps, decoded text and session stats](docs/screenshot.png)

**Status:** keyer, sidetone, decoder, tutor and the training page work over USB and Bluetooth LE.
Next: the scripted QSO partner. See [`docs/DESIGN.md`](docs/DESIGN.md) for the plan; [`CLAUDE.md`](CLAUDE.md)
holds the project rules used when developing with Claude Code.

## Hardware
| Part | Notes |
|---|---|
| ESP32-C6 Super Mini (or another ESP32-C6 board) | Uses the chip's native USB (USB-Serial/JTAG) for power, flashing and the console |
| Iambic paddle on a 3.5 mm TRS jack | A straight key works too (tip and sleeve) |
| Passive buzzer module (3-pin) | Must be *passive*: it's driven with a PWM tone. An active buzzer only beeps at one pitch |

| Signal | GPIO | Wiring |
|---|---|---|
| Dit | 2 | Jack tip. Internal pull-up; closing the paddle pulls it to ground |
| Dah | 3 | Jack ring |
| Ground | GND | Jack sleeve, buzzer GND |
| Sidetone | 18 | Buzzer I/O (buzzer VCC to 3V3) |

Pins and tunables are in `firmware/main/config.h`. On the C6, avoid GPIO 4, 5, 8, 9 and 15 (boot straps and
on-board LEDs), 12/13 (USB) and 16/17 (UART0).

## Layout
| Path | What |
|---|---|
| `firmware/` | ESP-IDF project (`idf.py` runs here) |
| `firmware/main/main.cpp` | Tasks, GPIO, LEDC sidetone, NVS settings, console commands |
| `firmware/main/out.*`, `ble.*` | Console links: output goes to USB and Bluetooth at once; commands are read from both |
| `firmware/main/config.h` | Pins and tunables |
| `firmware/main/keyer.*`, `decoder.*`, `morse.*`, `player.*`, `tutor.*` | Plain C++ (no ESP-IDF calls), so they also build on a PC |
| `test/` | Desktop tests for the keyer, decoder, player and tutor: `./test/run.sh` |
| `web/` | Training page (live timing, gap histogram, tutor, history) + `serve.py` USB bridge. Protocol: `web/PROTOCOL.md` |
| `.github/workflows/ci.yml` | Runs the desktop tests and an ESP-IDF build on every push |

## One-time setup (Linux or WSL, Ubuntu-based)
```sh
sudo apt-get install -y git wget flex bison gperf python3 python3-pip python3-venv \
  cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0
mkdir -p ~/esp && cd ~/esp
git clone -b v6.1.1 --recursive https://github.com/espressif/esp-idf.git   # 5.3 or newer should work; tested on 6.1.1
cd esp-idf && ./install.sh esp32c6
```
Each new shell: `. ~/esp/esp-idf/export.sh`

On WSL, attach the board from an admin PowerShell: `usbipd list` shows its bus ID, then
`usbipd attach --wsl --busid <busid>` (the ID changes if you use a different USB port). On plain Linux the
board shows up as `/dev/ttyACM0` directly (you may need to be in the `dialout` group).

## Build, flash, monitor
```sh
cd firmware
idf.py set-target esp32c6        # first time only
idf.py build
idf.py -p /dev/ttyACM0 flash monitor     # exit: Ctrl+] (or Ctrl+T then X in Windows Terminal)
```

The same code builds for the Waveshare ESP32-S3-Touch-LCD-1.69 V2 (the "watch"). The pins follow the chip
(`main/config.h`). Give it its own build folder and config file so the two boards don't overwrite each other
(first time: `~/esp/esp-idf/install.sh esp32s3` for the compiler):
```sh
idf.py -B build-s3 -D SDKCONFIG=sdkconfig.s3 -D IDF_TARGET=esp32s3 build
idf.py -B build-s3 -D SDKCONFIG=sdkconfig.s3 -p /dev/ttyACM0 flash monitor
```

## Serial commands
`w 20` WPM · `f 8` Farnsworth (overall playback speed, 0 = off) · `k 12` Farnsworth expected in your sending, set apart from `f` (`k =` links them again; linked by default) · `p 600` pitch · `m a|b|s` Iambic A / Iambic B / straight · `y 0` Iambic B switchpoint (0–100, % of a dit into an element before a side still held counts; 0 = standard B) · `x` swap paddles · `j` toggle JSON · `t` buzzer test · `z` self-test (`z 0` stops) · `z b 60` random Iambic B test for 60 s (`z b 60 1234` repeats seed 1234) · `i 5` the watch: minutes without use before it turns itself off (`i 0` = never) · `?` settings.
End each with Enter. Settings are saved in NVS.

## Power on the watch
Hold the PWR button for 1.5 s to turn the watch off; press it to turn it on. Left unused (no keying, touch, playback or command) the screen goes dark after a minute, or half the sleep time if that's sooner, and the watch turns itself off after the sleep time: 5 minutes unless changed (`i <minutes>`, or Sleep in Settings; `i 0` or "off" = never). While the screen is dark, a paddle press, a touch or PWR lights it again; that press or touch does nothing else (no tone, nothing sent). Progress is saved before it turns off, and turning on is a fresh start at Home. On USB power the board can't turn off, so it stays on with the screen dark until it's used.

A battery symbol shows in the top right of every page, and Home shows the percentage beside it (red at 15% or under); `b` prints the voltage. The percentage is worked out from the voltage, so it's a rough guide, and it reads high while USB is charging the cell. The board can't tell the firmware whether it's charging: a USB symbol on Home only means a computer is connected.

## Tutor (serial and the watch screen)
`e` starts it, `q` quits, `r` clears what you've sent and shows the hint (`r` again plays the target), `n` skips. `a 1` is "at your own pace": nothing comes up on a timer when you send nothing (`a 0` goes back to timed hints). `a 2` is the stream: a line of letters that moves right to left on the watch. Send the one at the head and it disappears at once, as fast as you like; anything else sent (two letters run together included) leaves it where it is. The line's speed slowly settles to the rate you clear letters at; it never jumps. Get ahead of it and you wait for the next letter to arrive; stop and it waits at the left edge. Nothing is hinted or played on a timer in the stream; `r` or a tap still asks for help. The group size isn't used. `l <n>` sets the level (letters known, Koch order `KMRSUAPTLOWI.NJEF0Y,VG5/Q9ZH38B?427C1D6X`), `g <1-5>` the group size.
The tutor shows a target (letters) and you send it. On a check it lists the gaps between the letters: about 3 dits is right, and under 2.5 dits it notes that the gap is short.

Nothing is marked wrong. The tutor keeps listening, and the moment the last letters you sent are the group it shows a check and moves on, however many tries came before. If you send every letter of the group but with extras or out of order, you get a smaller check after a second of silence and the same group again. Help fades as you learn. A new letter is played on the buzzer the first time it comes up (characters at `w`, gaps stretched to `f`). After that, if you send nothing, the rhythm hint appears after a delay and the sound a few seconds later; the delay gets longer the better you know the letter. Once you have sent anything for a group it is not played unless you ask (`r`, or tap the watch's Tutor page twice); the rhythm appears by itself if you've sent three groups' worth of letters without a match. If by then one letter of the group hasn't been sent at all, the tutor drops to just that letter, then brings the group back. The tutor keeps a private record for each letter and uses it to choose what comes next (spaced repetition): a letter you get right first go comes back after a longer and longer gap, one you get wrong comes back after a round's break, and a letter you've got wrong 3 or more of the last 10 times keeps coming up often until that improves. No letter comes up two rounds running. When 9 of your last 10 groups are right first go with no help, and no letter is still at 3 wrong in 10, it adds the next letter. To stay longer on what you know, raise that count with `d <10-50>` (Pace in the watch's Settings: 9 in 10 of that many must be right), or use `d 0` ("hold") so letters are added only when you change `l` yourself. Your level and how well you know each letter are saved. On the watch, `h b|w|o` draws the hint as bars, as words, or never.

(The tutor in the web page is separate: it is still an echo tutor.)

After each word the monitor prints the BLE-format line, e.g.
`{"text":"CQ","wpm":20.0,"conf":[1.00,0.17],"ratio":3.00}`

## Web page
The page is plain HTML/JS in `web/` with no build step. It reaches the board three ways:
- **Bridge** (development): `python3 web/serve.py` in Linux/WSL with the board attached (Ctrl+C to stop),
  then open http://localhost:8000 in Chrome. It connects through the bridge automatically.
- **Web Serial**: the board plugged into the computer running Chrome.
- **Bluetooth**: Chrome on Android or a PC with Bluetooth (below).

Web Serial and Bluetooth need the page on `https://` (or `localhost`). Any static https host works: copy the
files in `web/` (except `serve.py`), in any folder. On a hosted copy the bridge button is hidden.

- **Practice:** a live timing strip (your dits, dahs and gaps drawn to scale, gaps labelled in dits) and a histogram of your letter gaps for the session.
  - **Clear** wipes the tab and starts a fresh session (the old one goes to History; the toast offers Undo and Don't save it). **Just send** shows what you send without scoring or saving any of it. Each card folds to a one-line summary (click its title); Your spacing, Your keying and the gap histogram start folded.
- **Tutor:** the echo tutor in the browser, with per-letter accuracy.
- **History:** sessions saved in the browser (localStorage), with charts of median gap, rushed gaps, tutor accuracy and level.
- **Settings → Calculators:** the Farnsworth (overall WPM) that matches the letter gaps you actually leave, speed → dit/gap timing in ms, dit length ↔ WPM, and how long a text takes to send.

**Stop the bridge before flashing**: only one program can have the port open.
The **Web Serial** button connects directly from Chrome instead. On WSL that needs the board attached to Windows (`usbipd detach --busid <busid>`), not WSL.

### Bluetooth
The board advertises as **CW Trainer** using the Nordic UART Service UUIDs, and carries the same lines as USB (see `web/PROTOCOL.md`). Tap **Bluetooth** on the page and pick it from Chrome's list. USB can stay plugged in for power; both links get the same output.
- Web Bluetooth only works on a secure page: `https://`, or `http://localhost`. On a PC, http://localhost:8000 from the bridge works as-is (the PC needs Bluetooth).
- On an Android phone, use a copy hosted on https. For testing a local copy, either:
  - forward the port over USB: enable USB debugging on the phone, open `chrome://inspect/#devices` on the PC, add port forwarding `8000 → localhost:8000`, then open http://localhost:8000 on the phone; or
  - in the phone's Chrome, open `chrome://flags/#unsafely-treat-insecure-origin-as-secure` and add the PC's address (e.g. `http://192.168.1.20:8000`).
- Any BLE terminal app (nRF Connect, Serial Bluetooth Terminal) can also connect and type commands.
- No pairing: anyone in range can connect while nobody else is. Only one connection at a time.

## License
Copyright (C) 2026 Jared Fowkes (K0JIN).
Licensed under the [GNU Affero General Public License v3.0 or later](LICENSE) (`AGPL-3.0-or-later`).

You may use, study, change and share this project. If you share a changed version (firmware in a device, the web
page, an app) or let people use a changed version over a network (a hosted page, a QSO relay or agent server), you
must make your changed source available to them under the same license.
