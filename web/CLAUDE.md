# Web page (`web/`)

The training page: live timing strip, gap histogram, in-browser tutor, history in localStorage. Plain HTML/JS/CSS with no build step; any static https host can serve it (hosted copy at https://k0jin.com/projects/cw-trainer). Project-wide rules are in the root `CLAUDE.md`.

## Transports
- One interface in `app.js` for three transports: the bridge (`serve.py`: serial → SSE + POST, stdlib only), Web Serial, and Web Bluetooth (Nordic UART Service UUIDs, 20-byte queued writes, auto-reconnect). Web Serial and Bluetooth need https or localhost.
- The page auto-connects to the bridge only on localhost; hosted copies hide the bridge button.
- In web mode (`o 1`) the board is I/O only: it plays `s <text>` and reports key edges, paddle contacts and letters. Protocol: `PROTOCOL.md`.

## Settings
- Speed mode (saved in `cw.ui.v1`):
  - **Presets** (default): a menu of letters/overall WPM, editable, stored in `cw.presets.v1`. The board only receives `w`/`f`, and sending's Farnsworth is kept linked with `k =`.
  - **Manual**: number boxes. Only here can sending's Farnsworth be set apart with `k <n>`.
- Pitch, keyer and swap live in the Settings dialog and are saved on the board.
- **Keep the screen on while connected** (`awake`, Screen Wake Lock; `prefs.awake`, default on, saved in `cw.ui.v1`). Re-requested on `visibilitychange`, since the browser drops the lock when the page is hidden.
- **Rhythm** (`prefs.rh`, `bars` default / `words`, saved in `cw.ui.v1`): how the dits and dahs under each target letter (Aim for tiles, tutor target), in the feedback messages and on the tutor's letter grid are drawn, through `rhHTML()`. Bars come from `patHTML()`, drawn to time (dit and gap = `--u`, dah = 3 `--u`), with the words as tooltip and aria-label. Tooltips and the decoded-text titles always use the words (`rhythm()`).
- **Calculators** (`calc` in `app.js`): Farnsworth from a measured gap, timing from speed, dit ↔ WPM, time to send. `calc.gkOf` must stay the same formula as `farnsworthGapScale()` in `firmware/main/player.cpp`. Its "Use" buttons send `w`/`f` (or `k` when sending is split).
- **Diagnostics**: the versions (page: `<meta name="cw-version">`, `dev` in the repo and stamped with `git describe` by web-k0jin's `tools/sync-cw-trainer.sh`; firmware: `ver`/`built` from `hello`), the self-test, the raw contact lanes (`prefs.raw`) and a data log of every line in/out (in memory, downloadable as JSONL; `prefs.log`). Both prefs are saved in `cw.ui.v1`.

## Practice tab
- Top bar:
  - **Clear** (`practice.clear()`): snapshot, then a fresh session. The old session is saved to History after 10 s unless the toast's Undo or "Don't save it" is used.
  - **Just send** (`practice.counting = false`, not persisted): letters are drawn and decoded but skip analysis, session stats, drill and keying. Ignored while the tutor runs.
- **Aim for** (`drill`): a target letter or text, sent as often as you like. `drill.mode` (menu `#dMode`, saved in `cw.drill.v1`):
  - `step`, "One letter at a time" (default, for learners): waits for each letter (`pos`). A wrong letter is explained and you send that one again; spacing isn't judged and there's no timeout. The attempt ends at the last letter; it's right only with no misses. The next letter starts over, and `<HH>` restarts.
  - `flow`, "Keep it flowing" (for people who know the code): send it in one go. The attempt ends at the target's length, at a word gap (single-word targets) or after `max(2 s, 14 dits)` quiet, and spacing is judged. Corrections as on the air: the right letter straight after a wrong one replaces it, and `<HH>` erases back to the start of the word (the next letter's gap isn't judged). A wrong last letter waits `fixWait()` (`max(1.5 s, 10 dits)`) for a correction. A corrected attempt is shown as **Corrected**: it isn't a clean right in the stats, and the streak neither grows nor resets.
  - Attempt state is `drillAttempt()` (reset by `drill.reset()`, kept in Clear's snapshot).
- Cards with `data-fold` collapse to a one-line summary (`updateFolds()`). The folded set is saved as `fold` in `cw.ui.v1` (default: spacing, keying, gaps).

## "Your keying" card (iambic only)
- Uses the board's paddle contact events (`c`). For each letter it measures when the side that drove the last element was let go, relative to the keyer's cutoff (mark end + 1 dit). It also reports pauses inside letters and ignored touches, and suggests a slower or faster speed.
- Squeezes (both sides closed) are shown neutrally and never count against the speed advice: they're the normal way to send C, K, R… Only the drill, which knows the intended letter, blames a squeeze, and only when the letter came out with more dit/dah switches than intended.
- Keyer-mode aware. It finds elements sent from the keyer's memory: the other side was touched during an element but not held at the cutoff.
  - A press made and released during an element is a tap ahead, which both modes remember (changed 2026-12-10; Iambic A used to ignore it). It's only shown as the verdict.
  - A touch carried over from before the previous element (e.g. dit side still closed as the dah starts → R instead of A) only happens in Iambic B and gets a note.
  - The drill (`keyingWhy`) also names a same side let go too soon (S sent as I: the side opened before the cutoff where the next dit was due) and a remembered touch that added an element.
  - Text about what B counts goes through `bHeldRule()`, which words it for the current switchpoint.
  - Repeated ones get advice with a "Switch to Iambic A" button, and point to the Iambic B switchpoint (Settings → Keyer, command `y`, `sp` in `cfg`), which makes B ignore a release that late.

## Tutor tab
- Options live in Settings → Tutor (the tab's Options button opens it via `openSettings('tutor')`). Saved in `cw.tutor.v1` with level/group/stats; `TUTOR_OPTS`/`TUTOR_DEFAULTS` in `app.js`:
  - `smart` (default `on`): example and hint follow each letter's stage instead of the two settings below (their delays still apply). `TUTOR_STAGES`: new (example first, hint shown) → learning (example only if you haven't started, hint shown) → familiar (no example, hint after a delay) → known (no hint). A letter climbs after the `pace`'s counts of right in a row and drops one stage on a miss; stored as `stats[c].lv`/`run`/`t` (last sent; counted even with smart off). Old stats are given a starting stage from their record in `load()`. A group's example follows its least-known letter; hints are per letter (`showsHint`). Stages show on the letter grid; changes are noted in the feedback.
  - `example`: `play` (first, the default) / `delay` (only if you haven't sent anything after `exampleDelay` s, and not within 1.5 s of paddle activity) / `off`. Intro rounds of a new letter always play; Replay always plays.
  - `hints`: `show` / `delay` (after `hintDelay` s of your turn) / `hide` for the dit/dah rhythm. `hide` also drops rhythms from the intro and miss feedback. The two delays are independent.
  - `miss`: `drill` (default) drills each missed letter alone until it's right `streak` times in a row (default 3), then a missed group once more (it must be right to move on; a miss there drills again). `retry` is the old behaviour: one retry, then move on. Drill rounds (`tutor.fix`) don't count toward the 9-of-10 level-up; Skip ends the drill.
  - `missEx` (`try` default / `play`) and `missDelay` (default 5 s): after a miss (`afterMiss`, the missed round's letters) and through every drill round, `try` starts the round with your turn (`tryFirst`) and plays the example only if you haven't started after `missDelay` s (`armExample(sec)`), whatever the stage says. Misses are mostly keying, not forgetting. `off` examples stay off; intro rounds and Replay always play.
  - `pace` (`quick` / `normal` default / `slow` / `slower`, `TUTOR_PACES`): right in a row to leave new/learning/familiar (1-1-2, 3-3-5, 5-5-10, 8-8-15), and `fade` days away after which `fade()` (on Start) drops a letter one stage (none/14/3/1). Stages move once per letter per round; a right answer in a drill round or a correction doesn't climb, and a miss while drilling only resets the run.
  - `advance` (`auto` default / `prompt` / `manual`) and `ready` (`score` / `familiar` default / `known`): the next letter. Ready = 9 of the last 10 counted rounds right (`scoreMet`) and no current letter below that smart stage (`behind`, `TUTOR_READY_STAGE`), checked on a counted right answer. Auto adds it; prompt sets `readyAt = level` (saved; the "Add X" button `#tNext` beside the score stays until the level changes) and `addNext()` adds it; manual never does, you change Level. The score line (`scoreText`) says what's still missing.
  - `wait`: seconds after a right answer before the next one. After any answer the next round also waits until the paddle has been idle for 1 s, so it never starts (or plays its example) under your hand. A complete, right answer is judged as soon as its last letter arrives.
- Regular rounds pick letters with `pick()`, weighted by `weight(c)`: stage (new 6, learning 4, familiar 2, known 1) × up to 2 as a letter goes unseen (`seenAt`/`rounds`, this page load; full after 2 rounds per letter). One new letter among nine known comes up roughly a third of the time, near the old fixed 40%.
- Correcting yourself (`tutor.slip`): if the right target arrives at the end of what you sent (a wrong try, then the right one), or after `<HH>` (8+ dits, which clears what came before), it's judged at once as **Corrected**: no drill starts, but it isn't a clean right (no `ok` in stats, the smart run resets, no score dot, and a drill streak doesn't advance). A wrong answer is judged only after `max(1.5 s, 10 dits)` with no letters and no paddle activity, which leaves time to start the correction.
- A round: `present()` → `play()` (example) and/or `turn()` (your turn). Sending during the example breaks in: the board stops playback and sends `pd` with `brk`.

## Conventions
- The open tab is the URL hash (`#tutor`, `#history`; none for Practice), set with `history.replaceState` in `showTab()`, so a refresh keeps it without adding Back entries.
- Charts follow the dataviz skill palette (validated).
- The firmware's serial tutor still exists for use from a serial monitor; the page has its own tutor.
