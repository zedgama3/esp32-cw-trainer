# Board ↔ page protocol (v1)

Line-based over any transport (USB serial through `serve.py`, Web Serial, or BLE).

**BLE:** Nordic UART Service. Service `6e400001-b5a3-f393-e0a9-e50e24dcca9e`; write commands to
RX `6e400002-…` (write or write without response, any piece size: the board joins pieces until `\r`/`\n`);
output arrives as notifications on TX `6e400003-…`, a byte stream split to fit the MTU (lines don't line up with
notifications). Advertised name `CW Trainer` (in the scan response; the service UUID is in the advert).
Output goes to USB and BLE at once; each link has its own command line buffer. Web mode (`o 1`) is one
setting for both.
The page sends `o 1` after connecting; the board then prints **one JSON object per line**
and stops echoing. `o 0` (or a reset) returns to human-readable output.

## Page → board (plain text commands, one per line, ending `\r`)
| Command | Meaning |
|---|---|
| `o 1` / `o 0` | web mode on / off (not saved) |
| `?` | report settings (`cfg`) |
| `w <5-40>` | keyer WPM, also the character speed of playback |
| `f <0-40>` | Farnsworth overall speed (0 = off): playback, and your sending while linked |
| `p <200-2000>` | sidetone pitch, Hz |
| `m a` / `m b` / `m s` | Iambic A / Iambic B / straight key |
| `y <0-100>` | Iambic B switchpoint: % of a dit into each element before a side that is still held counts (0 = standard B) |
| `x` | toggle paddle swap |
| `k <0-40>` / `k =` | Farnsworth for your sending, unlinked from `f` / link it back to `f` (saved) |
| `s <text>` | play text as Morse (`s` alone stops). A new paddle press while it plays stops it (break-in) and is keyed as normal sending. |
| `z` / `z 0` | run the self-test / stop it (about 40 s; the board drives its own paddle pins, so hands off) |
| `z b [seconds] [seed]` | run the random Iambic B test (default 60 s; `z 0` stops it): every character in shuffled order, keyed with random timing inside what the keyer's rules allow, at the current speed and switchpoint. The same seed repeats the same presses. |

## Board → page (`t` = type)
| `t` | Fields | When |
|---|---|---|
| `hello` | `fw`, `proto`, `ver` (firmware's git commit, from `git describe`; `-dirty` = built with uncommitted changes), `built` (build date and time) | after `o 1` |
| `cfg` | `wpm`, `farns`, `pitch`, `mode` (`A`/`B`/`S`), `sp` (Iambic B switchpoint, 0–100), `swap`, `fsend` (Farnsworth in effect for your sending; equals `farns` while linked), `flink` (0/1), `gk` (gap scale for your sending: 1, or the stretch when `fsend` is 1..`wpm`-1) | after `o 1`, `?`, or a setting change |
| `err` | `s` (message) | bad command or value |
| `k` | `d` (1 = tone on, 0 = off), `s` (`k` = you, `p` = playback), `ts` (ms since boot) | every sidetone edge |
| `c` | `p` (`d` = dit side, `h` = dah side, after swap), `d` (1 = closed), `ts`, `b` (chatter: raw changes the 5 ms debounce ignored on that side since its previous edge) | every debounced paddle contact edge |
| `ch` | `c` (text, e.g. `K`, `<KN>`, `*` unknown), `p` (pattern `-.-`), `conf` (0–1), `gap` (dits before this letter, -1 if none; in stretched dits, i.e. ms / (dit × `gk`), so 3 is always the target) | each letter you send, about 1.7 dits after it ends |
| `w` | `text`, `wpm`, `conf` (per byte), `ratio` | after a word gap (about 4.6 dits) — the planned BLE format |
| `pd` | `brk` (1 if a paddle press stopped it; absent otherwise) | playback finished or broken into |
| `rt` | `start`+`secs`, `seed`, `wpm`, `sp` · or per group `i`, `exp` (sent), `got`, `ok` · or `done`, `chars`, `groups`, `wrong`, `tight` (narrowest timing window used, ms), `tightc` (its character), `seed`, `abort` | random Iambic B test progress |
| `st` | `start`+`n` · or per case `i`, `id`, `title`, `mode`, `wpm`, `exp`, `got`, `ok` · or `done`, `pass`, `n`, `abort` | self-test progress |

The bridge adds `{"t":"bridge","port":...,"up":true|false}` when the serial port opens or closes.
Key and contact edges are always sent before the `ch`/`pd` event they led to. During the self-test, `c` and `k` edges are sent (the page can draw them) but `ch`/`w` are not.
