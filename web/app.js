// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
'use strict';
// CW Trainer web page. Talks to the ESP32 through a transport (bridge or Web
// Serial; Bluetooth later) that delivers one JSON object per line. See PROTOCOL.md.

// ======================================================================
// Morse basics
// ======================================================================
const KOCH = 'KMRSUAPTLOWI.NJEF0Y,VG5/Q9ZH38B?427C1D6X';
const MORSE = {
  A: '.-', B: '-...', C: '-.-.', D: '-..', E: '.', F: '..-.', G: '--.', H: '....', I: '..', J: '.---',
  K: '-.-', L: '.-..', M: '--', N: '-.', O: '---', P: '.--.', Q: '--.-', R: '.-.', S: '...', T: '-',
  U: '..-', V: '...-', W: '.--', X: '-..-', Y: '-.--', Z: '--..',
  0: '-----', 1: '.----', 2: '..---', 3: '...--', 4: '....-', 5: '.....', 6: '-....', 7: '--...',
  8: '---..', 9: '----.', '.': '.-.-.-', ',': '--..--', '?': '..--..', '/': '-..-.',
};
// Gaps arrive in "stretched dits": with Farnsworth sending on, the board divides by the
// gap scale gk, so 3 is always the target letter gap and 7 the word gap. Only the merge
// point (an element-gap question, never stretched) moves: sqrt(3) real dits = sqrt(3)/gk.
let MERGE = Math.sqrt(3);       // stretched dits: below this two letters merge
const SHORT = 2.5;              // dits: below this a letter gap is "rushed"
const LONG = 3.5;               // dits: above this a letter gap is "long" (target band is SHORT..LONG)
const WORD = Math.sqrt(21);     // dits: above this it's a word gap

// Prosigns: letters run together with no letter gap. The board decodes these as "<AR>" etc.
const PROSIGNS = {
  '<AR>': ['.-.-.', 'end of message'], '<KN>': ['-.--.', 'over, only you reply'], '<SK>': ['...-.-', 'end of contact'],
  '<BT>': ['-...-', 'break, new paragraph (=)'], '<AS>': ['.-...', 'wait'], '<BK>': ['-...-.-', 'break, back to you'],
  '<HH>': ['........', 'error, ignore that (8+ dits)'],
};
// Common Q-codes and abbreviations for the reference panel (each is sent as ordinary letters)
const QCODES = [
  ['QTH', 'my location is'], ['QSL', 'received, I confirm'], ['QRS', 'please send slower'], ['QRQ', 'send faster'],
  ['QRZ', 'who is calling me?'], ['QRL', 'is this frequency in use?'], ['QSY', 'change frequency'], ['QRM', 'interference'],
  ['QRN', 'static, noise'], ['QSB', 'your signal is fading'], ['QRP', 'low power'], ['QRT', 'stopping, closing down'],
];
const ABBREVS = [
  ['CQ', 'calling anyone'], ['DE', 'from, this is'], ['73', 'best regards'], ['88', 'love and kisses'],
  ['5NN', '599 signal report, short form'], ['RST', 'signal report'], ['UR', 'your, you are'], ['TNX', 'thanks'],
  ['TU', 'thank you'], ['FB', 'fine business, great'], ['OM', 'old man, any male op'], ['YL', 'young lady, any female op'],
  ['PSE', 'please'], ['AGN', 'again'], ['R', 'roger, received'], ['ES', 'and'], ['FER', 'for'], ['HR', 'here'],
  ['WX', 'weather'], ['RIG', 'radio'], ['ANT', 'antenna'], ['GM', 'good morning'], ['GA', 'good afternoon'],
  ['GE', 'good evening'], ['CUL', 'see you later'], ['HW?', 'how do you copy?'],
];
const pat = (c) => MORSE[c] || (PROSIGNS[c] && PROSIGNS[c][0]) || '';
// Split text into letters, prosigns and single spaces
const tokens = (t) => (String(t).toUpperCase().match(/<[A-Z]{2}>|[^<>]/g) || []).filter((c) => c === ' ' || pat(c));

function rhythm(p) {
  return [...p].map((e, i) => (e === '-' ? 'dah' : i === p.length - 1 ? 'dit' : 'di')).join('-');
}
// The rhythm under target letters and in feedback (Practice and Tutor): bars drawn to time (prefs.rh 'bars') or words ('words').
function rhHTML(p) { return prefs.rh === 'words' ? rhythm(p) : patHTML(p, rhythm(p)); }
function gapZone(g) {
  if (g < MERGE) return 'crit';
  if (g < SHORT) return 'warn';
  if (g <= LONG) return 'good';
  if (g <= WORD) return 'long';
  return 'word';
}
// ---------- spacing gauges: a line centred on the ideal gap, needle shows where a gap landed ----------
// Linear in dits. Letter gap: centre 3. Word gap: centre 7. The centre is always the middle of the line.
const GAUGE_LETTER = { lo: 0.5, hi: 5.5, c: 3, perfect: [2.75, 3.25], ticks: [1, 2, 3, 4, 5], ends: ['← rushing', 'dragging →'],
  zones: [[0.5, MERGE, 'crit'], [MERGE, SHORT, 'warn'], [SHORT, LONG, 'good'], [LONG, WORD, 'warn'], [WORD, 5.5, 'crit']] };
const GAUGE_WORD = { lo: 3, hi: 11, c: 7, perfect: [6.5, 7.5], ticks: [4, 5, 6, 7, 8, 9, 10], ends: ['← too short', 'too long →'],
  zones: [[3, WORD, 'crit'], [WORD, 5.5, 'warn'], [5.5, 8.5, 'good'], [8.5, 11, 'warn']] };
const gposOf = (G, g) => (100 * (Math.min(G.hi, Math.max(G.lo, g)) - G.lo)) / (G.hi - G.lo);
function gapVerdict(g) {
  const d = g - 3, by = Math.abs(d).toFixed(1);
  if (Math.abs(d) <= 0.25) return { z: 'perfect', head: 'Perfect', tip: 'Right on 3 dits.' };
  if (g < MERGE) return { z: 'crit', head: 'Much too fast', tip: `Short by ${by} dits. The letters ran together; wait longer.` };
  if (g < SHORT) return { z: 'warn', head: 'Rushed', tip: `Short by ${by} dits. Wait a little longer before the next letter.` };
  if (g <= LONG) return { z: 'good', head: d < 0 ? 'Good, a touch fast' : 'Good, a touch slow', tip: `${by} dits ${d < 0 ? 'short' : 'long'}.` };
  if (g <= WORD) return { z: 'warn', head: 'Slow', tip: `Long by ${by} dits. Start the next letter sooner.` };
  return { z: 'crit', head: 'Much too slow', tip: `Long by ${by} dits. That sounds like a space between words.` };
}
function wordGapVerdict(g) {
  const d = g - 7, by = Math.abs(d).toFixed(1);
  if (Math.abs(d) <= 0.5) return { z: 'perfect', head: 'Perfect word space', tip: 'Right on 7 dits.' };
  if (g <= WORD) return { z: 'crit', head: 'No word space', tip: `Only ${g.toFixed(1)} dits, so the words ran together. A word space is about 7 dits.` };
  if (g < 5.5) return { z: 'warn', head: 'Short word space', tip: `Short by ${by} dits. Wait a bit longer between words.` };
  if (g <= 8.5) return { z: 'good', head: d < 0 ? 'Good word space, a touch short' : 'Good word space, a touch long', tip: `${by} dits ${d < 0 ? 'short' : 'long'}.` };
  return { z: 'warn', head: 'Long word space', tip: `Long by ${by} dits. It still reads fine; aim for about 7.` };
}
// gap = the needle (null = none yet); trail = earlier gaps drawn as faint ticks; G = which gauge
function gaugeHTML(gap, trail = [], mini = false, G = GAUGE_LETTER) {
  const pos = (g) => gposOf(G, g);
  const seg = (a, b, cls, r = '') => `<i class="gz ${cls}" style="left:${pos(a)}%;width:${pos(b) - pos(a)}%${r}"></i>`;
  const n = G.zones.length;
  const track = G.zones.map(([a, b, z], i) => seg(a, b, z, i === 0 ? ';border-radius:5px 0 0 5px' : i === n - 1 ? ';border-radius:0 5px 5px 0' : '')).join('')
    + seg(G.perfect[0], G.perfect[1], 'perfect');
  const ticks = trail.map((g, i) => `<i class="gt" style="left:${pos(g)}%;opacity:${(0.25 + 0.6 * (i + 1) / trail.length).toFixed(2)}"></i>`).join('');
  const off = gap !== null && (gap < G.lo || gap > G.hi) ? (gap < G.lo ? ' off-l' : ' off-r') : '';
  const needle = gap === null ? '' : `<span class="gn${off}" style="left:${pos(gap)}%"><b>${G.fmt ? G.fmt(gap) : gap.toFixed(1)}</b></span>`;
  const scale = mini ? '' : `<div class="g-scale">${G.ticks.map((v) => `<span style="left:${pos(v)}%"${v === G.c ? ' class="c"' : ''}>${G.tick ? G.tick(v) : v}</span>`).join('')}</div>
    <div class="g-ends"><span>${G.ends[0]}</span><span>${G.ends[1]}</span></div>`;
  return `<div class="gauge${mini ? ' mini' : ''}"><div class="g-track">${track}<i class="gc" style="left:${pos(G.c)}%"></i>${ticks}${needle}</div>${scale}</div>`;
}
function renderGauge() {
  const lg = letterGaps(session.data.gaps);
  const last = lg.length ? lg[lg.length - 1] : null;
  const trail = lg.slice(-16, -1);
  $('gauge').innerHTML = gaugeHTML(last, trail);
  if (last === null) { $('gaugeText').innerHTML = '<span class="sub">Send two letters or more to see your last gap.</span>'; return; }
  const v = gapVerdict(last);
  const avg = trail.length >= 3 ? [...trail, last].reduce((a, b) => a + b, 0) / (trail.length + 1) : null;
  const trend = avg === null ? '' : ` · last ${trail.length + 1} average <b>${avg.toFixed(1)}</b> (${avg < 3 ? 'fast' : 'slow'} by ${Math.abs(avg - 3).toFixed(1)})`;
  $('gaugeText').innerHTML = `<span class="status ${v.z === 'perfect' ? 'good' : v.z}"><i></i><b>${v.head}</b></span> ${v.tip}<span class="sub">${trend}</span>`;
}
// ======================================================================
// Keying analysis (iambic): how the hand drove the keyer, from the raw contacts.
// The keyer decides the next element 1 dit after each element ends (the
// "cutoff"): whatever side is held then gets sent. So for each letter we look at
// when the side that drove the last element was let go, relative to that cutoff.
// ======================================================================
// Release gauge: dits relative to the end of the letter's last tone.
// 0 = the tone ended, 1 = the cutoff. Before 0 the element was still sounding.
const GAUGE_KEY = { lo: -3.2, hi: 1.8, c: 1, perfect: [-1, -0.2], ticks: [-3, -1, 0, 1],
  tick: (v) => ({ '-3': 'dah starts', '-1': 'dit starts', 0: 'tone ends', 1: 'cutoff' }[v]),
  fmt: (v) => { const ms = Math.round((v - 1) * board.ditMs); return ms > 0 ? `+${ms} ms` : `${ms} ms`; },
  ends: ['← not before it starts', 'late →'],
  zones: [[-3.2, 0, 'good'], [0, 0.6, 'warn'], [0.6, 1, 'crit'], [1, 1.8, 'crit']] };

const elName = (t) => (t === 'h' ? 'dah' : 'dit');
// When Iambic B starts counting a side that is still held, in words: from the element's
// first moment (standard B), or from the switchpoint.
const bHeldRule = () => {
  const ms = Math.round(((board.cfg.sp || 0) * board.ditMs) / 100);
  return ms ? `if it is still closed more than ${ms} ms into an element (your switchpoint)` : 'if it is closed at any moment while an element sounds';
};

function analyzeLetter(L) {
  if (board.cfg.mode === 'S' || selftest.running) return null;
  const dit = board.ditMs, tol = 4;
  const els = tl.marks
    .filter((m) => m.src === 'k' && m.end !== null && m.start >= L.start - 1 && m.end <= L.end + 1)
    .map((m) => ({ start: m.start, end: m.end, t: m.end - m.start > 2 * dit ? 'h' : 'd' }));
  if (!els.length) return null;
  const w0 = L.start - 4 * dit, last = els[els.length - 1], cutoff = last.end + dit;
  const cs = tl.contacts.filter((c) => c.start <= cutoff && (c.end ?? Infinity) >= w0);  // later presses belong to the next letter
  const k = { x: null, xPrev: null, last: last.t, overlap: 0, hes: [], brush: [], chatter: 0, late: null, n: els.length,
    mem: [], memLast: null, mode: board.cfg.mode };

  // The contact that drove the last element: that side, closed at its start.
  const drv = cs.filter((c) => c.p === last.t && c.start <= last.start + tol && (c.end ?? Infinity) >= last.start - tol).pop();
  if (drv && drv.end !== null) {
    k.x = (drv.end - last.end) / dit;
    // If the previous element was the same side and this contact covered it too, how late
    // was the release against *that* cutoff? Used when the drill shows an extra element.
    const prev = els[els.length - 2];
    if (prev && prev.t === last.t && drv.start <= prev.start + tol) k.xPrev = (drv.end - prev.end) / dit;
  }

  // Keyer memory: an element of the other side that wasn't held at the previous cutoff.
  // Both modes remember a new touch of the other side while an element (or its gap) runs
  // and send it next. Iambic B also remembers a side that was simply still held (past its
  // switchpoint): "carried" below, which A never sends. The contacts are the debounced
  // states the keyer saw.
  const memTouch = new Set();
  {
    for (let j = 1; j < els.length; j++) {
      const prev = els[j - 1], e = els[j], cut = prev.end + dit;
      if (e.t === prev.t) continue;
      if (cs.some((c) => c.p === e.t && c.start <= cut + tol && (c.end ?? Infinity) >= cut - tol)) continue;  // held: normal
      const touch = cs.filter((c) => c.p === e.t && c.end !== null && c.end >= prev.start - tol && c.start <= cut).pop();
      if (!touch) continue;
      // carried: closed before the previous element began and let go during it (often an accident);
      // otherwise it was pressed during the previous element (the usual B squeeze technique)
      const m = { j, t: e.t, prev: prev.t, carried: touch.start < prev.start, into: Math.max(0, touch.end - prev.start) };
      k.mem.push(m);
      memTouch.add(touch);
      if (j === els.length - 1) k.memLast = m;
    }
  }

  // Hesitations: the keyer went idle inside the letter (gap > 1 dit), i.e. the next side
  // was pressed after the cutoff.
  for (let j = 1; j < els.length; j++) {
    const g = (els[j].start - els[j - 1].end) / dit;
    if (g > 1.25) k.hes.push({ j, ms: Math.round((g - 1) * dit) });
  }

  // Both sides closed at once, from the letter's first press to its cutoff.
  const ds = cs.filter((c) => c.p === 'd'), hs = cs.filter((c) => c.p === 'h');
  for (const a of ds) for (const b of hs) {
    const o = Math.min(a.end ?? cutoff, b.end ?? cutoff, cutoff) - Math.max(a.start, b.start, w0);
    if (o > 0) k.overlap += o;
  }

  // Touches that made no element (a touch of the other side is remembered, so it counts
  // only if nothing followed).
  for (const c of cs) {
    if (c.end === null || c.start < L.start - tol || memTouch.has(c)) continue;
    const hit = els.some((e) => e.t === c.p && e.start >= c.start - tol && e.start <= c.end + 4 * dit);
    if (!hit) k.brush.push({ p: c.p, ms: c.end - c.start });
  }
  k.chatter = cs.reduce((n, c) => n + (c.b || 0), 0);
  return k;
}

// One letter's verdict on the release gauge
function keyVerdict(k) {
  const dit = board.ditMs, el = elName(k.last);
  if (k.x === null && k.late === null && k.memLast) {
    const pv = elName(k.memLast.prev);
    if (k.memLast.carried) return { z: 'warn', head: 'Added by Iambic B', tip: `The last ${el} wasn't held at the cutoff; the keyer sent it from memory (see below).` };
    return { z: 'good', head: 'Tapped ahead', tip: `You tapped the ${el} side during the ${pv} and let go before the cutoff; the keyer remembered the touch and sent the ${el}.` };
  }
  if (k.late !== null) {
    const ms = Math.round(k.late * dit);
    return { z: 'crit', head: 'Held too long', tip: `Still held ${ms} ms after the cutoff, so the keyer added another ${el}. Let go while the last ${el} is still sounding.` };
  }
  const before = Math.round((1 - k.x) * dit);
  if (k.x > 0.6) return { z: 'crit', head: 'Close call', tip: `Let go only ${before} ms before the cutoff. A little later and the keyer adds another ${el}.` };
  if (k.x > 0) return { z: 'warn', head: 'A bit late', tip: `Let go after the ${el} ended (${before} ms before the cutoff). Aim to let go while it's still sounding.` };
  return { z: 'good', head: 'Clean release', tip: `Let go while the ${el} was still sounding, ${before} ms before the cutoff.` };
}

function keyNotes(k) {
  const n = [];
  if (k.hes.length) n.push(`Paused <b>${k.hes[0].ms} ms</b> inside the letter: the next side was pressed after the cutoff, so the keyer stopped. Press the next side while the current element is still sounding.`);
  if (k.overlap > 0.3 * board.ditMs) n.push(`Squeezed: both sides closed together for ${Math.round(k.overlap)} ms. That's normal iambic keying for letters that alternate (C, K, R, F…). `
    + (k.mode === 'B' ? `It only causes trouble if a side you've finished with is still down when you didn't mean to alternate: Iambic B sends the other side next ${bHeldRule()}.`
      : 'It only causes trouble if one side is still held at a cutoff you didn\'t mean to alternate on.'));
  // Only touches carried over from before the previous element are worth a note: a side pressed
  // and let go during an element is ordinary keying (the verdict covers the last one).
  for (const m of k.mem.filter((x) => x.carried)) {
    const el = elName(m.t), pv = elName(m.prev), which = m.j === k.n - 1 ? `The last ${el}` : `The ${el} in place ${m.j + 1}`;
    n.push(`<b>Iambic B memory:</b> ${which} wasn't held at the cutoff. It was sent because the ${el} side was still closed ${Math.round(m.into)} ms after the ${pv} began, and Iambic B sends the other side next ${bHeldRule()}. `
      + `If you didn't mean it, let go of the ${el} side as soon as its own element starts sounding, before the ${pv} begins.`);
  }
  if (k.brush.length) n.push(`A brief touch of the ${elName(k.brush[0].p)} side (${Math.round(k.brush[0].ms)} ms) didn't make an element`
    + '.');
  if (k.chatter) n.push(`The contacts chattered ${k.chatter}× (the board filtered it out).`);
  return n;
}

const keying = {
  recent: [],    // last letters' analyses at the current speed
  chatter: 0,
  wpm: null,
  mode: null,
  add(L) {
    if (!L.k) return;
    if (this.wpm !== board.cfg.wpm || this.mode !== board.cfg.mode) { this.recent = []; this.wpm = board.cfg.wpm; this.mode = board.cfg.mode; }
    this.recent.push(L.k);
    if (this.recent.length > 40) this.recent.shift();
    renderKeying();
  },
  // The drill knows what you meant: an extra trailing element means a late release.
  markLate(L) {
    if (!L.k || L.k.xPrev === null) return false;
    L.k.late = Math.max(0.01, L.k.xPrev - 1);
    renderKeying();
    return true;
  },
};

// Speed advice from the recent letters
function keyAdvice() {
  const R = keying.recent.filter((k) => k.x !== null || k.late !== null);
  const n = R.length;
  if (board.cfg.mode === 'S') return { z: 'none', text: 'Keying analysis is for the iambic modes. With a straight key the tone follows the key exactly, so the timing strip and gauges above tell the whole story.' };
  if (n < 12) return { z: 'none', text: `Send ${12 - n} more letter${12 - n === 1 ? '' : 's'} at this speed for a speed suggestion.` };
  const late = R.filter((k) => k.late !== null).length;
  const tight = R.filter((k) => k.late === null && k.x > 0).length;
  const close = R.filter((k) => k.late === null && k.x > 0.6).length;
  const hes = R.filter((k) => k.hes.length).length;
  const pct = (v) => Math.round((100 * v) / n);
  const dr = drill.res.slice(-10), drillOk = dr.length >= 5 ? dr.filter((r) => r.ok).length / dr.length : null;
  const why = [];
  if (late) why.push(`${late} held too long`);
  if (tight + late >= 0.35 * n) why.push(`${pct(tight + late)}% let go after the tone ended`);
  if (hes >= 0.25 * n) why.push(`${pct(hes)}% had a pause inside the letter`);
  // Squeezes (both sides closed) are left out: they're the normal way to send C, K, R…,
  // and without knowing the intended letter a squeeze can't be called a mistake.
  // A squeeze that caused a wrong letter shows up in the drill instead (keyingWhy).
  if (late >= 2 || tight + late >= 0.35 * n || hes >= 0.25 * n) {
    return { z: 'warn', dir: -1, text: `<b>Try a slower keyer speed.</b> In your last ${n} letters: ${why.join(', ')}. At a slower speed the keyer waits longer before each cutoff, so you have more time to let go and to press the next side. Come back up once releases land early.` };
  }
  if (n >= 25 && !late && tight <= 0.1 * n && close === 0 && hes <= 0.05 * n && (drillOk === null || drillOk >= 0.9)) {
    return { z: 'good', dir: 1, text: `<b>You're nailing it.</b> ${pct(n - tight)}% of your last ${n} letters were let go while the last element was still sounding, with no pauses. Try one step faster.` };
  }
  return { z: 'ok', text: `<b>Stay at this speed.</b> Last ${n} letters: ${pct(n - tight - late)}% clean releases${close ? `, ${close} close call${close > 1 ? 's' : ''}` : ''}${hes ? `, ${hes} with a pause` : ''}.` };
}

// Iambic B adding elements from touches that lasted only a moment into the next element
function memAdvice() {
  if (board.cfg.mode !== 'B') return null;
  const R = keying.recent.slice(-20);
  const hits = R.filter((k) => k.mem.some((m) => m.carried && m.into < 0.5 * board.ditMs)).length;
  if (hits < 2) return null;
  const taps = R.filter((k) => k.mem.some((m) => !m.carried)).length;
  return `<b>Iambic B is adding elements.</b> In ${hits} of your last ${R.length} letters, a side you were letting go stayed closed a few ms into the next element, and B remembered it and sent it (an R instead of an A, say). Let go of each side as soon as its own element starts sounding.`
    + ' Iambic A doesn\'t add them: it remembers a new touch of the other side, but never a side you were still letting go of.'
    + (taps ? ` Your quick taps ahead (${taps} of these letters) work the same on A.` : '')
    + ' Or stay on B and raise its switchpoint (Settings → Keyer), which makes B ignore a release that late.';
}

// The preset (or manual step) one notch slower or faster in letter speed
function speedStep(dir) {
  const c = board.cfg;
  if (presets.manual) {
    const w = Math.min(40, Math.max(5, c.wpm + 2 * dir));
    return w === c.wpm ? null : { label: `${w} WPM letters`, send: [`w ${w}`] };
  }
  const cands = presets.list.filter((p) => (dir < 0 ? p.w < c.wpm : p.w > c.wpm));
  if (!cands.length) return null;
  const best = cands.reduce((a, p) => {
    const d = Math.abs(p.w - c.wpm) * 100 + Math.abs(presets.norm(p.w, p.f) - presets.norm(c.wpm, c.farns));
    return !a || d < a.d ? { p, d } : a;
  }, null).p;
  return { label: presets.label(best), send: [`w ${best.w}`, `f ${presets.norm(best.w, best.f)}`] };
}

function updateFoldsSoon() {
  if (updateFoldsSoon.q) return;
  updateFoldsSoon.q = true;
  queueMicrotask(() => { updateFoldsSoon.q = false; if (session.data) updateFolds(); });
}

function renderKeying() {
  updateFoldsSoon();
  const R = keying.recent;
  const lastK = [...R].reverse().find((k) => k.x !== null || k.late !== null || k.memLast) || null;
  const xs = (k) => (k.late !== null ? 1 + k.late : k.x);
  const trail = R.filter((k) => k !== lastK && (k.x !== null || k.late !== null)).slice(-15).map(xs);
  $('kGauge').innerHTML = gaugeHTML(lastK && (lastK.x !== null || lastK.late !== null) ? xs(lastK) : null, trail, false, GAUGE_KEY);
  if (board.cfg.mode === 'S') $('kText').innerHTML = '';
  else if (!lastK) $('kText').innerHTML = '<span class="sub">Send a letter to see when you let go of the paddle.</span>';
  else {
    const v = keyVerdict(lastK), notes = keyNotes(lastK);
    $('kText').innerHTML = `<span class="status ${v.z}"><i></i><b>${v.head}</b></span> ${v.tip}`
      + (notes.length ? `<div class="k-notes">${notes.map((t) => `<div>${t}</div>`).join('')}</div>` : '');
  }
  const a = keyAdvice(), mem = memAdvice();
  const step = a.dir ? speedStep(a.dir) : null;
  $('kAdvice').className = `k-advice ${mem && a.z !== 'warn' ? 'warn' : a.z}`;
  $('kAdvice').innerHTML = `<div>${a.text}</div>`
    + (step ? `<button class="ghost small" id="kStep">${a.dir < 0 ? 'Slow down to' : 'Speed up to'} ${esc(step.label)}</button>` : '')
    + (mem ? `<div class="k-mem">${mem}</div><button class="ghost small" id="kModeA">Switch to Iambic A</button>` : '');
  const need = () => { if (!conn.up) { toast('Connect to the board first'); return false; } return true; };
  if (step) $('kStep').onclick = () => { if (need()) step.send.forEach((l) => conn.send(l)); };
  if (mem) $('kModeA').onclick = () => { if (need()) conn.send('m a'); };
}

// ======================================================================
// Data log (Settings → Diagnostics): every line to and from the board, with the
// page's clock, kept in memory until downloaded or cleared (lost on reload).
// ======================================================================
const datalog = {
  rows: [], bytes: 0, max: 200000,
  add(dir, line) {
    if (!prefs.log) return;
    if (this.rows.length >= this.max) { this.bytes -= this.rows.shift().line.length; }
    this.rows.push({ at: Date.now(), dir, line });
    this.bytes += line.length;
    if (this.rows.length % 25 === 1) this.status();
  },
  status() {
    const el = $('logStatus');
    if (!el) return;
    const n = this.rows.length;
    const kb = (this.bytes + 40 * n) / 1024;
    el.textContent = n ? `${n.toLocaleString()} lines · ${kb < 1 ? '' : 'about '}${kb < 1 ? 'under 1 KB' : kb < 1024 ? Math.round(kb) + ' KB' : (kb / 1024).toFixed(1) + ' MB'}${this.rows.length >= this.max ? ' (oldest dropped)' : ''}` : (prefs.log ? 'Recording; nothing yet.' : 'Not recording.');
    $('logDownload').disabled = $('logClear').disabled = !n;
  },
  download() {
    // JSON Lines: {"at": ISO time, "dir": "in"|"out", "msg": parsed board JSON} or "text" for plain lines
    const out = this.rows.map((r) => {
      let msg = null;
      if (r.line[0] === '{') try { msg = JSON.parse(r.line); } catch { /* keep as text */ }
      return JSON.stringify(msg ? { at: new Date(r.at).toISOString(), dir: r.dir, msg } : { at: new Date(r.at).toISOString(), dir: r.dir, text: r.line });
    }).join('\n') + '\n';
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([out], { type: 'application/x-ndjson' }));
    a.download = `cw-log-${new Date().toISOString().slice(0, 19).replace(/[:T]/g, '-')}.jsonl`;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 5000);
  },
};

function bindDiagnostics() {
  const showRaw = () => {
    $('setRaw').checked = prefs.raw;
    document.querySelectorAll('.raw-only').forEach((e) => (e.hidden = !prefs.raw));
    showExpSides();
  };
  const showExpSides = () => document.querySelectorAll('.exp-sides').forEach((e) => (e.hidden = !(prefs.raw && prefs.mirror)));
  $('setRaw').addEventListener('change', () => { prefs.raw = $('setRaw').checked; presets.saveUi(); showRaw(); });
  const showMirror = () => {
    $('setMirror').checked = prefs.mirror;
    document.querySelectorAll('.mirror-only').forEach((e) => (e.hidden = !prefs.mirror));
    showExpSides();
  };
  $('setMirror').addEventListener('change', () => { prefs.mirror = $('setMirror').checked; presets.saveUi(); showMirror(); });
  showMirror();
  $('setLog').checked = prefs.log;
  $('setLog').addEventListener('change', () => { prefs.log = $('setLog').checked; presets.saveUi(); datalog.status(); });
  $('logDownload').addEventListener('click', () => datalog.download());
  $('logClear').addEventListener('click', () => {
    if (!confirm('Delete the recorded log?')) return;
    datalog.rows = []; datalog.bytes = 0; datalog.status();
  });
  window.addEventListener('beforeunload', (e) => { if (prefs.log && datalog.rows.length) e.preventDefault(); });
  showRaw();
  datalog.status();
}

// ======================================================================
// Self-test (Settings → Diagnostics): the board drives its own paddle pins
// ======================================================================
const selftest = {
  running: false, n: 0, rows: [], done: null,
  on(m) {
    if (m.start) { this.running = true; this.n = m.n; this.rows = []; this.done = null; }
    else if (m.done) { this.running = false; this.done = m; }
    else this.rows.push(m);
    this.render();
  },
  render() {
    const btn = $('stRun');
    btn.textContent = this.running ? 'Stop' : this.done ? 'Run again' : 'Run self-test';
    const pass = this.rows.filter((r) => r.ok).length;
    let sum = '';
    if (this.running) sum = `<span class="sub">Running ${this.rows.length + 1} of ${this.n}… keep your hands off the paddle.</span>`;
    else if (this.done && this.done.abort) sum = `<span class="status warn"><i></i><b>Stopped</b></span> ${pass} of ${this.rows.length} passed before stopping.`;
    else if (this.done) sum = pass === this.done.n
      ? `<span class="status good"><i></i><b>All ${pass} passed.</b></span> The board turns paddle presses into letters exactly as designed, so if a letter comes out wrong, look at the contact lanes and the keying card: the difference is in the timing of the presses.`
      : `<span class="status crit"><i></i><b>${this.done.n - pass} failed.</b></span> Something between the pins and the decoder doesn't behave as tested. Were the paddles touched during the run? Try again hands-off; if it still fails, note which cases.`;
    $('stSummary').innerHTML = sum;
    $('stProg').style.width = this.n ? `${(100 * this.rows.length) / this.n}%` : '0';
    $('stProg').parentElement.hidden = !this.running && !this.rows.length;
    $('stRows').closest('table').hidden = !this.rows.length;
    $('stRows').innerHTML = this.rows.map((r) => `<tr>
      <td><span class="status ${r.ok ? 'good' : 'crit'}"><i></i>${r.ok ? 'Pass' : 'Fail'}</span></td>
      <td><b>${esc(r.id)}</b><div class="sub">${esc(r.title)}</div></td>
      <td class="mono">${esc(r.exp)}</td><td class="mono">${esc(r.got) || '–'}</td></tr>`).join('');
  },
};

function bindSelfTest() {
  $('stRun').addEventListener('click', () => {
    if (!conn.up) { toast('Connect to the board first'); return; }
    conn.send(selftest.running ? 'z 0' : 'z');
  });
  selftest.render();
}

const $ = (id) => document.getElementById(id);
const cssVar = (n) => getComputedStyle(document.documentElement).getPropertyValue(n).trim();
const median = (a) => {
  if (!a.length) return null;
  const s = [...a].sort((x, y) => x - y);
  const m = s.length >> 1;
  return s.length % 2 ? s[m] : (s[m - 1] + s[m]) / 2;
};
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

// acts: [{ label, fn }] buttons shown in the toast (it then stays up longer and takes clicks)
function toast(msg, acts = []) {
  const t = $('toast'), hide = () => t.classList.remove('show', 'acts');
  $('toastMsg').textContent = msg;
  const box = $('toastActs');
  box.replaceChildren(...acts.map((a) => {
    const b = document.createElement('button');
    b.className = 'small'; b.textContent = a.label;
    b.onclick = () => { hide(); a.fn(); };
    return b;
  }));
  t.classList.add('show');
  t.classList.toggle('acts', acts.length > 0);
  clearTimeout(toast.timer);
  toast.timer = setTimeout(hide, acts.length ? 10000 : 3500);
}

// ======================================================================
// Transports: connect(onLine, onStatus), send(line), close()
// ======================================================================
class BridgeTransport {
  constructor() { this.name = 'bridge'; }
  async connect(onLine, onStatus) {
    this.es = new EventSource('/events');
    this.es.onmessage = (e) => onLine(e.data);
    this.es.onerror = () => onStatus('wait', 'Bridge not reachable (is web/serve.py running?)');
  }
  send(line) {
    fetch('/send', { method: 'POST', body: line }).catch(() => toast('Bridge not reachable'));
  }
  close() { this.es && this.es.close(); }
}

class SerialTransport {
  constructor() { this.name = 'Web Serial'; }
  async connect(onLine, onStatus) {
    if (!('serial' in navigator)) throw new Error('This browser has no Web Serial (use Chrome or Edge)');
    this.port = await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x303a }] });
    await this.port.open({ baudRate: 115200 });
    this.writer = this.port.writable.getWriter();
    this.enc = new TextEncoder();
    onStatus('on', 'Connected (Web Serial)');
    this.send('o 1');
    this.send('?');
    this.readLoop(onLine, onStatus);
  }
  async readLoop(onLine, onStatus) {
    const dec = new TextDecoder();
    let buf = '';
    try {
      this.reader = this.port.readable.getReader();
      for (;;) {
        const { value, done } = await this.reader.read();
        if (done) break;
        buf += dec.decode(value, { stream: true });
        let i;
        while ((i = buf.indexOf('\n')) >= 0) {
          const line = buf.slice(0, i).trim();
          buf = buf.slice(i + 1);
          if (line) onLine(line);
        }
      }
    } catch (e) { /* unplugged */ }
    onStatus('off', 'Disconnected');
  }
  send(line) { this.writer && this.writer.write(this.enc.encode(line + '\r')); }
  async close() {
    try { this.send('o 0'); await this.reader?.cancel(); this.writer?.releaseLock(); await this.port?.close(); } catch (e) { /* ignore */ }
  }
}

// Web Bluetooth (Chrome on Android, Chrome/Edge on desktop). The board offers
// the Nordic UART Service: commands are written to RX, output arrives as TX
// notifications (a byte stream; lines are split here, like serial).
const NUS = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
const NUS_RX = '6e400002-b5a3-f393-e0a9-e50e24dcca9e';
const NUS_TX = '6e400003-b5a3-f393-e0a9-e50e24dcca9e';

class BleTransport {
  constructor() { this.name = 'Bluetooth'; this.q = Promise.resolve(); this.closing = false; }
  async connect(onLine, onStatus) {
    if (!navigator.bluetooth) {
      throw new Error(window.isSecureContext
        ? 'This browser has no Web Bluetooth (use Chrome)'
        : 'Bluetooth needs a secure page (https or localhost)');
    }
    this.onLine = onLine;
    this.onStatus = onStatus;
    // Service AND name: other gadgets use the Nordic UART Service too (e.g. Rheem EcoNet
    // modules), so the service alone lists them. The name (BLE_NAME in config.h) is in the
    // scan response, which Chrome reads when scanning.
    this.dev = await navigator.bluetooth.requestDevice({ filters: [{ services: [NUS], namePrefix: 'CW Trainer' }] });
    this.dev.addEventListener('gattserverdisconnected', () => this.dropped());
    await this.open();
  }
  async open() {
    this.onStatus('wait', 'Connecting to ' + (this.dev.name || 'the board') + '…');
    const server = await this.dev.gatt.connect();
    const svc = await server.getPrimaryService(NUS);
    this.rx = await svc.getCharacteristic(NUS_RX);
    const tx = await svc.getCharacteristic(NUS_TX);
    const dec = new TextDecoder();
    this.buf = '';
    // After a reconnect Chrome may hand back the same object: never listen twice.
    if (this.tx && this.onValue) this.tx.removeEventListener('characteristicvaluechanged', this.onValue);
    this.tx = tx;
    tx.addEventListener('characteristicvaluechanged', this.onValue = (e) => {
      this.buf += dec.decode(e.target.value, { stream: true });
      let i;
      while ((i = this.buf.indexOf('\n')) >= 0) {
        const line = this.buf.slice(0, i).trim();
        this.buf = this.buf.slice(i + 1);
        if (line) this.onLine(line);
      }
    });
    await tx.startNotifications();
    this.tries = 0;
    this.onStatus('on', 'Connected (Bluetooth)');
    this.send('o 1');
    this.send('?');
  }
  // Out of range, board reset, phone screen off: try to get it back a few times.
  async dropped() {
    if (this.closing) return;
    this.rx = null;
    this.tries = (this.tries || 0) + 1;
    if (this.tries > 5) { this.onStatus('off', 'Bluetooth lost (tap Bluetooth to reconnect)'); return; }
    this.onStatus('wait', 'Bluetooth lost, reconnecting…');
    await new Promise((r) => setTimeout(r, 1000 * this.tries));
    if (this.closing) return;
    try { await this.open(); } catch (e) { if (!this.dev.gatt.connected) this.dropped(); }
  }
  // GATT allows one operation at a time, so writes go through a queue. 20-byte
  // pieces fit even the smallest MTU; the board joins them back into lines.
  send(line) {
    const bytes = new TextEncoder().encode(line + '\r');
    for (let i = 0; i < bytes.length; i += 20) {
      const part = bytes.slice(i, i + 20);
      this.q = this.q.then(() => this.rx && this.rx.writeValueWithResponse(part)).catch(() => {});
    }
  }
  async close() {
    this.closing = true;
    try {
      if (this.rx) { this.send('o 0'); await this.q; }
      this.dev?.gatt.disconnect();
    } catch (e) { /* ignore */ }
  }
}

const conn = {
  t: null,
  up: false,
  send(line) {
    if (!this.t || !this.up) { toast('Not connected to the board'); return false; }
    datalog.add('out', line);
    this.t.send(line);
    return true;
  },
};

function setStatus(kind, text) {
  conn.up = kind === 'on';
  $('conn').className = 'pill ' + kind;
  $('connText').textContent = text;
  awake.sync();
  showVersion();
}

// Settings → Diagnostics → Version. The page's commit comes from <meta name="cw-version">
// (stamped when published; "dev" in a working copy); the board's from its hello.
function showVersion() {
  const v = document.querySelector('meta[name="cw-version"]')?.content || 'dev';
  $('verPage').textContent = v === 'dev' ? 'dev (local working copy)' : v;
  const h = board.hello;
  $('verFw').textContent = !h ? (conn.up ? 'waiting for the board…' : 'connect to the board to see it')
    : !h.ver ? 'not reported (firmware too old to say)'
      : `${h.ver}${h.built ? ` · built ${h.built.replace(/\s+/g, ' ')}` : ''} · protocol ${h.proto}${conn.up ? '' : ' (last connected)'}`;
}

// Keep the screen on while connected (Screen Wake Lock; Settings → General, prefs.awake).
// The browser drops the lock whenever the page is hidden, so it's requested again on return.
const awake = {
  lock: null, busy: false, again: false,
  want() { return prefs.awake && conn.up && document.visibilityState === 'visible'; },
  async sync() {
    if (!('wakeLock' in navigator)) return;
    if (this.busy) { this.again = true; return; }   // re-check once the current request settles
    this.busy = true;
    try {
      if (this.want() && !this.lock) {
        const l = await navigator.wakeLock.request('screen');
        l.addEventListener('release', () => { if (this.lock === l) this.lock = null; });
        this.lock = l;
      } else if (!this.want() && this.lock) {
        const l = this.lock;
        this.lock = null;
        await l.release();
      }
    } catch { /* refused (e.g. battery saver): carry on without it */ }
    this.busy = false;
    if (this.again) { this.again = false; this.sync(); }
  },
};
document.addEventListener('visibilitychange', () => awake.sync());

// Settings dialog, optionally on a given tab (general, tutor, presets, calc, diag).
function settingsTab(name) {
  const dlg = $('settingsDlg');
  dlg.querySelectorAll('[data-stab]').forEach((x) => x.classList.toggle('on', x.dataset.stab === name));
  dlg.querySelectorAll('.stab').forEach((x) => x.classList.toggle('on', x.id === `stab-${name}`));
}
function openSettings(tab) {
  renderPresetRows(); prefillCalc();
  if (tab) settingsTab(tab);
  $('settingsDlg').showModal();
}

async function connectWith(T) {
  if (conn.t) await conn.t.close();
  conn.t = new T();
  setStatus('wait', 'Connecting…');
  try {
    await conn.t.connect(onLine, setStatus);
  } catch (e) {
    setStatus('off', 'Not connected');
    if (e.name !== 'NotFoundError') toast(e.message);
  }
}

// ======================================================================
// Board state and incoming messages
// ======================================================================
const board = {
  cfg: { wpm: 20, farns: 8, pitch: 600, mode: 'B', swap: 0 },
  hello: null,   // the board's hello: fw, proto, ver (git commit), built
  get ditMs() { return 1200 / this.cfg.wpm; },
  get gk() { return this.cfg.gk > 0 ? this.cfg.gk : 1; },
  get unitMs() { return this.ditMs * this.gk; },   // one stretched dit, ms
};

// Timeline (board ms). Marks: {src:'k'|'p', start, end|null}. Letters: what you sent.
const tl = { marks: [], contacts: [], letters: [], inLetter: false, letterStart: 0, lastUp: 0, lastActivity: 0 };
const clock = { offset: null };  // local ms = board ms + offset

function syncClock(ts) {
  const d = performance.now() - ts;
  if (clock.offset === null || d - clock.offset > 1000) {  // first sample, or the board restarted
    if (clock.offset !== null) { tl.marks = []; tl.contacts = []; tl.letters = []; }
    clock.offset = d;
  } else if (d < clock.offset) {
    clock.offset = d;  // keep the lowest-latency sample
  }
}

function onLine(line) {
  datalog.add('in', line);
  if (line[0] !== '{') return;  // human-readable text from the board
  let m;
  try { m = JSON.parse(line); } catch { return; }
  switch (m.t) {
    case 'bridge':
      setStatus(m.up ? 'on' : 'wait', m.up ? 'Connected (bridge)' : `Bridge running, waiting for ${m.port}`);
      break;
    case 'hello':
      board.hello = m;
      setStatus('on', conn.t?.name === 'bridge' ? 'Connected (bridge)' : 'Connected (Web Serial)');
      break;
    case 'cfg':
      board.cfg = m;
      applyGapScale();
      showCfg();
      break;
    case 'err':
      toast(m.s);
      break;
    case 'k':
      onEdge(m);
      break;
    case 'c':
      onContact(m);
      break;
    case 'st':
      selftest.on(m);
      break;
    case 'ch':
      onChar(m);
      break;
    case 'w':
      onWord();
      break;
    case 'pd':
      tutor.onPlayDone();
      break;
  }
}

function onEdge(m) {
  syncClock(m.ts);
  tl.lastActivity = m.ts;
  if (m.d) {
    tl.marks.push({ src: m.s, start: m.ts, end: null });
    if (m.s === 'k' && !tl.inLetter) { tl.inLetter = true; tl.letterStart = m.ts; }
  } else {
    for (let i = tl.marks.length - 1; i >= 0; i--) {
      if (tl.marks[i].src === m.s && tl.marks[i].end === null) { tl.marks[i].end = m.ts; break; }
    }
    if (m.s === 'k') tl.lastUp = m.ts;
  }
  const cutoff = m.ts - 120000;
  while (tl.marks.length && tl.marks[0].start < cutoff) tl.marks.shift();
  while (tl.letters.length && tl.letters[0].start < cutoff) tl.letters.shift();
  while (tl.contacts.length && tl.contacts[0].start < cutoff) tl.contacts.shift();
}

// Paddle contacts, each side on its own (dit side 'd', dah side 'h', after swap).
// b = chatter the board's debounce swallowed since that side's previous edge.
function onContact(m) {
  syncClock(m.ts);
  tl.lastActivity = m.ts;
  const C = tl.contacts;
  if (m.b) {
    for (let i = C.length - 1; i >= 0; i--) if (C[i].p === m.p) { C[i].b += m.b; break; }
    keying.chatter += m.b;
  }
  if (m.d) C.push({ p: m.p, start: m.ts, end: null, b: 0 });
  else for (let i = C.length - 1; i >= 0; i--) if (C[i].p === m.p && C[i].end === null) { C[i].end = m.ts; break; }
}

function onChar(m) {
  const L = { c: m.c, p: m.p, conf: m.conf, gap: m.gap, start: tl.inLetter ? tl.letterStart : tl.lastUp, end: tl.lastUp };
  tl.inLetter = false;
  tl.letters.push(L);
  if (!practice.counting && tutor.st === 'off') {   // Just send: show it, score nothing
    L.nc = true;
    addDecoded(L);
    updateFolds();
    return;
  }
  L.k = analyzeLetter(L);
  session.addLetter(L);
  addDecoded(L);
  tutor.onChar(L);
  drill.onChar(L);
  markMistake(L);
  keying.add(L);
  updateFolds();
}

function onWord() {
  drill.onWord();
  const d = $('decoded');
  d.appendChild(document.createTextNode(' '));
}

// ======================================================================
// Settings bar
// ======================================================================
function applyGapScale() {
  MERGE = Math.sqrt(3) / board.gk;
  GAUGE_LETTER.zones[0][1] = GAUGE_LETTER.zones[1][0] = Math.max(GAUGE_LETTER.lo, MERGE);
  if (session.data) { drawHist(); renderGauge(); }
}

// Speed presets (letters WPM / overall WPM), kept in this browser. The board only ever
// gets w and f; the menu shows whichever preset matches the board. In Manual mode the bar
// shows number boxes instead, and only then can sending's Farnsworth be set apart.
const PSTORE = 'cw.presets.v1', USTORE = 'cw.ui.v1';
// Page preferences (Settings → Diagnostics), saved with the speed mode in cw.ui.v1
const prefs = { mirror: true, raw: true, log: false, fold: null, awake: true, rh: 'bars' };
const DEFAULT_PRESETS = [
  { name: 'Gentle start', w: 12, f: 5, d: 'Slow, roomy letters for your very first sessions. Move up once a few letters feel familiar.' },
  { name: 'First letters', w: 15, f: 6, d: 'Learning your first letters, with lots of thinking time between them.' },
  { name: 'Learning letters', w: 18, f: 8, d: 'Letters start to sound like single shapes. A good home while you add new ones.' },
  { name: 'Koch classic', w: 20, f: 10, d: 'The classic Koch-method setting: real-speed letters, generous gaps.' },
  { name: 'Picking up pace', w: 20, f: 13, d: 'Most letters right first try. The gaps start to tighten.' },
  { name: 'Slow QSO', w: 15, f: 15, d: 'No stretch at 15 WPM, where many slow-speed nets and first contacts run.' },
  { name: 'Almost standard', w: 20, f: 16, d: 'Short words and callsigns, with only a little extra space.' },
  { name: 'Standard 20', w: 20, f: 20, d: 'Real on-air spacing at 20 WPM.' },
  { name: 'Everyday 25', w: 25, f: 25, d: 'A relaxed everyday speed for many experienced operators.' },
];
const presets = {
  list: [],
  manual: false,   // speed mode: number boxes instead of the preset menu
  load() {
    try { this.list = JSON.parse(localStorage.getItem(PSTORE)); } catch { this.list = null; }
    if (!Array.isArray(this.list) || !this.list.length) this.list = structuredClone(DEFAULT_PRESETS);
    try {
      const u = JSON.parse(localStorage.getItem(USTORE)) || {};
      this.manual = !!(u.manual ?? u.custom);
      prefs.raw = u.raw ?? true;
      prefs.mirror = u.mirror ?? true;
      prefs.log = !!u.log;
      if (Array.isArray(u.fold)) prefs.fold = u.fold;
      prefs.awake = u.awake ?? true;
      prefs.rh = u.rh === 'words' ? 'words' : 'bars';
    } catch { /* ignore */ }
    if (!prefs.fold) prefs.fold = [...FOLD_DEFAULT];
  },
  save() { localStorage.setItem(PSTORE, JSON.stringify(this.list)); },
  saveUi() { localStorage.setItem(USTORE, JSON.stringify({ manual: this.manual, raw: prefs.raw, mirror: prefs.mirror, log: prefs.log, fold: prefs.fold, awake: prefs.awake, rh: prefs.rh })); },
  // 0 and anything >= letters both mean "no stretch"
  norm: (w, f) => (f > 0 && f < w ? f : 0),
  label(p) { return `${p.name}: ${p.w}${this.norm(p.w, p.f) ? '/' + p.f : ''} WPM`; },
  match(c) { return this.list.findIndex((p) => p.w === c.wpm && this.norm(p.w, p.f) === this.norm(c.wpm, c.farns)); },
};

function renderPresetMenu() {
  const c = board.cfg, sel = $('setPreset'), m = presets.match(c);
  const manual = presets.manual;
  sel.innerHTML = presets.list.map((p, i) => `<option value="${i}">${esc(presets.label(p))}</option>`).join('')
    + (m < 0 ? `<option value="none" disabled>Not a preset: ${c.wpm}${presets.norm(c.wpm, c.farns) ? '/' + c.farns : ''} WPM</option>` : '');
  sel.value = m < 0 ? 'none' : String(m);
  $('presetWrap').hidden = manual;
  $('customSpeed').hidden = !manual;
  $('presetDesc').textContent = manual ? '' : m < 0 ? 'Set outside the presets. Pick one to use it.' : presets.list[m].d;
  document.querySelectorAll('[name=speedMode]').forEach((r) => (r.checked = (r.value === 'manual') === manual));
  $('setSplit').disabled = !manual;
  $('splitLbl').classList.toggle('off', !manual);
  $('splitNote').textContent = manual
    ? 'Off (recommended): you\'re expected to send with the same stretched gaps you hear. On: a "My sending" box appears next to Speed, for example to hear at 20/10 but practise sending at standard spacing.'
    : 'Only in Manual speed mode. With presets, your sending always uses the preset\'s spacing.';
}

function showCfg() {
  const c = board.cfg;
  const set = (id, v) => { if (document.activeElement !== $(id)) $(id).value = v; };
  set('setWpm', c.wpm);
  set('setFarns', c.farns);
  set('setPitch', c.pitch);
  set('setMode', c.mode);
  set('setSp', c.sp ?? 0);
  $('setSp').disabled = c.mode !== 'B' || c.sp === undefined;   // older firmware has no switchpoint
  $('setSwap').checked = !!c.swap;
  const split = c.flink === 0;
  $('setSplit').checked = split && presets.manual;
  $('fsendWrap').hidden = !split || !presets.manual;
  if (split && !presets.manual && conn.up) conn.send('k =');  // presets: sending follows the preset
  set('setFsendW', c.fsend ?? c.farns);
  renderPresetMenu();
  if ($('kAdvice')) renderKeying();
  const u = board.unitMs, stretched = board.gk > 1.001;
  $('ditNote').textContent = `1 dit = ${Math.round(board.ditMs)} ms · your letter gap ${Math.round(3 * u)} ms · word gap ${Math.round(7 * u)} ms`
    + (stretched ? ` (Farnsworth: gaps shown in stretched dits, 1 = ${Math.round(u)} ms)` : '');
}

function renderPresetRows() {
  $('presetRows').innerHTML = presets.list.map((p, i) => `<div class="preset" data-i="${i}">
    <input data-k="name" value="${esc(p.name)}" maxlength="24" aria-label="Preset ${i + 1} name">
    <input data-k="w" type="number" min="5" max="40" value="${p.w}" aria-label="${esc(p.name)}: letters WPM">
    <input data-k="f" type="number" min="0" max="40" value="${p.f}" aria-label="${esc(p.name)}: overall WPM">
    <button class="ghost small" data-del aria-label="Delete ${esc(p.name)}" ${presets.list.length < 2 ? 'disabled' : ''}>✕</button>
    <textarea data-k="d" rows="2" maxlength="160" placeholder="Description (optional)" aria-label="${esc(p.name)}: description">${esc(p.d)}</textarea>
  </div>`).join('');
}

// ---------- Settings → Calculators ----------
// gkOf mirrors farnsworthGapScale() in firmware/main/player.cpp (ARRL Farnsworth): letter and
// word gaps are stretched by the same factor, so 3 and 7 stretched dits stay the targets.
const calc = {
  gkOf: (c, e) => (e > 0 && e < c ? (60 * c - 37.2 * e) / (22.8 * e) : 1),
  // the overall WPM that gives gap scale gk at letter speed c (inverse of gkOf)
  eFor: (c, gk) => (gk <= 1 ? c : (60 * c) / (22.8 * gk + 37.2)),
  ms: (v) => `${Math.round(v).toLocaleString()} ms`,
  sec(ms) {
    const s = ms / 1000;
    return s < 60 ? `${s.toFixed(1)} s` : `${Math.floor(s / 60)} min ${Math.round(s % 60)} s`;
  },
  num: (id) => { const v = parseFloat($(id).value); return Number.isFinite(v) ? v : null; },
  speed: (c, f) => `${c}${presets.norm(c, f) ? '/' + f : ''} WPM`,
  applyBtn: (c, f) => `<button class="small" data-apply="${c},${f}">Use ${calc.speed(c, f)}</button>`,
};

function prefillCalc() {
  const c = board.cfg;
  $('cfW').value = c.wpm;
  $('ctW').value = c.wpm; $('ctF').value = presets.norm(c.wpm, c.farns);
  $('clW').value = c.wpm; $('clF').value = presets.norm(c.wpm, c.farns);
  $('cdW').value = c.wpm; $('cdMs').value = Math.round(1200 / c.wpm);
  renderCalc();
}

function renderCalc() {
  // Farnsworth to match my gaps
  const unit = $('cfUnit').value, u = board.unitMs;
  $('cfUnitNote').textContent = unit === 'shown'
    ? `1 dit on Live timing is ${calc.ms(u)} at your current settings (${calc.speed(board.cfg.wpm, board.cfg.farns)}).`
    : unit === 'dit' ? 'Real dits at the letter speed above, with no stretch.' : '';
  const c = calc.num('cfW'), gv = calc.num('cfGap');
  let out = '';
  if (!c || c < 5 || c > 40) out = '<p class="sub">Letters must be 5–40 WPM.</p>';
  else if (gv === null || gv <= 0) out = '<p class="sub">Enter how long your gaps between letters are. The gap labels on Live timing show it, or the median gap tile on Practice.</p>';
  else {
    const dit = 1200 / c, g = unit === 'ms' ? gv : unit === 'shown' ? gv * u : gv * dit;
    const r = g / dit;   // real dits at letter speed
    if (r < SHORT) {
      out = `<p>That's <b>${r.toFixed(1)} dits</b>, short of the 3-dit (${calc.ms(3 * dit)}) letter gap even with no stretch, so Farnsworth can't help: it only makes gaps longer. Count a slow "one-two-three" after each letter.</p>`;
    } else if (r <= LONG) {
      out = `<p>That's <b>${r.toFixed(1)} dits</b>, already on target with no stretch.</p><div class="actions">${calc.applyBtn(c, 0)}</div>`;
    } else {
      const eLo = calc.eFor(c, r / SHORT), eHi = calc.eFor(c, Math.max(1, r / LONG));
      let f = Math.round(calc.eFor(c, r / 3));
      f = Math.min(c - 1, Math.max(1, f));
      const gk = calc.gkOf(c, f), seen = r / gk;
      const fLo = Math.max(1, Math.ceil(eLo)), fHi = Math.min(c - 1, Math.floor(eHi));
      const range = fLo < fHi ? ` Anything from ${fLo} to ${fHi} keeps that gap on target.` : '';
      const tooLong = seen > LONG ? ` Even the slowest setting can't stretch gaps that far; at ${calc.speed(c, f)} you'll measure ${seen.toFixed(1)} dits.` : '';
      out = `<p>That's <b>${r.toFixed(1)} dits</b> at ${c} WPM. Set Overall to <b>${f} WPM</b> (${calc.speed(c, f)}).${range}${tooLong}</p>
        <ul class="sub">
          <li>Expected letter gap becomes ${calc.ms(3 * dit * gk)} (3 stretched dits of ${calc.ms(dit * gk)}); yours will read about ${seen.toFixed(1)}.</li>
          <li>Word spaces stretch too: aim for ${calc.ms(7 * dit * gk)}. Under ${calc.ms(WORD * dit * gk)}, the words run together.</li>
          <li>${presets.manual && board.cfg.flink === 0 ? 'Your sending is set apart from playback, so this sets My sending; what you hear stays as it is.' : 'Playback uses the same spacing, so what you hear matches what you\'re asked to send.'}</li>
        </ul>
        <div class="actions">${calc.applyBtn(c, f)}</div>`;
    }
  }
  $('cfOut').innerHTML = out;

  // Speed to timing
  const tc = calc.num('ctW'), tf = calc.num('ctF') ?? 0;
  if (!tc || tc < 5 || tc > 40 || tf < 0 || tf > 40) $('ctOut').innerHTML = '<p class="sub">Letters 5–40 WPM, overall 0–40.</p>';
  else {
    const dit = 1200 / tc, gk = calc.gkOf(tc, tf);
    const rows = [['Dit', dit, 1], ['Dah', 3 * dit, 3], ['Gap inside a letter', dit, 1], ['Gap between letters', 3 * dit * gk, 3 * gk], ['Gap between words', 7 * dit * gk, 7 * gk]];
    $('ctOut').innerHTML = `<table class="calc-table"><tbody>${rows.map(([k, ms, d]) => `<tr><th>${k}</th><td>${calc.ms(ms)}</td><td class="sub">${+d.toFixed(2)} dit${d === 1 ? '' : 's'}</td></tr>`).join('')}</tbody></table>
      <p class="sub">${gk > 1.001 ? `Gaps between letters and words are stretched ×${gk.toFixed(2)}. On Live timing they're shown in stretched dits (1 = ${calc.ms(dit * gk)}), so 3 is still the target.` : 'No stretch: standard spacing.'}</p>
      <div class="actions">${calc.applyBtn(tc, tf)}</div>`;
  }

  // How long to send
  const lc = calc.num('clW'), lf = calc.num('clF') ?? 0;
  const words = $('clText').value.trim().split(/\s+/).map((w) => tokens(w).filter((t) => t !== ' ')).filter((w) => w.length);
  if (!lc || lc < 5 || lc > 40 || lf < 0 || lf > 40) $('clOut').innerHTML = '<p class="sub">Letters 5–40 WPM, overall 0–40.</p>';
  else if (!words.length) $('clOut').innerHTML = '<p class="sub">Type some text (letters, numbers, punctuation or prosigns like &lt;AR&gt;).</p>';
  else {
    const dit = 1200 / lc, gk = calc.gkOf(lc, lf);
    let units = 0, gaps = 0, n = 0;   // units: marks and gaps inside letters, in dits; gaps: stretched dits
    words.forEach((w, wi) => {
      if (wi) gaps += 7;
      w.forEach((t, i) => {
        const p = pat(t);
        if (i) gaps += 3;
        units += [...p].reduce((a, e) => a + (e === '-' ? 3 : 1), 0) + p.length - 1;
        n++;
      });
    });
    const ms = (units + gaps * gk) * dit;
    $('clOut').innerHTML = `<p>About <b>${calc.sec(ms)}</b> for ${n} character${n === 1 ? '' : 's'} at ${calc.speed(lc, lf)}${gk > 1.001 ? `, of which ${calc.sec(gaps * gk * dit)} is gaps between letters and words` : ''}.</p>`;
  }
}

function bindCalc() {
  ['cfW', 'cfGap', 'cfUnit', 'ctW', 'ctF', 'clText', 'clW', 'clF'].forEach((id) => $(id).addEventListener('input', renderCalc));
  $('cdMs').addEventListener('input', () => { const v = calc.num('cdMs'); if (v > 0) $('cdW').value = +(1200 / v).toFixed(1); });
  $('cdW').addEventListener('input', () => { const v = calc.num('cdW'); if (v > 0) $('cdMs').value = Math.round(1200 / v); });
  $('stab-calc').addEventListener('click', (e) => {
    const b = e.target.closest('[data-apply]'); if (!b) return;
    if (!conn.up) { toast('Connect to the board to change speed'); return; }
    const [c, f] = b.dataset.apply.split(',').map(Number);
    conn.send(`w ${c}`);
    // Manual mode with sending split: the calculator is about your sending, so set that side
    if (presets.manual && board.cfg.flink === 0) conn.send(`k ${presets.norm(c, f)}`);
    else conn.send(`f ${presets.norm(c, f)}`);
    toast(`Speed set to ${calc.speed(c, f)}`);
  });
}

function bindSettings() {
  presets.load();
  bindCalc();
  const num = (id, cmd, min, max) => $(id).addEventListener('change', () => {
    const v = Math.round(+$(id).value);
    if (Number.isFinite(v) && v >= min && v <= max) conn.send(`${cmd} ${v}`);
    else { toast(`Must be ${min}–${max}`); showCfg(); }
  });
  num('setWpm', 'w', 5, 40);
  num('setFarns', 'f', 0, 40);
  num('setFsendW', 'k', 0, 40);
  num('setPitch', 'p', 200, 2000);
  $('setPreset').addEventListener('change', () => {
    const v = $('setPreset').value;
    const p = presets.list[+v];
    if (!p) return;
    if (!conn.up) toast('Connect to the board to change speed');
    conn.send(`w ${p.w}`);
    conn.send(`f ${presets.norm(p.w, p.f)}`);
  });
  document.querySelectorAll('[name=speedMode]').forEach((r) => r.addEventListener('change', () => {
    presets.manual = r.value === 'manual';
    presets.saveUi();
    showCfg();   // re-renders, and re-links sending when switching to presets
  }));
  $('setSplit').addEventListener('change', () => conn.send($('setSplit').checked ? `k ${board.cfg.farns}` : 'k ='));
  $('setMode').addEventListener('change', () => conn.send(`m ${$('setMode').value.toLowerCase()}`));
  $('setSp').addEventListener('change', () => conn.send(`y ${Math.max(0, Math.min(100, Math.round(+$('setSp').value || 0)))}`));
  $('setAwake').checked = prefs.awake;
  if (!('wakeLock' in navigator)) { $('setAwake').disabled = true; $('awakeNote').textContent = 'This browser can\'t keep the screen on.'; }
  $('setAwake').addEventListener('change', () => { prefs.awake = $('setAwake').checked; presets.saveUi(); awake.sync(); });
  $('setRh').value = prefs.rh;
  $('setRh').addEventListener('change', () => {
    prefs.rh = $('setRh').value;
    presets.saveUi();
    if (renderTarget.last) renderTarget(...renderTarget.last);
    renderTutor();
  });
  $('setSwap').addEventListener('change', () => {
    if ($('setSwap').checked !== !!board.cfg.swap) conn.send('x');
  });

  // Settings dialog
  const dlg = $('settingsDlg');
  $('btnSettings').addEventListener('click', () => openSettings());
  dlg.addEventListener('click', (e) => { if (e.target === dlg || e.target.closest('[data-close]')) dlg.close(); });
  dlg.querySelector('.sd-tabs').addEventListener('click', (e) => {
    const b = e.target.closest('[data-stab]'); if (b) settingsTab(b.dataset.stab);
  });
  $('presetRows').addEventListener('change', (e) => {
    const inp = e.target.closest('[data-k]'); if (!inp) return;
    const p = presets.list[+inp.closest('.preset').dataset.i], k = inp.dataset.k;
    if (k === 'w' || k === 'f') {
      const v = Math.round(+inp.value), [lo, hi] = k === 'w' ? [5, 40] : [0, 40];
      if (!Number.isFinite(v) || v < lo || v > hi) { toast(`Must be ${lo}–${hi}`); inp.value = p[k]; return; }
      p[k] = v;
      if (p.f > p.w) { p.f = p.w; toast('Overall can\'t be faster than letters; set to match'); }
      renderPresetRows();
    } else {
      p[k] = inp.value.trim() || (k === 'name' ? 'Preset' : '');
    }
    presets.save(); renderPresetMenu();
  });
  $('presetRows').addEventListener('click', (e) => {
    const b = e.target.closest('[data-del]'); if (!b || presets.list.length < 2) return;
    presets.list.splice(+b.closest('.preset').dataset.i, 1);
    presets.save(); renderPresetRows(); renderPresetMenu();
  });
  $('btnAddPreset').addEventListener('click', () => {
    presets.list.push({ name: 'My preset', w: board.cfg.wpm, f: board.cfg.farns, d: '' });
    presets.save(); renderPresetRows(); renderPresetMenu();
    $('presetRows').lastElementChild.querySelector('input').select();
  });
  $('btnResetPresets').addEventListener('click', () => {
    if (!confirm('Replace your speed presets with the defaults?')) return;
    presets.list = structuredClone(DEFAULT_PRESETS);
    presets.save(); renderPresetRows(); renderPresetMenu();
  });
}

// ======================================================================
// Canvas helpers
// ======================================================================
function fitCanvas(cv) {
  const dpr = window.devicePixelRatio || 1;
  // The height attribute is the CSS height from the HTML. Setting cv.height below rewrites that
  // attribute, so remember the original once: re-reading it would multiply by dpr every frame.
  if (!cv.dataset.h) cv.dataset.h = cv.getAttribute('height');
  const w = cv.clientWidth, h = +cv.dataset.h;
  if (cv.width !== Math.round(w * dpr) || cv.height !== Math.round(h * dpr)) {
    cv.width = Math.round(w * dpr);
    cv.height = Math.round(h * dpr);
    cv.style.height = h + 'px';
  }
  const ctx = cv.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  return { ctx, w, h };
}

function roundRect(ctx, x, y, w, h, r) {
  r = Math.max(0, Math.min(r, w / 2, h / 2));
  ctx.beginPath();
  ctx.moveTo(x + r, y);
  ctx.arcTo(x + w, y, x + w, y + h, r);
  ctx.arcTo(x + w, y + h, x, y + h, r);
  ctx.arcTo(x, y + h, x, y, r);
  ctx.arcTo(x, y, x + w, y, r);
  ctx.closePath();
}

// Tooltip helper: positions `tip` near (x, y) inside its chartwrap.
function showTip(tip, html, x, y) {
  tip.innerHTML = html;
  tip.style.display = 'block';
  const wrap = tip.parentElement.getBoundingClientRect();
  const tw = tip.offsetWidth;
  let left = x + 14;
  if (left + tw > wrap.width) left = x - tw - 14;
  tip.style.left = Math.max(0, left) + 'px';
  tip.style.top = Math.max(0, y - 10) + 'px';
}

// ======================================================================
// Live timing strip
// ======================================================================
// Hover help on the strip: each mark drawn registers its box and what it means (stripHit). The
// smallest box under the pointer (the last one on a tie) gets a tooltip and a thin outline.
// Mouse: hover. Touch: tap to show, tap elsewhere to hide.
const strip = { hits: [], hover: null, tipHtml: '' };
function stripHit(x0, y0, x1, y1, html, pri = 1) {
  if (x1 - x0 < 6) { const c = (x0 + x1) / 2; x0 = c - 3; x1 = c + 3; }   // thin marks still get a target
  strip.hits.push({ x0, y0, x1, y1, html, size: (x1 - x0) * (y1 - y0) * pri });   // pri < 1: wins over marks it sits on
}
const ord = (n) => n + (n % 10 === 1 && n !== 11 ? 'st' : n % 10 === 2 && n !== 12 ? 'nd' : n % 10 === 3 && n !== 13 ? 'rd' : 'th');
const elWord = (e) => (e === '-' ? 'dah' : 'dit');
const dits = (ms) => `${Math.round(ms)} ms (${(ms / board.ditMs).toFixed(1)} dits)`;
// Where a letter sent and the letter wanted first differ, in words ('' if they don't).
function diffText(sent, want) {
  const ap = sent.p || '', ep = pat(want);
  let d = -1;
  for (let k = 0; k < Math.max(ap.length, ep.length); k++) if (ap[k] !== ep[k]) { d = k; break; }
  if (d < 0) return '';
  if (d >= ep.length) return `You sent an extra ${elWord(ap[d])} after ${esc(want)}'s last element.`;
  if (d >= ap.length) return `You stopped before ${esc(want)}'s ${ord(d + 1)} element, a ${elWord(ep[d])}.`;
  return `Element ${d + 1}: ${esc(want)} has a ${elWord(ep[d])} there; you sent a ${elWord(ap[d])}.`;
}
function letterOf(t) { return tl.letters.find((L) => t >= L.start - 1 && t <= L.end + 1); }
function bindStripHover() {
  const cv = $('strip');
  const at = (e) => { const r = cv.getBoundingClientRect(); strip.hover = { x: e.clientX - r.left, y: e.clientY - r.top }; drawStrip(); };
  cv.addEventListener('mousemove', at);
  cv.addEventListener('mouseleave', () => { strip.hover = null; drawStrip(); });
  cv.addEventListener('click', at);   // a tap on a phone
  document.addEventListener('click', (e) => { if (e.target !== cv && strip.hover) { strip.hover = null; drawStrip(); } });
}

function drawStrip() {
  const cv = $('strip');
  if (!cv.offsetParent) return;  // tab hidden
  const expSides = prefs.mirror && prefs.raw && board.cfg.mode !== 'S';   // expected paddle sides, under Expected
  cv.dataset.h = 200 + (prefs.mirror ? 36 : 0) + (expSides ? 30 : 0);   // the Expected lanes make it taller
  const { ctx, w, h } = fitCanvas(cv);
  const C = { ink: cssVar('--ink'), ink2: cssVar('--ink2'), grid: cssVar('--grid'), axis: cssVar('--axis'),
    you: cssVar('--series-you'), board: cssVar('--series-board'), good: cssVar('--good'), warn: cssVar('--warn'),
    crit: cssVar('--crit'), surface: cssVar('--surface'), bandCrit: cssVar('--band-crit') };
  C.youSoft = C.you + '26';   // the You colour at 15% for the Expected lane's fill (the CSS value is #rrggbb)
  ctx.clearRect(0, 0, w, h);
  strip.hits = [];

  const dit = board.ditMs;
  const left = 64, right = w - 10;
  const spanMs = Math.max(3000, 110 * dit);
  const boardNow = clock.offset === null ? 0 : performance.now() - clock.offset;
  const end = tl.lastActivity ? Math.min(boardNow, tl.lastActivity + 1500) : boardNow;
  const start = end - spanMs;
  const X = (t) => left + ((t - start) / spanMs) * (right - left);

  const laneBoard = { y: 18, h: 14 }, laneYou = { y: 104, h: 22 };
  const laneDit = { y: 46, h: 8 }, laneDah = { y: 60, h: 8 };   // raw paddle contacts
  const laneExp = { y: laneYou.y + laneYou.h + 4, h: 16 };       // what was expected, hanging under You like a mirror
  const laneExpDit = { y: laneExp.y + laneExp.h + 8, h: 8 }, laneExpDah = { y: laneExp.y + laneExp.h + 22, h: 8 };
  const gapY = (expSides ? laneExpDah.y + laneExpDah.h : prefs.mirror ? laneExp.y + laneExp.h : laneYou.y + laneYou.h) + 12;

  // Dit grid (one faint line per dit)
  ctx.strokeStyle = C.grid;
  ctx.globalAlpha = 0.7;
  ctx.lineWidth = 1;
  const first = Math.ceil(start / dit) * dit;
  for (let t = first; t <= end; t += dit) {
    const x = Math.round(X(t)) + 0.5;
    ctx.beginPath(); ctx.moveTo(x, 18); ctx.lineTo(x, h - 30); ctx.stroke();
  }
  ctx.globalAlpha = 1;

  // Lane labels and baselines
  ctx.font = '12px system-ui, sans-serif';
  ctx.fillStyle = C.ink2;
  ctx.textBaseline = 'middle';
  ctx.fillText('Board', 8, laneBoard.y + laneBoard.h / 2);
  ctx.fillText('You', 8, laneYou.y + laneYou.h / 2);
  if (prefs.mirror) {
    ctx.font = '11px system-ui, sans-serif';
    ctx.fillText('Expected', 8, laneExp.y + laneExp.h / 2);
    if (expSides) {
      ctx.fillText('Dit side', 8, laneExpDit.y + laneExpDit.h / 2);
      ctx.fillText('Dah side', 8, laneExpDah.y + laneExpDah.h / 2);
    }
    ctx.font = '12px system-ui, sans-serif';
  }
  if (prefs.raw) {
    ctx.font = '11px system-ui, sans-serif';
    ctx.fillText('Dit side', 8, laneDit.y + laneDit.h / 2);
    ctx.fillText('Dah side', 8, laneDah.y + laneDah.h / 2);
    ctx.font = '12px system-ui, sans-serif';
  }
  const label = (ln, html) => stripHit(0, ln.y - 3, left - 4, ln.y + ln.h + 3, html);
  label(laneBoard, '<b>Board</b>: what the board played (an example, Hear it). Each bar is a dit or dah, drawn to time.');
  label(laneYou, '<b>You</b>: what the keyer sent from your paddle. Each bar is a dit or dah, drawn to time; the letter decoded is above it, and the gap between letters (in dits) below. A dashed line after each letter is its cutoff.');
  if (prefs.raw) {
    const raw = (side) => `<b>${side} side</b>: when the ${side.toLowerCase()} side of your paddle was actually closed, before the keyer. Darker where both sides were closed at once (a squeeze). A red tick: the contact bounced as it closed.`;
    label(laneDit, raw('Dit')); label(laneDah, raw('Dah'));
  }
  if (prefs.mirror) {
    label(laneExp, '<b>Expected</b>: the letter wanted (the tutor\'s or Aim for\'s target, or the letter you sent when sending freely) at perfect timing, started where your letter started so the two line up. Red: the first element that differs. Green tick: where the letter should have started.');
    if (expSides) {
      const ex = (side) => `<b>Expected ${side.toLowerCase()} side</b>: when the ${side.toLowerCase()} side should be closed for the letter wanted (${board.cfg.mode === 'B' ? 'Iambic B' : 'Iambic A'}). Light: may be closed. Darker: must be. A red box: your paddle broke one of the keyer's rules there, and that made the mistake.`;
      label(laneExpDit, ex('Dit')); label(laneExpDah, ex('Dah'));
    }
  }
  ctx.strokeStyle = C.axis;
  for (const ln of [laneBoard, laneYou]) {
    ctx.beginPath(); ctx.moveTo(left, ln.y + ln.h + 0.5); ctx.lineTo(right, ln.y + ln.h + 0.5); ctx.stroke();
  }

  // Mistakes (a letter the tutor or Aim for expected to be different): a band behind the letter's elements
  ctx.fillStyle = C.bandCrit;
  for (const L of tl.letters) {
    if (L.want === undefined || L.end < start || L.start > end) continue;
    const x0 = Math.max(left, X(L.start) - 4), x1 = Math.min(right, X(L.end) + 4);
    if (x1 > x0) {
      roundRect(ctx, x0, laneYou.y - 4, x1 - x0, laneYou.h + 8, 6); ctx.fill(); ctx.strokeStyle = C.crit; ctx.lineWidth = 1.5; ctx.stroke(); ctx.lineWidth = 1;
      stripHit(x0, laneYou.y - 4, x1, laneYou.y + laneYou.h + 4, mistakeText(L));
    }
  }

  // Marks
  for (const m of tl.marks) {
    const e = m.end ?? boardNow;
    if (e < start || m.start > end) continue;
    const ln = m.src === 'p' ? laneBoard : laneYou;
    const x0 = Math.max(left, X(m.start)), x1 = Math.min(right, X(e));
    if (x1 <= x0) continue;
    ctx.fillStyle = m.src === 'p' ? C.board : C.you;
    {
      const len = e - m.start, el = len > 2 * dit ? 'Dah' : 'Dit';
      if (m.src === 'p') stripHit(x0, ln.y, x1, ln.y + ln.h, `<b>${el}</b> played by the board, ${dits(len)}.`);
      else {
        const L = letterOf(m.start);
        stripHit(x0, ln.y, x1, ln.y + ln.h, `<b>${el}</b> from your paddle, ${m.end === null ? 'sounding now' : dits(len)}${L ? `, part of ${esc(L.c)}` : ''}.`);
      }
    }
    roundRect(ctx, x0, ln.y, Math.max(2, x1 - x0), ln.h, 4);
    ctx.fill();
  }

  // Raw contacts: when each side of the paddle was actually closed. Where both were
  // closed at once (a squeeze) the bars are drawn solid: neutral, since squeezing is
  // normal iambic keying. Chatter shows as a small tick.
  const both = [];
  const shown = prefs.raw ? tl.contacts : [];
  for (const a of shown) if (a.p === 'd') for (const b of shown) if (b.p === 'h') {
    const s0 = Math.max(a.start, b.start), s1 = Math.min(a.end ?? boardNow, b.end ?? boardNow);
    if (s1 > s0) both.push([s0, s1]);
  }
  for (const c of shown) {
    const e = c.end ?? boardNow;
    if (e < start || c.start > end) continue;
    const ln = c.p === 'd' ? laneDit : laneDah;
    const x0 = Math.max(left, X(c.start)), x1 = Math.min(right, X(e));
    if (x1 <= x0) continue;
    ctx.fillStyle = C.ink2;
    ctx.globalAlpha = 0.55;
    roundRect(ctx, x0, ln.y, Math.max(2, x1 - x0), ln.h, 3);
    ctx.fill();
    ctx.globalAlpha = 1;
    const side = c.p === 'd' ? 'Dit' : 'Dah';
    stripHit(x0, ln.y - 2, x1, ln.y + ln.h + 2, `<b>${side} side closed</b>, ${c.end === null ? 'still closed' : dits(e - c.start)}. This is your paddle contact itself; the keyer turns it into elements.`);
    if (c.b) {
      ctx.fillStyle = C.crit; ctx.fillRect(x0 - 1, ln.y - 3, 2, ln.h + 6);
      stripHit(x0 - 3, ln.y - 4, x0 + 3, ln.y + ln.h + 4, `<b>Contact bounce</b>: the ${side.toLowerCase()} side's contact bounced ${c.b === 1 ? 'once' : `${c.b} times`} as it closed. The board filtered it out, so it didn't change what was sent. Frequent bounce can mean the contacts need cleaning or adjusting.`, 0.2);
    }
  }
  ctx.fillStyle = C.ink2;
  for (const [s0, s1] of both) {
    if (s1 < start || s0 > end) continue;
    const x0 = Math.max(left, X(s0)), x1 = Math.min(right, X(s1));
    for (const ln of [laneDit, laneDah]) {
      roundRect(ctx, x0, ln.y, Math.max(2, x1 - x0), ln.h, 3); ctx.fill();
      stripHit(x0, ln.y - 1, x1, ln.y + ln.h + 1, `<b>Squeeze</b>: both sides closed at once for ${dits(s1 - s0)}. Normal iambic keying for letters that alternate (C, K, R, F…): the keyer sends dit and dah in turn.`);
    }
  }

  // Letters you sent: label above, gap bracket below
  ctx.textAlign = 'center';
  for (let i = 0; i < tl.letters.length; i++) {
    const L = tl.letters[i];
    if (L.end < start || L.start > end) continue;
    const cx = (X(Math.max(L.start, start)) + X(Math.min(L.end, end))) / 2;
    ctx.font = '600 15px ui-monospace, Consolas, monospace';
    ctx.fillStyle = L.c === '*' || L.want !== undefined ? C.crit : C.ink;
    ctx.fillText(L.c, cx, laneYou.y - 13);
    if (L.want !== undefined) {   // what was wanted, small, over the letter
      ctx.font = '600 11px system-ui, sans-serif';
      ctx.fillText(L.want ? `for ${L.want}` : 'extra', cx, laneYou.y - 30);
    }
    if (L.conf < 0.7 && L.c !== '*') {
      ctx.fillStyle = C.warn;
      ctx.beginPath(); ctx.arc(cx + 10, laneYou.y - 19, 3, 0, 7); ctx.fill();
    }
    stripHit(cx - 12, laneYou.y - (L.want !== undefined ? 38 : 22), cx + 14, laneYou.y - 5, L.want !== undefined ? mistakeText(L) : letterText(L));
    // The cutoff after the letter's last element: release the paddle before this line
    if (L.k && L.end >= start && L.end + board.ditMs <= end) {
      const xc = Math.round(X(L.end + board.ditMs)) + 0.5;
      const bad = L.k.late !== null || L.k.x > 0.6;
      ctx.strokeStyle = bad ? C.crit : C.ink2;
      ctx.setLineDash([2, 2]);
      ctx.beginPath(); ctx.moveTo(xc, prefs.raw ? laneDit.y - 2 : laneYou.y - 26); ctx.lineTo(xc, laneYou.y + laneYou.h); ctx.stroke();
      ctx.setLineDash([]);
      const v = keyVerdict(L.k);
      stripHit(xc - 3, prefs.raw ? laneDit.y - 2 : laneYou.y - 26, xc + 3, laneYou.y + laneYou.h,
        `<b>Cutoff after ${esc(L.c)}</b>: 1 dit after the last tone ends, the keyer looks at the paddle to decide what comes next. Let go before it, or it sends another element.<br><b>${v.head}</b>: ${v.tip.replace(' (see below)', '')}`, 0.5);
    }

    if (prefs.mirror) drawExpected(ctx, C, L, tl.letters[i - 1], { X, left, right, laneYou, laneExp, boardNow, sides: expSides ? [laneExpDit, laneExpDah] : null });

    const P = tl.letters[i - 1];
    if (!P || L.gap < 0 || L.gap > 12) continue;
    const zone = gapZone(L.gap);
    if (zone === 'word') continue;
    const gx0 = X(P.end), gx1 = X(L.start);
    if (gx1 < left || gx0 > right) continue;
    const y = gapY;
    ctx.strokeStyle = zone === 'good' ? C.good : zone === 'crit' ? C.crit : C.warn;
    ctx.lineWidth = 3;
    ctx.lineCap = 'round';
    ctx.beginPath(); ctx.moveTo(gx0 + 2, y); ctx.lineTo(gx1 - 2, y); ctx.stroke();
    ctx.lineWidth = 1;
    ctx.font = '12px system-ui, sans-serif';
    ctx.fillStyle = C.ink;
    ctx.fillText(L.gap.toFixed(1), (gx0 + gx1) / 2, y + 14);
    const gv = gapVerdict(L.gap);
    stripHit(Math.max(left, gx0), y - 5, Math.min(right, gx1), y + 21, `<b>Gap ${L.gap.toFixed(1)} dits</b> between ${esc(P.c)} and ${esc(L.c)} (silence from one letter's last tone to the next one's first). Aim for 3.<br><b>${gv.head}</b>: ${gv.tip}`);
  }
  ctx.textAlign = 'left';

  // Scale
  ctx.fillStyle = C.ink2;
  ctx.font = '11.5px system-ui, sans-serif';
  const sx = left, sy = h - 12, sw = X(start + 10 * dit) - X(start);
  ctx.strokeStyle = C.ink2;
  ctx.beginPath(); ctx.moveTo(sx, sy - 4); ctx.lineTo(sx, sy); ctx.lineTo(sx + sw, sy); ctx.lineTo(sx + sw, sy - 4); ctx.stroke();
  ctx.fillText('10 dits', sx + sw + 8, sy - 2);
  ctx.textAlign = 'right';
  ctx.fillText('Gap numbers are in dits · each faint line is one dit', right, sy - 2);
  ctx.textAlign = 'left';

  // Hover help: the smallest box under the pointer, outlined, with its tooltip.
  const tip = $('stripTip'), hv = strip.hover;
  let best = null;
  if (hv) for (const b of strip.hits) {
    if (hv.x < b.x0 || hv.x > b.x1 || hv.y < b.y0 || hv.y > b.y1) continue;
    if (!best || b.size <= best.size) best = b;
  }
  if (!best) { tip.style.display = 'none'; strip.tipHtml = ''; return; }
  ctx.strokeStyle = C.ink; ctx.lineWidth = 1.5;
  roundRect(ctx, best.x0 - 2, best.y0 - 2, best.x1 - best.x0 + 4, best.y1 - best.y0 + 4, 4); ctx.stroke();
  ctx.lineWidth = 1;
  if (strip.tipHtml !== best.html || tip.style.display !== 'block') { strip.tipHtml = best.html; showTip(tip, best.html, hv.x, hv.y); }
}

// Hover text for a letter on the strip, and for one that was a mistake.
function letterText(L) {
  if (L.c === '*') return `<b>Not a letter</b>: ${rhythm(L.p || '')} isn't in the Morse table. Usually two letters ran together (a gap under about 2 dits) or an element was added or missed.`;
  let t = `<b>${esc(L.c)}</b> (${rhythm(L.p || pat(L.c))})` + (L.gap >= 0 ? `, ${L.gap.toFixed(1)} dits after the letter before` : '') + '.';
  if (L.conf < 0.7) t += ` <b>Low confidence</b> (${L.conf.toFixed(2)}): the orange dot. Its timing was unclear, so the decoder wasn't sure.`;
  return t;
}
function mistakeText(L) {
  const sent = L.c === '*' ? 'something that isn\'t a letter' : `${esc(L.c)} (${rhythm(L.p || '')})`;
  if (!L.want) return `<b>Mistake</b>: you sent ${sent}, one letter too many for the target.`;
  const d = diffText(L, L.want);
  return `<b>Mistake</b>: you sent ${sent}; ${esc(L.want)} (${rhythm(pat(L.want))}) was wanted.${d ? ' ' + d : ''} The Expected lanes below show where it went wrong.`;
}

// The Expected lane: the letter that was wanted (the tutor's or Aim for's target, or in free
// sending the letter you sent) at perfect timing, started where your letter started, so the
// inside of each letter lines up. Outlines hang under the You lane like a mirror. The first
// element that differs is red in both lanes. A green tick shows where the letter should have
// started: a 3-dit gap after the one before.
function drawExpected(ctx, C, L, P, g) {
  const { X, left, right, laneYou, laneExp, boardNow, sides } = g;
  const want = L.want !== undefined ? L.want : L.c;
  const ep = want && want !== '*' && want !== '<HH>' ? pat(want) : '';
  const dit = board.ditMs;
  if (ep) {
    const ap = L.p || '';
    let d = -1;
    for (let k = 0; k < Math.max(ap.length, ep.length); k++) if (ap[k] !== ep[k]) { d = k; break; }
    let t = L.start;
    [...ep].forEach((e, k) => {
      const t1 = t + (e === '-' ? 3 : 1) * dit;
      const x0 = Math.max(left, X(t)), x1 = Math.min(right, X(t1));
      t = t1 + dit;
      if (x1 <= x0) return;
      roundRect(ctx, x0 + 0.75, laneExp.y + 0.75, Math.max(2, x1 - x0 - 1.5), laneExp.h - 1.5, 4);
      ctx.fillStyle = k === d ? C.bandCrit : C.youSoft;
      ctx.fill();
      ctx.strokeStyle = k === d ? C.crit : C.you;
      ctx.lineWidth = 1.5;
      ctx.stroke();
      stripHit(x0, laneExp.y, x1, laneExp.y + laneExp.h, k === d
        ? `<b>Where it went wrong</b>: ${diffText(L, want)}`
        : `<b>Expected</b>: ${esc(want)}'s ${ord(k + 1)} element, a ${elWord(e)} (${Math.round((e === '-' ? 3 : 1) * dit)} ms), at perfect timing.`);
    });
    // The same element in what you sent: outlined in red.
    if (d >= 0 && d < ap.length) {
      const els = tl.marks.filter((m) => m.src === 'k' && m.start >= L.start - 1 && m.start <= L.end + 1);
      const m = els[d];
      if (m) {
        const x0 = Math.max(left, X(m.start)), x1 = Math.min(right, X(m.end ?? boardNow));
        if (x1 > x0) {
          roundRect(ctx, x0 - 2, laneYou.y - 2, x1 - x0 + 4, laneYou.h + 4, 5);
          ctx.strokeStyle = C.crit; ctx.lineWidth = 2; ctx.stroke();
          stripHit(x0, laneYou.y, x1, laneYou.y + laneYou.h, `<b>Where it went wrong</b>: this ${elWord(ap[d])} is your ${ord(d + 1)} element. ${diffText(L, want)}`);
        }
      }
    }
    ctx.lineWidth = 1;
    if (sides) drawExpectedSides(ctx, C, L, ep, d, g);
  }
  // Where it should have started (not after a word gap).
  if (P && L.gap >= 0 && gapZone(L.gap) !== 'word') {
    const x = Math.round(X(P.end + 3 * board.unitMs)) + 0.5;
    if (x >= left && x <= right) {
      ctx.strokeStyle = C.good; ctx.lineWidth = 2;
      ctx.beginPath(); ctx.moveTo(x, laneExp.y - 2); ctx.lineTo(x, laneExp.y + laneExp.h + 2); ctx.stroke();
      ctx.lineWidth = 1;
      const off = L.gap - 3;
      stripHit(x - 3, laneExp.y - 2, x + 3, laneExp.y + laneExp.h + 2, `<b>${esc(L.c)} should have started here</b>: 3 dits after ${esc(P.c)} ended. `
        + (Math.abs(off) < 0.25 ? 'It started right on time.' : `It started ${Math.abs(off).toFixed(1)} dits ${off < 0 ? 'early' : 'late'} (a ${L.gap.toFixed(1)}-dit gap).`), 0.5);
    }
  }
}

// The paddle, as the keyer needs it for pattern `pat` starting at t0 (the Iambic A / B rules of
// firmware/main/keyer.cpp, planned as firmware/main/randkey.cpp does: the fewest presses).
// Element i starts at s[i]; one dit after its tone ends, at c[i], the keyer picks the next one
// from the sides held then and the other side's remembered touch. With X the element's side and
// Y the other: next X = X held at c, Y clear; next Y = Y touched; nothing = X up at c, Y clear.
// Touched = newly pressed between s and c, or held at c (A) / at any moment from the switchpoint
// to c (B). Returns, per side (0 dit, 1 dah), each press's window: it may be closed from onLo to
// offHi and must be from onHi to offLo. Also the element times. null if no plan fits.
const MIN_PRESS = 12;   // ms: a touch shorter than this may not get past the board's debounce
function paddlePlan(pat, t0, mode, dit, sp) {
  const B = mode === 'B', n = pat.length, s = [], c = [];
  let t = t0;
  for (let i = 0; i < n; i++) { s.push(t); t += (pat[i] === '-' ? 3 : 1) * dit + dit; c.push(t); }
  const sides = [[], []];
  for (let side = 0; side < 2; side++) {
    const r = [], S = side ? 'dah' : 'dit';
    const elN = (i) => `the ${ord(i + 1)} element (${pat[i] === '-' ? 'a dah' : 'a dit'})`;
    for (let i = 0; i < n; i++) {
      const x = pat[i] === '-' ? 1 : 0, nx = i + 1 < n ? (pat[i + 1] === '-' ? 1 : 0) : -1;
      // Each need says why (shown on hover).
      if (side === x) {
        if (i === 0) r.push({ down: true, a: t0, b: t0 + MIN_PRESS, tap: Infinity, why: 'pressed first, to start the letter' });
        if (nx === x) r.push({ down: true, a: c[i], b: c[i], tap: Infinity, why: `still closed when ${elN(i)} ends (1 dit after its tone), so the keyer repeats the ${S}` });
        else if (nx < 0) r.push({ down: false, a: c[i], b: c[i], why: `let go before the last element ends (1 dit after its tone), or the keyer sends another ${S}` });
      } else if (nx === side) {   // touched: sent next
        r.push(B ? { down: true, a: c[i], b: s[i] + sp, tap: s[i], why: `touched during ${elN(i)}, so the keyer sends a ${S} next` }
          : { down: true, a: c[i], b: c[i], tap: s[i], why: `touched during ${elN(i)} or closed when it ends, so the keyer sends a ${S} next` });
      } else {                    // clear
        r.push(B ? { down: false, a: s[i] + sp, b: c[i], why: `open ${sp ? 'from the switchpoint of' : 'all through'} ${elN(i)} and not touched again before it ends, or Iambic B sends a ${S} after it` }
          : { down: false, a: c[i], b: c[i], why: `not touched during ${elN(i)} and open when it ends, or the keyer sends a ${S} after it` });
      }
    }
    const starts = (pat[0] === '-' ? 1 : 0) === side;
    let earliest = t0, j = 0;
    while (j < r.length) {
      if (!r[j].down) { earliest = Math.max(earliest, r[j].b); j++; continue; }
      let g = j;
      while (g + 1 < r.length && r[g + 1].down) g++;
      if (g + 1 >= r.length) return null;
      const onLo = starts && j === 0 ? t0 : earliest, onHi = starts && j === 0 ? t0 : r[j].a;
      if (onLo > onHi) return null;
      let offLo = onHi + MIN_PRESS;
      for (let q = j; q <= g; q++) offLo = Math.max(offLo, onHi >= r[q].tap ? onHi + MIN_PRESS : r[q].b);
      const offHi = r[g + 1].a;
      if (offLo > offHi) return null;
      sides[side].push({ onLo, onHi, offLo, offHi, why: r.slice(j, g + 1).map((q) => q.why), then: r[g + 1].why });
      j = g + 1;
    }
  }
  return { s, c, sides };
}

// Under the Expected lane: when each paddle side should be closed for the letter wanted (light:
// may be closed; darker: must be). Where your actual contacts broke a rule the keyer used before
// the first wrong element, that side's window is red: this is what made the mistake.
function drawExpectedSides(ctx, C, L, ep, d, g) {
  const { X, left, right, sides, boardNow } = g;
  const dit = board.ditMs, sp = Math.round(((board.cfg.sp || 0) * dit) / 100), B = board.cfg.mode === 'B';
  const plan = paddlePlan(ep, L.start, board.cfg.mode, dit, sp);
  if (!plan) return;
  const bar = (ln, t0, t1, fill, alpha) => {
    const x0 = Math.max(left, X(t0)), x1 = Math.min(right, X(t1));
    if (x1 <= x0) return;
    ctx.globalAlpha = alpha; ctx.fillStyle = fill;
    roundRect(ctx, x0, ln.y, Math.max(2, x1 - x0), ln.h, 3); ctx.fill();
    ctx.globalAlpha = 1;
  };
  const at = (t) => `${((t - L.start) / dit).toFixed(1)}`;   // dits from the letter's start
  for (let side = 0; side < 2; side++) {
    const S = side ? 'Dah' : 'Dit', ln = sides[side];
    for (const w of plan.sides[side]) {
      bar(ln, w.onLo, w.offHi, C.ink2, 0.2);
      bar(ln, w.onHi, w.offLo, C.ink2, 0.55);
      const head = `<b>${S} side, for ${esc(L.want || L.c)}</b> (times in dits from the letter's start)<br>`
        + `Close it: ${w.why.join('; and ')}.<br>Then ${w.then}.<br>`;
      stripHit(Math.max(left, X(w.onLo)), ln.y - 1, Math.min(right, X(w.offHi)), ln.y + ln.h + 1, head
        + `<b>Light</b>: it may be closed from ${at(w.onLo)} to ${at(w.offHi)}. Darker: it must be, ${at(w.onHi)} to ${at(w.offLo)}.`);
      if (X(w.offLo) - X(w.onHi) >= 2) stripHit(Math.max(left, X(w.onHi)), ln.y - 1, Math.min(right, X(w.offLo)), ln.y + ln.h + 1, head
        + `<b>Darker</b>: it must be closed from ${at(w.onHi)} to ${at(w.offLo)}, whatever else you do. The light part around it is where it may be closed: ${at(w.onLo)} to ${at(w.offHi)}.`);
    }
  }
  if (d < 0) return;
  // Check the decisions that led to the first wrong element against what your paddle did.
  const P = ['d', 'h'], cs = tl.contacts;
  const end = (k) => k.end ?? boardNow;
  const heldAt = (side, t) => cs.some((k) => k.p === P[side] && k.start <= t && end(k) >= t);
  const pressed = (side, t0, t1) => cs.some((k) => k.p === P[side] && k.start >= t0 && k.start <= t1);
  const heldIn = (side, t0, t1) => cs.some((k) => k.p === P[side] && k.start <= t1 && end(k) >= t0);
  const touched = (side, i) => pressed(side, plan.s[i], plan.c[i]) || (B ? heldIn(side, plan.s[i] + sp, plan.c[i]) : heldAt(side, plan.c[i]));
  const bad = (side, t0, t1, html) => {
    const ln = sides[side], x0 = Math.max(left, X(t0)), x1 = Math.min(right, X(t1));
    if (x1 <= x0) return;
    roundRect(ctx, x0 - 1, ln.y - 2, x1 - x0 + 2, ln.h + 4, 4);
    ctx.fillStyle = C.bandCrit; ctx.fill();
    ctx.strokeStyle = C.crit; ctx.lineWidth = 1.5; ctx.stroke(); ctx.lineWidth = 1;
    stripHit(x0 - 1, ln.y - 2, x1 + 1, ln.y + ln.h + 2, `<b>What went wrong</b> (${side ? 'dah' : 'dit'} side): ${html}`);
  };
  const W = esc(L.want || L.c), sw = (n) => (n ? 'dah' : 'dit');
  if (d === 0) {   // the first element was the wrong one: the other side was pressed first
    const x = ep[0] === '-' ? 1 : 0;
    bad(x, L.start - dit, L.start + dit, `${W} starts with a ${sw(x)}, but the ${sw(1 - x)} side was pressed first. Start with the ${sw(x)} side.`);
    return;
  }
  const elN = (i) => `the ${ord(i + 1)} element (a ${sw(ep[i] === '-' ? 1 : 0)})`;
  for (let i = 0; i < Math.min(d, ep.length); i++) {
    const x = ep[i] === '-' ? 1 : 0, y = 1 - x, nx = i + 1 < ep.length ? (ep[i + 1] === '-' ? 1 : 0) : -1;
    const ci = plan.c[i], from = B ? plan.s[i] + sp : plan.s[i];
    if (nx === y) {
      if (!touched(y, i)) bad(y, from, ci, `the ${sw(y)} side wasn't touched during ${elN(i)}${B ? '' : ' or closed when it ended'}, so the keyer didn't send a ${sw(y)} next. Tap the ${sw(y)} side while ${elN(i)} is sounding.`);
      continue;
    }
    if (nx === x && !heldAt(x, ci)) bad(x, ci - dit, ci, `the ${sw(x)} side was let go before ${elN(i)} ended (1 dit after its tone), so the ${sw(x)} wasn't repeated. Keep it closed until the next ${sw(x)} starts.`);
    if (nx < 0 && heldAt(x, ci)) bad(x, ci - dit, ci, `the ${sw(x)} side was still closed when the last element ended (1 dit after its tone), so the keyer sent another ${sw(x)}. Let go while the last ${sw(x)} is still sounding.`);
    if (touched(y, i)) {
      const p = pressed(y, plan.s[i], ci);
      bad(y, from, ci, `the ${sw(y)} side was ${p ? 'touched' : 'still closed'} during ${elN(i)}${!p && B && sp ? ' past the switchpoint' : ''}, so the keyer sent a ${sw(y)} next. `
        + (p ? `Don't touch the ${sw(y)} side until ${elN(i)} has ended.`
          : B ? `Let go of it ${sp ? `before the switchpoint of ${elN(i)}` : `before ${elN(i)} starts`}: Iambic B counts a side that is still held then.`
            : `Let go of it before ${elN(i)} ends.`));
    }
  }
}

function addDecoded(L) {
  const d = $('decoded');
  d.querySelector('.hint')?.remove();
  const s = document.createElement('span');
  s.textContent = L.c;
  if (L.c === '*') s.className = 'bad';
  else if (L.conf < 0.7) s.className = 'low';
  if (L.nc) s.classList.add('nc');
  s.title = `${L.c} (${rhythm(L.p)}) · confidence ${L.conf.toFixed(2)}` + (L.gap >= 0 ? ` · gap before ${L.gap.toFixed(1)} dits` : '');
  d.appendChild(s);
  L.el = s;
  while (d.childNodes.length > 300) d.removeChild(d.firstChild);
}
// A letter the tutor or Aim for expected to be something else (L.want; '' = one too many).
function wantText(L) { return L.want ? `wanted ${L.want}` : 'one too many'; }
function markMistake(L) {
  if (L.want === undefined || !L.el) return;
  L.el.classList.add('miss');
  L.el.title += ` · mistake: ${wantText(L)}`;
}

// ======================================================================
// Session (this visit) + history (localStorage)
// ======================================================================
const STORE = 'cw.sessions.v1';
const loadSessions = () => { try { return JSON.parse(localStorage.getItem(STORE)) || []; } catch { return []; } };

const session = {
  data: null,
  begin() {
    this.data = { id: Date.now(), start: Date.now(), end: Date.now(), letters: 0, merged: 0, gaps: [],
      tutor: { attempts: 0, right: 0, level: null }, drill: { attempts: 0, right: 0 } };
    this.dirty = false;
  },
  addLetter(L) {
    const d = this.data;
    d.letters++;
    d.end = Date.now();
    if (L.c === '*') d.merged++;
    if (L.gap >= 0 && L.gap <= 12 && d.gaps.length < 20000) d.gaps.push(Math.round(L.gap * 100) / 100);
    d.gk = Math.round(board.gk * 100) / 100;  // gaps are in stretched dits when gk > 1
    this.dirty = true;
    renderTiles();
    drawHist();
    renderGauge();
  },
  addDrill(ok) {
    const d = this.data.drill || (this.data.drill = { attempts: 0, right: 0 });
    d.attempts++;
    if (ok) d.right++;
    this.data.end = Date.now();
    this.dirty = true;
  },
  addTutor(ok, level) {
    const t = this.data.tutor;
    t.attempts++;
    if (ok) t.right++;
    t.level = level;
    this.data.end = Date.now();
    this.dirty = true;
  },
  save() {
    if (!this.dirty) return;
    saveSession(this.data);
    this.dirty = false;
  },
};
function saveSession(d) {
  if (!d.letters && !d.tutor.attempts) return;
  const all = loadSessions().filter((s) => s.id !== d.id);
  all.push(d);
  all.sort((a, b) => a.start - b.start);
  while (all.length > 500) all.shift();
  localStorage.setItem(STORE, JSON.stringify(all));
}

// ======================================================================
// Practice tab: Clear (with undo / don't save), Just send, foldable cards
// ======================================================================
const DECODED_HINT = '<span class="hint">Send something with the paddle…</span>';
const practice = {
  counting: true,   // off = "Just send": letters are shown but not scored or saved (not kept across reloads)
  pending: null,    // the session just cleared: saved to History after a few seconds unless undone/discarded
  clear() {
    this.commit();
    const snap = {
      data: session.data, dirty: session.dirty, marks: tl.marks, contacts: tl.contacts, letters: tl.letters,
      dec: $('decoded').innerHTML, recent: keying.recent, chatter: keying.chatter,
      drill: { ...Object.fromEntries(Object.keys(drillAttempt()).map((k) => [k, drill[k]])), res: drill.res, streak: drill.streak, msgHtml: drill.msgHtml, last: drill.last },
    };
    session.begin();
    tl.marks = []; tl.contacts = []; tl.letters = []; tl.inLetter = false;
    keying.recent = []; keying.chatter = 0;
    drill.reset(); Object.assign(drill, { res: [], streak: 0, msgHtml: '', last: null });
    $('decoded').innerHTML = DECODED_HINT;
    const has = snap.data.letters > 0 || snap.data.tutor.attempts > 0;
    if (has) this.pending = { snap, timer: setTimeout(() => this.commit(), 10000) };
    this.render();
    toast(has ? 'Cleared. That session goes to History.' : 'Cleared.',
      has ? [{ label: 'Undo', fn: () => this.undo() }, { label: 'Don\'t save it', fn: () => this.discard() }] : []);
  },
  commit() {
    if (!this.pending) return;
    clearTimeout(this.pending.timer);
    saveSession(this.pending.snap.data);
    this.pending = null;
  },
  discard() {
    if (!this.pending) return;
    clearTimeout(this.pending.timer);
    this.pending = null;
    toast('Left out of History.');
  },
  undo() {
    if (!this.pending) return;
    clearTimeout(this.pending.timer);
    const s = this.pending.snap;
    this.pending = null;
    session.data = s.data; session.dirty = true;
    Object.assign(tl, { marks: s.marks, contacts: s.contacts, letters: s.letters, inLetter: false });
    keying.recent = s.recent; keying.chatter = s.chatter;
    Object.assign(drill, s.drill);
    $('decoded').innerHTML = s.dec;
    this.render();
    toast('Restored.');
  },
  setCounting(on) {
    if (on === this.counting) return;
    this.counting = on;
    if (!on) drill.reset();   // drop a half-sent drill attempt
    const d = $('decoded');
    if (!d.querySelector('.hint')) {
      const m = document.createElement('span');
      m.className = 'mark';
      m.textContent = on ? 'counting again' : 'just sending';
      d.appendChild(m);
    }
    this.render();
  },
  render() {
    $('btnJust').setAttribute('aria-pressed', String(!this.counting));
    $('btnJust').textContent = this.counting ? 'Just send' : 'Just sending: on';
    $('tab-practice').classList.toggle('loose', !this.counting);
    $('pNote').innerHTML = this.counting ? ''
      : '<span class="status warn"><i></i><b>Not counting.</b></span> Send whatever you like: it shows below, but nothing is scored or saved.';
    renderTiles(); drawHist(); renderGauge(); renderKeying(); renderDrill(); updateFolds();
  },
};

// Foldable cards: a folded card shows a one-line summary in its header. Saved in cw.ui.v1.
const FOLD_DEFAULT = ['spacing', 'keying', 'gaps'];
function bindFolds() {
  document.querySelectorAll('[data-fold]').forEach((card) => {
    const h = card.querySelector('.card-h'), h2 = h.querySelector('h2');
    const b = document.createElement('button');
    b.className = 'fold-btn';
    b.innerHTML = `<i class="chev" aria-hidden="true"></i>${h2.innerHTML}`;
    h2.replaceChildren(b);
    const sum = document.createElement('span');
    sum.className = 'fold-sum';
    h2.after(sum);
    b.addEventListener('click', () => {
      const k = card.dataset.fold, f = new Set(prefs.fold);
      if (f.has(k)) f.delete(k); else f.add(k);
      prefs.fold = [...f];
      presets.saveUi();
      applyFolds();
    });
  });
  applyFolds();
}
function applyFolds() {
  document.querySelectorAll('[data-fold]').forEach((card) => {
    const folded = prefs.fold.includes(card.dataset.fold);
    card.classList.toggle('folded', folded);
    card.querySelector('.fold-btn').setAttribute('aria-expanded', String(!folded));
  });
  drawHist(); updateFolds();
}
function updateFolds() {
  const sum = (k, html) => { const el = document.querySelector(`[data-fold="${k}"] .fold-sum`); if (el) el.innerHTML = html; };
  const off = practice.counting ? '' : 'Not counting while you just send';
  // Aim for
  const r = drill.res[drill.res.length - 1];
  sum('aim', !practice.counting ? 'Just sending' : !drill.target ? 'Free sending'
    : `Aiming for <b>${esc(drill.target)}</b>${r ? ` · last ${r.ok ? '✓' : r.fix ? '✓ fixed' : '✗'} ${esc(r.sent) || '?'}` : ''}${drill.streak > 1 ? ` · streak ${drill.streak}` : ''}`);
  // Your spacing
  const lg = letterGaps(session.data.gaps), g = lg.length ? lg[lg.length - 1] : null;
  sum('spacing', off || (g === null ? 'No letter gaps yet' : `Last gap <b>${g.toFixed(1)}</b> dits · ${gapVerdict(g).head}`));
  // Your keying
  const lastK = [...keying.recent].reverse().find((k) => k.x !== null || k.late !== null || k.memLast);
  const adv = board.cfg.mode === 'S' ? null : keyAdvice().text.match(/<b>(.*?)<\/b>/);
  sum('keying', off || (board.cfg.mode === 'S' ? 'Straight key' : !lastK ? 'No letters yet'
    : `${keyVerdict(lastK).head}${adv ? ` · ${adv[1]}` : ''}${memAdvice() ? ' · Iambic B is adding elements' : ''}`));
  // Live timing
  const last = tl.letters.slice(-16).map((L) => (L.want !== undefined ? `<span class="miss">${esc(L.c)}</span>` : esc(L.c))).join('');
  sum('timing', last ? `<span class="mono">${last}</span>` : 'Nothing sent yet');
  sum('tTiming', last ? `<span class="mono">${last}</span>` : 'Nothing sent yet');   // the same card on the Tutor tab
  // Your letters (Tutor tab)
  const tried = tutor.letters().map((c) => tutor.stats[c]).filter((x) => x && x.n);
  const n = tried.reduce((a, x) => a + x.n, 0), ok = tried.reduce((a, x) => a + x.ok, 0);
  sum('tLetters', `<span class="mono">${esc(tutor.letters().join(' '))}</span> · ${n ? `${Math.round((100 * ok) / n)}% right overall` : 'not tried yet'}`);
  // Gaps
  const st = sessionStats(session.data);
  sum('gaps', off || (st.n ? `Median <b>${st.median.toFixed(1)}</b> dits · ${Math.round(st.onTarget)}% on target · ${st.n} gaps` : 'No letter gaps yet'));
}

function letterGaps(gaps) { return gaps.filter((g) => g <= WORD); }  // drop word gaps
function sessionStats(d) {
  const lg = letterGaps(d.gaps);
  return {
    median: median(lg),
    rushed: lg.length ? (100 * lg.filter((g) => g < SHORT).length) / lg.length : null,
    long: lg.length ? (100 * lg.filter((g) => g > LONG).length) / lg.length : null,
    onTarget: lg.length ? (100 * lg.filter((g) => g >= SHORT && g <= LONG).length) / lg.length : null,
    n: lg.length,
  };
}

function renderTiles() {
  const d = session.data;
  const st = sessionStats(d);
  const med = st.median;
  const medZone = med === null ? null : gapZone(med) === 'good' ? 'good' : gapZone(med) === 'crit' ? 'crit' : 'warn';
  const medText = { good: 'On target', warn: 'Rushed, aim for 3', long: 'Long, aim for 3', crit: 'Letters merging, aim for 3' };
  const tiles = [
    { k: 'Letters sent', v: d.letters, s: d.letters ? '' : 'this session' },
    { k: 'Median letter gap', v: med === null ? '–' : med.toFixed(1), u: 'dits',
      st: medZone && { z: medZone, t: medText[gapZone(med)] || medText.warn } },
    { k: 'On target (2.5–3.5 dits)', v: st.onTarget === null ? '–' : Math.round(st.onTarget), u: st.onTarget === null ? '' : '%',
      s: st.n ? `${Math.round(st.rushed)}% rushed · ${Math.round(st.long)}% long · ${st.n} gaps` : 'higher is better' },
    { k: 'Merged / unknown', v: d.merged, s: 'letters that ran together' },
    { k: 'Speed', v: board.cfg.wpm, u: 'WPM', s: `dit ${Math.round(board.ditMs)} ms` },
  ];
  $('tiles').innerHTML = tiles.map((t) => `
    <div class="tile"><div class="k">${t.k}</div>
      <div class="v">${t.v}${t.u ? `<small>${t.u}</small>` : ''}</div>
      <div class="s">${t.st ? `<span class="status ${t.st.z}"><i></i>${t.st.t}</span>` : esc(t.s || '')}</div>
    </div>`).join('');
}

// ---------- gap histogram ----------
const HIST = { bin: 0.25, max: 8 };
let histBars = [];

function drawHist() {
  const cv = $('hist');
  if (!cv.offsetParent) return;
  const { ctx, w, h } = fitCanvas(cv);
  const C = { ink: cssVar('--ink'), ink2: cssVar('--ink2'), grid: cssVar('--grid'), axis: cssVar('--axis'),
    good: cssVar('--good'), warn: cssVar('--warn'), crit: cssVar('--crit'), word: cssVar('--axis'),
    bGood: cssVar('--band-good'), bWarn: cssVar('--band-warn'), bCrit: cssVar('--band-crit'), surface: cssVar('--surface') };
  ctx.clearRect(0, 0, w, h);
  const gaps = session.data.gaps;
  const nb = Math.round(HIST.max / HIST.bin) + 1;  // last bin = 8+
  const counts = new Array(nb).fill(0);
  for (const g of gaps) counts[Math.min(nb - 1, Math.floor(g / HIST.bin))]++;
  const maxC = Math.max(4, ...counts);

  const L = 40, R = w - 12, T = 26, B = h - 40;
  const X = (v) => L + (v / (HIST.max + HIST.bin)) * (R - L);
  const Y = (c) => B - (c / maxC) * (B - T);

  // Zone bands with labels
  const bands = [[0, MERGE, C.bCrit, 'merge'], [MERGE, SHORT, C.bWarn, 'rushed'], [SHORT, LONG, C.bGood, 'target'], [LONG, WORD, C.bWarn, 'long'], [WORD, HIST.max + HIST.bin, null, 'word gap']];
  ctx.font = '11.5px system-ui, sans-serif';
  ctx.textBaseline = 'alphabetic';
  for (const [a, b, col, label] of bands) {
    if (col) { ctx.fillStyle = col; ctx.fillRect(X(a), T - 18, X(b) - X(a), B - T + 18); }
    ctx.fillStyle = C.ink2;
    ctx.textAlign = 'center';
    ctx.fillText(label, (X(a) + X(b)) / 2, T - 6);
  }

  // Grid + y ticks
  ctx.textAlign = 'right';
  ctx.strokeStyle = C.grid;
  const step = Math.max(1, Math.ceil(maxC / 4));
  for (let c = 0; c <= maxC; c += step) {
    const y = Math.round(Y(c)) + 0.5;
    ctx.beginPath(); ctx.moveTo(L, y); ctx.lineTo(R, y); ctx.stroke();
    ctx.fillStyle = C.ink2;
    ctx.fillText(String(c), L - 6, y + 4);
  }

  // Bars: status color by zone, 2px gap, rounded top
  histBars = [];
  const bw = X(HIST.bin) - X(0);
  for (let i = 0; i < nb; i++) {
    const lo = i * HIST.bin;
    const z = i === nb - 1 ? 'word' : gapZone(lo + HIST.bin / 2);
    const x = X(lo) + 1, bwi = Math.max(1, bw - 2);
    histBars.push({ x0: X(lo), x1: X(lo) + bw, lo, hi: lo + HIST.bin, n: counts[i], z, last: i === nb - 1 });
    if (!counts[i]) continue;
    const y = Y(counts[i]);
    ctx.fillStyle = z === 'good' ? C.good : z === 'warn' || z === 'long' ? C.warn : z === 'crit' ? C.crit : C.word;
    ctx.beginPath();
    const r = Math.min(4, bwi / 2, B - y);
    ctx.moveTo(x, B); ctx.lineTo(x, y + r); ctx.arcTo(x, y, x + r, y, r);
    ctx.lineTo(x + bwi - r, y); ctx.arcTo(x + bwi, y, x + bwi, y + r, r); ctx.lineTo(x + bwi, B);
    ctx.closePath(); ctx.fill();
  }

  // Baseline + x ticks
  ctx.strokeStyle = C.axis;
  ctx.beginPath(); ctx.moveTo(L, B + 0.5); ctx.lineTo(R, B + 0.5); ctx.stroke();
  ctx.textAlign = 'center';
  ctx.fillStyle = C.ink2;
  for (let v = 0; v <= HIST.max; v++) {
    if (v === 3) continue;
    ctx.fillText(v === HIST.max ? '8+' : String(v), X(v), B + 16);
  }
  ctx.fillStyle = C.ink;
  ctx.font = '600 11.5px system-ui, sans-serif';
  ctx.fillText('3 target', X(3), B + 16);
  ctx.font = '11.5px system-ui, sans-serif';
  ctx.fillStyle = C.ink2;
  ctx.fillText('gap before a letter, in dits', (L + R) / 2, B + 32);

  // Target line at 3 dits
  ctx.strokeStyle = C.ink;
  ctx.setLineDash([4, 3]);
  ctx.beginPath(); ctx.moveTo(X(3) + 0.5, T); ctx.lineTo(X(3) + 0.5, B); ctx.stroke();
  ctx.setLineDash([]);

  if (!gaps.length) {
    ctx.textAlign = 'center';
    ctx.fillStyle = C.ink2;
    ctx.font = '13px system-ui, sans-serif';
    ctx.fillText('Send a few letters to see your spacing', (L + R) / 2, (T + B) / 2);
  }
}

function bindHistHover() {
  const cv = $('hist'), tip = $('histTip');
  cv.addEventListener('mousemove', (e) => {
    const r = cv.getBoundingClientRect();
    const x = e.clientX - r.left, y = e.clientY - r.top;
    const b = histBars.find((b) => x >= b.x0 && x < b.x1);
    if (!b) { tip.style.display = 'none'; return; }
    const zt = { good: 'on target', warn: 'rushed', long: 'long (still a letter gap)', crit: 'merges letters', word: 'word gap' }[b.z];
    const range = b.last ? `${HIST.max}+ dits` : `${b.lo.toFixed(2)}–${b.hi.toFixed(2)} dits`;
    showTip(tip, `${range}<br><b>${b.n}</b> gap${b.n === 1 ? '' : 's'} · ${zt}`, x, y);
  });
  cv.addEventListener('mouseleave', () => { tip.style.display = 'none'; });
}

// ======================================================================
// Practice drill: you choose what to aim for and send it as often as you like. Two modes (`mode`, saved):
// - step ("One letter at a time", for learners): waits for each letter. A wrong one is shown and you
//   send that letter again; spacing doesn't matter. After the last letter, the next one starts over.
// - flow ("Keep it flowing", for people who know the code): send it at speed, as on the air. An attempt
//   ends when you've sent as many letters as the target, at a word gap, or after 2 s quiet. You may
//   correct yourself: send the right letter straight after a wrong one, or <HH> to erase the word.
// ======================================================================
const DSTORE = 'cw.drill.v1';
const DRILL_MODES = ['step', 'flow'];
// What one attempt holds (reset by reset(), kept in Clear's snapshot)
const drillAttempt = () => ({ got: [], fixes: [], waitFix: false, pos: 0, miss: [], missAt: false, marks: [], wrong: null, erasedAt: null });
const drill = {
  target: '', mode: 'step', stats: {}, res: [], streak: 0, lastT: 0, msgHtml: '', last: null,
  ...drillAttempt(),
  load() {
    try {
      const d = JSON.parse(localStorage.getItem(DSTORE)) || {};
      this.target = d.target || ''; this.stats = d.stats || {};
      if (DRILL_MODES.includes(d.mode)) this.mode = d.mode;
    } catch { /* ignore */ }
  },
  save() { localStorage.setItem(DSTORE, JSON.stringify({ target: this.target, mode: this.mode, stats: this.stats })); },
  reset() { Object.assign(this, drillAttempt()); },
  want() { return tokens(this.target).filter((c) => c !== ' '); },
  // for each letter of the target: true if a word space comes before it
  spaces() { const r = []; let sp = false; for (const c of tokens(this.target)) { if (c === ' ') sp = true; else { r.push(sp && r.length > 0); sp = false; } } return r; },
  active() { return this.want().length > 0 && tutor.st === 'off' && practice.counting; },
  setTarget(t) {
    t = tokens(t).join('').replace(/\s+/g, ' ').trim();
    if (t === this.target) return;
    this.target = t; this.reset(); this.res = []; this.streak = 0; this.msgHtml = ''; this.last = null;
    this.save(); renderDrill(); renderRef();
  },
  setMode(m) {
    if (!DRILL_MODES.includes(m) || m === this.mode) return;
    this.mode = m; this.reset(); this.msgHtml = ''; this.last = null;
    this.save(); renderDrill();
  },
  fixWait() { return Math.max(1500, 10 * board.unitMs); },   // time to start a correction after a wrong letter
  onChar(L) {
    if (!this.active()) return;
    this.lastT = performance.now();
    if (this.mode === 'step') this.stepChar(L); else this.flowChar(L);
  },

  // ---------- One letter at a time ----------
  stepChar(L) {
    const W = this.want();
    if (this.pos >= W.length) { this.reset(); this.msgHtml = ''; }   // finished: a new letter starts over
    if (L.c === '<HH>') {
      const had = this.pos > 0;
      this.reset();
      this.msgHtml = had ? 'Starting over from the beginning.' : '';
      renderDrill(); return;
    }
    const c = W[this.pos];
    if (L.c === c) {
      this.marks[this.pos] = this.missAt ? 'fix' : 'ok';
      this.missAt = false; this.wrong = null;
      this.got.push(L);
      this.pos++;
      if (this.pos >= W.length) { this.stepDone(); return; }
      this.msgHtml = '';
    } else {
      L.want = c;   // a mistake: marked on the timing strip
      if (!this.missAt) this.miss.push(c);
      this.missAt = true; this.wrong = L;
      this.msgHtml = `<span class="no">✗ ${L.c === '*' ? 'Not a letter' : esc(L.c)}</span> (<b>${rhHTML(L.p)}</b>); ${esc(c)} is <b>${rhHTML(pat(c))}</b>.${keyingWhy(L, pat(c))} Send ${esc(c)} again.`;
    }
    renderDrill();
  },
  stepDone() {
    const ok = this.miss.length === 0;
    this.record(ok, this.target, !ok);
    this.msgHtml = ok
      ? `<span class="ok">✓ ${esc(this.target)}</span>${this.streak >= 3 ? ` ${this.streak} in a row.` : ' Nice.'} Send it again whenever you're ready.`
      : `<span class="ok">✓ Done</span>, after another try at ${this.miss.map(esc).join(', ')}. Send it again whenever you're ready.`;
    renderDrill();
  },

  // ---------- Keep it flowing ----------
  flowChar(L) {
    const W = this.want(), G = this.got;
    if (L.c === '<HH>') {   // erase back to the start of the word you were in
      if (!G.length) return;
      const SP = this.spaces();
      let ws = G.length - 1;
      while (ws > 0 && !SP[ws]) ws--;
      this.fixes.push(`${esc(G.splice(ws).map((g) => g.c).join(''))} erased with HH`);
      this.waitFix = false; this.erasedAt = ws;
      this.msgHtml = 'Erased. Carry on from there.';
      renderDrill(); return;
    }
    const p = G.length;
    // Sending the right letter straight after a wrong one corrects it
    if (p > 0 && G[p - 1].c !== W[p - 1] && L.c === W[p - 1] && L.c !== W[p]) {
      this.fixes.push(`${esc(G[p - 1].c)} → ${esc(L.c)}`);
      G[p - 1] = { ...L, gap: G[p - 1].gap, fixGap: G[p - 1].fixGap };   // the spacing that counts is before the first try
    } else {
      if (p >= W.length) { this.judge(); this.flowChar(L); return; }   // a new attempt has begun
      // the first letter after <HH> follows a long pause on purpose: its gap isn't judged
      const afterErase = p > 0 && this.erasedAt === p;
      if (L.c !== W[p]) L.want = W[p] ?? '';   // a mistake ('' = one too many): marked on the timing strip
      G.push(afterErase ? { ...L, gap: -1, fixGap: true } : L);
    }
    this.erasedAt = null;
    if (G.length >= W.length) {
      const right = G.every((g, i) => g.c === W[i]);
      if (right) { this.judge(); return; }
      this.waitFix = true;   // wait a moment in case you correct the last letter
    }
    renderDrill();
  },
  onWord() {  // a word gap ends a short attempt, unless the target itself has spaces
    if (this.mode === 'flow' && this.active() && this.got.length && !this.waitFix && !this.target.includes(' ')) this.judge();
  },
  tick() {
    if (this.mode !== 'flow' || !this.active()) return;
    const quiet = this.waitFix ? this.fixWait() : Math.max(2000, 14 * board.unitMs);  // longer than any word space
    if (performance.now() - this.lastT <= quiet) return;
    if (this.got.length) this.judge();
    else if (this.fixes.length) { this.reset(); this.msgHtml = ''; renderDrill(); }   // erased everything and stopped
  },
  record(ok, sent, fix) {
    const st = this.stats[this.target] || (this.stats[this.target] = { n: 0, ok: 0 });
    st.n++; if (ok) st.ok++;
    if (!fix) this.streak = ok ? this.streak + 1 : 0;   // a correction neither builds nor breaks a streak
    this.res.push({ ok, sent, fix });
    if (this.res.length > 20) this.res.shift();
    session.addDrill(ok);
    this.save();
  },
  judge() {
    const W = this.want(), SP = this.spaces(), G = this.got, fixes = this.fixes;
    this.reset();
    // What a listener would copy: a gap longer than the word threshold is a space.
    const isSp = (i) => i > 0 && (G[i].fixGap ? SP[i] : G[i].gap > WORD);
    const sent = G.map((g, i) => (isSp(i) ? ' ' : '') + g.c).join('');
    const right = sent === this.target, fixed = right && fixes.length > 0;
    this.record(right && !fixed, sent, fixed);
    this.last = G.map((g) => ({ c: g.c, gap: g.gap }));

    let h = fixed ? `<span class="ok">✓ Corrected.</span> ${esc(sent)} (${fixes.join('; ')}). Right, but not clean.`
      : right ? `<span class="ok">✓ ${esc(sent)}</span>` : `<span class="no">✗ ${esc(sent) || '?'}</span>`;
    const lettersOk = G.length === W.length && G.every((g, i) => g.c === W[i]);
    // Spacing problems, in order, for positions 1..n-1 where both sides exist
    const spacing = [];
    for (let i = 1; i < Math.min(G.length, W.length); i++) {
      const g = G[i].gap;
      if (g < 0) continue;
      const v = SP[i] ? wordGapVerdict(g) : gapVerdict(g);
      if (v.z !== 'good' && v.z !== 'perfect') spacing.push({ i, v, word: SP[i] });
    }
    const fmtSp = ({ i, v, word }) => `<b>${v.head}</b> ${word ? `between ${esc(W[i - 1])} and ${esc(W[i])}` : `before ${esc(W[i])}`}. ${v.tip}`;
    if (right) {
      h += spacing.length ? ` ${fixed ? '' : 'Right. '}Spacing: ${fmtSp(spacing[0])}` : fixed ? '' : this.streak >= 3 ? ` ${this.streak} in a row.` : ' Nice.';
    } else if (lettersOk) {
      // Right letters, wrong word breaks: a missing word space, or an extra one inside a word
      const miss = W.findIndex((c, i) => SP[i] && !isSp(i));
      const extra = W.findIndex((c, i) => !SP[i] && isSp(i));
      if (miss > 0) h += ` Right letters, but no word space between ${esc(W[miss - 1])} and ${esc(W[miss])}: the gap was <b>${G[miss].gap.toFixed(1)}</b> dits. A word space is about 7.`;
      if (extra > 0) h += ` ${miss > 0 ? 'Also, the' : 'Right letters, but the'} <b>${G[extra].gap.toFixed(1)}</b> dit gap before ${esc(W[extra])} sounds like a word space. Inside a word, keep gaps near 3.`;
    } else {
      const want = W.map(pat).join(''), got = G.map((g) => g.p).join('');
      if (want === got && G.length < W.length) h += ' Right dits and dahs, but letters ran together. Leave about 3 dits between letters.';
      else if (want === got) h += ' Right dits and dahs, but a letter got split. Keep each letter together.';
      else {
        const i = W.findIndex((c, k) => !G[k] || G[k].c !== c);
        const g = G[i], c = W[i];
        if (!g) h += ` You stopped before ${esc(c)} (${rhHTML(pat(c))}). Keep it going: pauses longer than a word space end the try.`;
        else {
          h += ` You sent ${g.c === '*' ? 'something that isn’t a letter' : esc(g.c)} (<b>${rhHTML(g.p)}</b>); ${esc(c)} is <b>${rhHTML(pat(c))}</b>.`;
          h += keyingWhy(g, pat(c));
          h += ' To fix one on the air, send the right letter straight away, or 8 dits (HH) and the word again.';
        }
      }
    }
    this.msgHtml = h;
    renderDrill();
  },
};

// Why a letter came out wrong, from the contacts (iambic): the keyer only does what the
// paddle tells it at each cutoff, so the difference is in the timing of the presses.
function keyingWhy(g, want) {
  const k = g.k;
  if (!k) return '';
  const got = g.p, el = (ch) => (ch === '-' ? 'dah' : 'dit');
  if (got.length === want.length + 1 && got.startsWith(want) && got.slice(-1) === want.slice(-1) && keying.markLate(g)) {
    return ` <b>Held too long:</b> the ${el(got.slice(-1))} side was still closed ${Math.round(k.late * board.ditMs)} ms after the cutoff, so the keyer sent one more ${el(got.slice(-1))}. Let go while the last element is still sounding.`;
  }
  const extra = got.length === want.length + 1 && got.startsWith(want) ? k.mem.find((m) => m.j === want.length) : null;
  if (extra) {
    const e = el(got.slice(-1)), pv = el(want.slice(-1));
    if (extra.carried) return ` <b>Iambic B memory:</b> the ${e} side was still closed ${Math.round(extra.into)} ms after the ${pv} began, and Iambic B sends the other side next ${bHeldRule()}. Let go of the ${e} side before the ${pv} starts, or switch to Iambic A.`;
    return ` <b>Touch remembered:</b> the ${e} side was touched during the ${pv}. The keyer remembers a new touch of the other side and sends it next, so it added one more ${e}. Keep that side clear until you want it.`;
  }
  const switches = (p) => [...p].filter((c, i) => i && c !== p[i - 1]).length;
  if (k.overlap > 0.3 * board.ditMs && switches(got) > switches(want)) return ` <b>Squeezed too long:</b> both sides were closed for ${Math.round(k.overlap)} ms, so the keyer alternated more than ${want} needs. Let go of the side you've finished with before the next cutoff.`;
  // One element short, and the missing one is the same side again: the side was let go
  // before the cutoff, where the keyer looks for it.
  if (want.startsWith(got) && got.length < want.length && want[got.length] === got.slice(-1) && k.x !== null && k.x < 1) {
    const e = el(got.slice(-1));
    return ` <b>Let go too soon:</b> the ${e} side opened ${Math.max(1, Math.round((1 - k.x) * board.ditMs))} ms before the next ${e} was due, so the keyer stopped. Hold it until you hear that ${e} start, then let go.`;
  }
  if (want.startsWith(got) && k.hes.length) return ` You paused ${k.hes[0].ms} ms before the next side, so the keyer stopped and the letter ended early. Press the next side while the current element is still sounding.`;
  if (want.startsWith(got) && got.length < want.length) return ` The letter ended early: the ${el(want[got.length])} side wasn't down at the cutoff, and hadn't been touched since the ${el(got.slice(-1))} began.`;
  if (k.brush.length) return ` A brief touch of the ${el(k.brush[0].p === 'h' ? '-' : '.')} side was in there too.`;
  return '';
}

function renderDrill() {
  const lv = tutor.letters();
  $('dChips').innerHTML = lv.map((c) => `<button data-c="${esc(c)}" class="${drill.target === c ? 'on' : ''}" title="${rhythm(MORSE[c])}">${esc(c)}</button>`).join('');
  if (document.activeElement !== $('dTarget')) $('dTarget').value = drill.target;
  const W = drill.want();
  updateFoldsSoon();
  if (!practice.counting) {
    $('dStage').innerHTML = `<div class="free">Just sending: nothing is scored.${W.length ? ` Turn off Just send to go back to <b>${esc(drill.target)}</b>.` : ''}</div>`;
    return;
  }
  if (!W.length) {
    $('dStage').innerHTML = '<div class="free">Free sending: everything you send is timed below. Choose a letter to drill one thing at a time.</div>';
    return;
  }
  const st = drill.stats[drill.target];
  const SP = drill.spaces();
  let tiles, pend;
  if (drill.mode === 'step') {
    // Each letter on its own: done ones are marked, the one you're on is highlighted. Spacing isn't judged.
    const done = drill.pos >= W.length;
    tiles = W.map((c, i) => {
      const cls = drill.marks[i] === 'ok' ? ' ok' : drill.marks[i] === 'fix' ? ' fix' : !done && i === drill.pos ? (drill.missAt ? ' now no' : ' now') : '';
      return `${SP[i] ? '<div class="t-sp" title="word space"></div>' : ''}<div class="t-letter${c.length > 1 ? ' ps' : ''}${cls}"><div class="big">${esc(c)}</div><div class="rh">${rhHTML(pat(c))}</div></div>`;
    }).join('');
    pend = done ? '<span class="pend">Send the first letter to go again.</span>'
      : drill.pos === 0 && !drill.missAt ? `<span class="pend">Send ${esc(W[0])}. Take your time: one letter at a time.</span>`
      : `${drill.got.map((g) => esc(g.c)).join('')} <span class="pend">now ${esc(W[drill.pos])}</span>`;
  } else {
    const L = drill.last && drill.last.length === W.length ? drill.last : null;
    tiles = W.map((c, i) => {
      let gap = '';
      if (i > 0) {
        const g = L && L[i].gap >= 0 ? L[i].gap : null;
        const v = g === null ? null : SP[i] ? wordGapVerdict(g) : gapVerdict(g);
        gap = `<div class="t-gap${SP[i] ? ' word' : ''}">${gaugeHTML(g, [], true, SP[i] ? GAUGE_WORD : GAUGE_LETTER)}<span>${v ? `<b>${v.head}</b>` : SP[i] ? 'word space, 7 dits' : 'letter gap, 3 dits'}</span></div>`;
      }
      return `${gap}<div class="t-letter${c.length > 1 ? ' ps' : ''}"><div class="big">${esc(c)}</div><div class="rh">${rhHTML(pat(c))}</div></div>`;
    }).join('');
    pend = drill.got.length
      ? `${drill.got.map((g) => esc(g.c)).join('')} <span class="pend">${drill.waitFix ? 'correct it now, or wait' : '…'}</span>`
      : '<span class="pend">Send it in one go, as you would on the air. Again whenever you like.</span>';
  }
  const hist = drill.res.slice(-14).map((r) => `<span class="a ${r.ok ? 'ok' : r.fix ? 'fix' : 'no'}" title="${r.ok ? 'right' : r.fix ? 'right after a correction' : 'wrong'}">${esc(r.sent) || '?'}</span>`).join('');
  const score = st ? `<span class="score">This target: <b>${st.ok}/${st.n}</b> right (${Math.round((100 * st.ok) / st.n)}%)${drill.streak > 1 ? ` · streak <b>${drill.streak}</b>` : ''}</span>` : '';
  $('dStage').innerHTML = `<div class="d-row"><div class="d-target">${tiles}</div>
    <div class="d-now"><div class="d-sending">${pend}</div><div class="d-msg">${drill.msgHtml}</div></div></div>
    ${hist || score ? `<div class="d-hist">${hist ? '<span class="sub">Recent</span>' + hist : ''}${score}</div>` : ''}`;
  if (tutor.st !== 'off') $('dStage').insertAdjacentHTML('afterbegin', '<div class="free">The tutor is running, so this is paused.</div>');
}

// ---------- Morse reference (side panel on wide screens) ----------
// Dits and dahs drawn to time: dah = 3 dits, the space between them = 1 dit (the --u unit in CSS).
function patHTML(p, label = '') {
  return `<span class="pt"${label ? ` role="img" aria-label="${label}" title="${label}"` : ''}>${[...p].map((e) => `<i class="${e === '-' ? 'dah' : 'dit'}"></i>`).join('')}</span>`;
}
function renderRef() {
  const el = $('ref');
  if (!el) return;
  const learned = new Set(tutor.letters());
  const inTarget = new Set(drill.want());
  const item = (c, note = '') => `<button class="ri${learned.has(c) ? ' learned' : ''}${inTarget.has(c) ? ' tgt' : ''}" data-t="${esc(c)}" title="${rhythm(pat(c))}${note ? ' · ' + esc(note) : ''}">
      <b>${esc(c)}</b>${patHTML(pat(c))}${note ? `<span class="rn">${esc(note)}</span>` : ''}</button>`;
  // A word: no pattern glyphs (too wide), the dits and dahs are in the tooltip
  const word = (w, m) => `<button class="ri rw" data-t="${esc(w)}" title="${esc([...w].map(pat).join('   '))} · ${esc(m)}">
      <b>${esc(w)}</b><span class="rn">${esc(m)}</span></button>`;
  const sec = (h, list, cls = '') => `<h3>${h}</h3><div class="rgrid ${cls}">${list}</div>`;
  const AZ = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ'.split(''), NUM = '1234567890'.split(''), PUN = ['.', ',', '?', '/'];
  el.innerHTML = `<div class="card ref-card">
    <div class="card-h"><h2>Morse code</h2><span class="sub">Click one to aim for it; hover for the dits and dahs</span></div>
    ${sec('Letters', AZ.map((c) => item(c)).join(''))}
    ${sec('Numbers', NUM.map((c) => item(c)).join(''))}
    ${sec('Punctuation', PUN.map((c) => item(c)).join(''))}
    ${sec('Prosigns <span class="sub">sent as one character, no gap</span>', Object.entries(PROSIGNS).map(([c, [, m]]) => item(c, m)).join(''), 'wide')}
    ${sec('Q-codes <span class="sub">sent as normal letters</span>', QCODES.map(([w, m]) => word(w, m)).join(''), 'wide')}
    ${sec('Abbreviations', ABBREVS.map(([w, m]) => word(w, m)).join(''), 'wide')}
    <div class="rkey sub"><span class="ri learned sample"></span>in your tutor letters</div>
  </div>`;
}
function bindRef() {
  $('ref').addEventListener('click', (e) => {
    const b = e.target.closest('.ri[data-t]');
    if (!b || b.dataset.t === '<HH>') return;
    drill.setTarget(b.dataset.t);
    document.querySelector('[data-tab=practice]').click();
  });
  renderRef();
}

function bindHelp() {
  const dlg = $('keyerHelp');
  $('btnKeyerHelp').addEventListener('click', () => dlg.showModal());
  dlg.addEventListener('click', (e) => { if (e.target === dlg || e.target.closest('[data-close]')) dlg.close(); });
}

function bindDrill() {
  drill.load();
  $('dTarget').addEventListener('input', () => drill.setTarget($('dTarget').value));
  $('dChips').addEventListener('click', (e) => { const b = e.target.closest('button'); if (b) drill.setTarget(b.dataset.c); });
  $('dClear').addEventListener('click', () => drill.setTarget(''));
  $('dMode').value = drill.mode;
  $('dMode').addEventListener('change', () => drill.setMode($('dMode').value));
  $('dHear').addEventListener('click', () => {
    if (!conn.up) { toast('Connect to the board first'); return; }
    if (!drill.target) { toast('Choose something to aim for first'); return; }
    drill.reset(); drill.msgHtml = ''; renderDrill();
    conn.send(`s ${drill.target}`);
  });
  setInterval(() => drill.tick(), 250);
  renderDrill();
}

// ======================================================================
// Tutor (runs in the page; the board plays and decodes)
// ======================================================================
const TSTORE = 'cw.tutor.v1';
// Tutor options (Settings → Tutor), saved with the level and stats.
const TUTOR_OPTS = {
  smart: ['on', 'off'],                        // on: example and hint follow each letter's stage (TUTOR_STAGES); off: the two settings below
  miss: ['drill', 'retry'],                    // drill: a missed letter is drilled alone until right `streak` times in a row
  streak: [1, 2, 3, 4, 5],
  wait: [0, 0.3, 0.6, 1, 1.5, 2, 3],           // seconds after a right answer before the next one plays
  example: ['play', 'delay', 'off'],           // the board playing the target: first / if you haven't started after exampleDelay s / never
  exampleDelay: [1, 2, 3, 5, 8, 10],
  hints: ['show', 'delay', 'hide'],            // the dit/dah rhythm under each letter: shown / after hintDelay s of your turn / never
  hintDelay: [1, 2, 3, 5, 8, 10],
  missEx: ['try', 'play'],                      // after a miss and while drilling: you try first (example after missDelay s) / the usual example
  missDelay: [2, 3, 5, 8, 10, 15],
  pace: ['quick', 'normal', 'slow', 'slower'],  // how much it takes for a letter to climb the smart stages (TUTOR_PACES)
  advance: ['auto', 'prompt', 'manual'],       // the next letter once you're ready: added for you / offered with a button / you change Level yourself
  ready: ['score', 'familiar', 'known'],       // ready = 9 of the last 10 right, and (familiar/known) every letter at least at that smart stage
  mode: ['rounds', 'stream'],                   // rounds: a group at a time, checked / stream: a flowing line of letters (stream)
};
const TUTOR_DEFAULTS = { smart: 'on', miss: 'drill', streak: 3, wait: 0.6, example: 'play', exampleDelay: 3, hints: 'show', hintDelay: 3,
  missEx: 'try', missDelay: 5, pace: 'normal', advance: 'auto', ready: 'familiar', mode: 'rounds' };
// Right answers in a row to climb out of new / learning / familiar, and the days away after which a
// letter drops back a stage when you start the tutor (0: never).
const TUTOR_PACES = {
  quick: { up: [1, 1, 2], fade: 0 },
  normal: { up: [3, 3, 5], fade: 14 },
  slow: { up: [5, 5, 10], fade: 3 },
  slower: { up: [8, 8, 15], fade: 1 },
};
const TUTOR_READY_STAGE = { score: 0, familiar: 2, known: 3 };
// Smart help: each letter climbs a stage after `up` right in a row, and drops one on a miss.
const TUTOR_STAGES = [
  { name: 'new', example: 'play', hints: 'show' },
  { name: 'learning', example: 'delay', hints: 'show' },
  { name: 'familiar', example: 'off', hints: 'delay' },
  { name: 'known', example: 'off', hints: 'hide' },
];
const tutor = {
  level: 2, group: 2, stats: {},   // stats[letter] = {n, ok, lv: smart stage, run: right in a row at this stage}
  readyAt: 0,       // advance 'prompt': the level at which you became ready (the offer stays until the level changes)
  ...TUTOR_DEFAULTS,
  st: 'off', target: [], isIntro: false, intro: 0, fails: 0, retry: false,
  fix: null,        // drilling after a miss: {queue: letters still to drill, group: the missed group or null, run: right in a row}
  heard: false,     // the example has played this round
  hintShown: false, revealed: false, hintArmed: false, hintTimer: null, exTimer: null,
  sent: [], res: [], listenT: 0, lastT: 0, timer: null,
  rounds: 0, seenAt: {},   // rounds presented this page load, and the round each letter last came up (for pick())
  slip: null,       // what you sent before correcting yourself this round (a wrong try, or anything before <HH>)
  afterMiss: null,  // the letters of a round you just missed: the next round with one of them lets you try first
  tryFirst: false,  // this round started with your turn because of a miss (missEx = 'try')

  load() {
    try { Object.assign(this, JSON.parse(localStorage.getItem(TSTORE)) || {}); } catch { /* ignore */ }
    this.level = Math.min(KOCH.length, Math.max(2, this.level | 0));
    this.group = Math.min(5, Math.max(1, this.group | 0));
    this.readyAt |= 0;
    for (const [k, vals] of Object.entries(TUTOR_OPTS)) {
      if (!vals.includes(this[k])) this[k] = TUTOR_DEFAULTS[k];
    }
    // Stats saved before smart help: start each letter at a stage that fits its record.
    for (const s of Object.values(this.stats)) {
      if (s.lv !== undefined) continue;
      const pct = s.n ? s.ok / s.n : 0;
      s.lv = s.n >= 20 && pct >= 0.9 ? 3 : s.n >= 10 && pct >= 0.8 ? 2 : s.ok >= 3 ? 1 : 0;
      s.run = 0;
    }
    if (this.streamMs > 0) stream.ms = this.streamMs;
  },
  save() {
    const o = { level: this.level, group: this.group, stats: this.stats, readyAt: this.readyAt, streamMs: Math.round(stream.ms) };
    for (const k of Object.keys(TUTOR_OPTS)) o[k] = this[k];
    localStorage.setItem(TSTORE, JSON.stringify(o));
  },
  letters() { return KOCH.slice(0, this.level).split(''); },
  newest() { return KOCH[this.level - 1]; },
  // Readiness for the next letter: 9 of the last 10 counted rounds right, and no letter below the stage `ready` asks for.
  scoreMet() { return this.res.length === 10 && this.res.filter(Boolean).length >= 9; },
  behind() { return this.letters().filter((c) => this.stage(c) < TUTOR_READY_STAGE[this.ready]); },
  isReady() { return this.level < KOCH.length && this.scoreMet() && !this.behind().length; },
  offered() { return this.advance === 'prompt' && this.readyAt === this.level && this.level < KOCH.length; },
  // The offer's button (advance 'prompt'): add the next letter now.
  addNext() {
    if (this.level >= KOCH.length) return;
    this.level++;
    this.res = [];
    this.readyAt = 0;
    this.save();
    if (this.st === 'stream') { stream.addLetter(); renderTutor(); return; }
    if (this.st !== 'off') { this.clearTimers(); this.start(); } else { this.introduce(); renderTutor(); }
  },
  // Rhythms in messages (intro, feedback): left out only when hints are hidden for good.
  rhOn() { return this.smart === 'on' || this.hints !== 'hide'; },
  rh(c) { return this.rhOn() ? ` · ${rhHTML(MORSE[c])}` : ''; },
  stage(c) { return (this.stats[c] && this.stats[c].lv) || 0; },
  // What the Example and hint settings come to for this target / letter.
  exampleMode() {
    if (this.smart !== 'on') return this.example;
    return TUTOR_STAGES[Math.min(...this.target.map((c) => this.stage(c)))].example;
  },
  hintMode(c) { return this.smart === 'on' ? TUTOR_STAGES[this.stage(c)].hints : this.hints; },
  showsHint(c) {
    if (this.revealed) return this.rhOn();
    const m = this.hintMode(c);
    return m === 'show' || (m === 'delay' && this.hintShown);
  },
  // Smart help: move letter c up or down a stage. Returns a note for the message, or ''.
  climb(c, right) {
    const s = (this.stats[c] ||= { n: 0, ok: 0 });
    s.lv ||= 0; s.run ||= 0;
    if (!right) {
      s.run = 0;
      if (s.lv === 0) return '';
      s.lv--;
      return this.smart === 'on' ? ['the example plays first again', 'the hint shows right away again', 'the hint is back, after a wait'][s.lv] : '';
    }
    const up = TUTOR_PACES[this.pace].up[s.lv];
    if (up === undefined || ++s.run < up) return '';
    s.lv++;
    s.run = 0;
    return this.smart === 'on' ? ['', 'the example now waits for you', 'no example, and the hint waits', 'known: no hint'][s.lv] : '';
  },
  // After a break (the pace's `fade` days since a letter was last sent), each letter you have drops back one stage.
  fade() {
    const days = TUTOR_PACES[this.pace].fade, out = [];
    if (!days) return out;
    const now = Date.now();
    for (const c of this.letters()) {
      const s = this.stats[c];
      if (!s || !s.lv || !s.t || now - s.t < days * 864e5) continue;
      s.lv--; s.run = 0; s.t = now;   // one step per break, not one per start
      out.push(c);
    }
    if (out.length) this.save();
    return out;
  },
  // A letter for a regular round, weighted toward weak letters: by stage (new 6, learning 4, familiar 2,
  // known 1; a miss steps a letter back, so misses count too), doubled as it goes unseen for 2 rounds per letter.
  // With one new letter and nine known ones the new letter comes up about 40% of the time.
  weight(c) {
    const L = this.level, last = this.seenAt[c];
    const gap = last === undefined ? 2 * L : this.rounds - last;
    return [6, 4, 2, 1][this.stage(c)] * (1 + Math.min(1, gap / (2 * L)));
  },
  pick() {
    const ls = this.letters(), w = ls.map((c) => this.weight(c));
    let r = Math.random() * w.reduce((a, b) => a + b, 0);
    for (let i = 0; i < ls.length; i++) if ((r -= w[i]) < 0) return ls[i];
    return ls[ls.length - 1];
  },
  clearTimers() { clearTimeout(this.timer); clearTimeout(this.hintTimer); clearTimeout(this.exTimer); },

  start() {
    if (!conn.up) { toast('Connect to the board first'); return; }
    this.clearTimers();
    if (this.mode === 'stream') { stream.start(); renderTutor(); return; }
    this.res = [];
    this.fix = null;
    this.introduce();
    const faded = this.fade();
    if (faded.length) $('tMsg').innerHTML += ` <span class="t-stage">Welcome back: ${faded.map(esc).join(' ')} ${faded.length === 1 ? 'gets' : 'get'} a bit more help after the break.</span>`;
    this.st = 'pause';
    this.next();
    renderTutor();
  },
  stop() {
    this.st = 'off';
    this.fix = null;
    this.clearTimers();
    conn.up && conn.t.send('s');
    $('tState').textContent = 'Stopped. Press Start to continue.';
    $('tState').className = 't-state';
    renderTutor();
  },
  introduce() {
    this.intro = 3;
    const c = this.newest();
    this.msg(`New letter: <b>${esc(c)}</b>${this.rh(c)}. You'll hear it on its own a few times.`);
  },
  next() {
    this.fails = 0;
    this.retry = false;
    if (this.fix) {
      if (this.fix.queue.length) { this.isIntro = false; this.target = [this.fix.queue[0]]; this.present(); return; }
      if (this.fix.group) { this.isIntro = false; this.target = this.fix.group; this.present(); return; }
      this.fix = null;
    }
    if (this.intro > 0) {
      this.intro--;
      this.isIntro = true;
      this.target = [this.newest()];
    } else {
      this.isIntro = false;
      this.target = Array.from({ length: this.group }, () => this.pick());
    }
    this.rounds++;
    for (const c of this.target) this.seenAt[c] = this.rounds;
    this.present();
  },
  // A new attempt at this.target. A new letter's intro rounds always play it: you can't learn it otherwise.
  present(sound = false) {
    this.clearTimers();
    this.sent = [];
    this.slip = null;
    this.heard = false;
    this.hintArmed = false;
    this.hintShown = false;
    this.revealed = false;
    renderTarget(this.target, null);
    const ex = this.exampleMode();
    // After a miss (and through a drill) you usually know the letter and the key got away from you:
    // let you try again first, and play the example only if you haven't started after missDelay s.
    const missed = this.afterMiss;
    this.afterMiss = null;
    this.tryFirst = !sound && !this.isIntro && this.missEx === 'try' && ex !== 'off'
      && (!!this.fix || !!missed?.some((c) => this.target.includes(c)));
    if (this.tryFirst) { this.turn(); this.armExample(this.missDelay); return; }
    if (sound || this.isIntro || ex === 'play') { this.play(); return; }
    this.turn();
    if (ex === 'delay') this.armExample();
  },
  play() {
    clearTimeout(this.exTimer);
    this.st = 'playing';
    this.heard = true;
    $('tState').textContent = this.fix ? this.fixState() : 'Listen…';
    $('tState').className = 't-state listen';
    if (!conn.send('s ' + this.target.join(''))) this.st = 'off';
  },
  turn() {
    this.st = 'listening';
    this.sent = [];
    this.listenT = this.lastT = performance.now();
    const say = this.heard ? 'Your turn: send it back' : this.tryFirst ? 'Try it again' : 'Your turn: send it';
    $('tState').textContent = this.fix ? `${this.fixState()} · your turn` : say;
    $('tState').className = 't-state turn';
    if (!this.hintArmed) this.armHint();
  },
  fixState() {
    const f = this.fix;
    return f.queue.length
      ? `Drilling ${f.queue[0]}: ${f.run} of ${this.streak} right in a row`
      : 'Now the whole group again';
  },
  // Replay plays the example whatever the Example setting: you asked for it.
  replay() {
    if (this.st === 'stream') { stream.help(); return; }   // the stream plays nothing: Hint shows the rhythm
    if (this.st === 'listening') { clearTimeout(this.exTimer); this.play(); }
    else if (this.st === 'pause') this.present(true);
  },
  skip() {
    if (this.st === 'stream') { stream.skip(); return; }
    if (this.st !== 'off') { this.clearTimers(); this.fix = null; this.afterMiss = null; this.msg(''); this.next(); }
  },

  onPlayDone() {
    if (this.st !== 'playing') return;
    this.turn();
  },
  // Hint 'delay' (for any letter): show the rhythm once it's been your turn for hintDelay seconds.
  armHint() {
    clearTimeout(this.hintTimer);
    this.hintArmed = true;
    this.hintShown = false;
    if (!this.target.some((c) => this.hintMode(c) === 'delay')) return;
    this.hintTimer = setTimeout(() => {
      if (this.st !== 'listening') return;
      this.hintShown = true;
      renderTarget(this.target, this.sent);
    }, this.hintDelay * 1000);
  },
  // Example = 'delay': play it if you haven't started sending after exampleDelay seconds.
  // Not while the paddle is in use (starting playback would cut off an element).
  armExample(sec = this.exampleDelay) {
    clearTimeout(this.exTimer);
    const fire = () => {
      if (this.st !== 'listening' || this.sent.length) return;
      const lastKey = clock.offset === null ? -Infinity : tl.lastActivity + clock.offset;
      if (performance.now() - lastKey < 1500) { this.exTimer = setTimeout(fire, 500); return; }
      this.play();
    };
    this.exTimer = setTimeout(fire, sec * 1000);
  },
  onChar(L) {
    if (this.st === 'stream') { stream.onChar(L); return; }
    if (this.st !== 'listening') return;
    const T = this.target;
    this.lastT = performance.now();
    // <HH> (8+ dits, "error"): forget what came before and start over.
    if (L.c === '<HH>') {
      if (this.sent.length) this.slip = [...(this.slip || []), ...this.sent.map((s) => s.c)];
      this.sent = [];
      renderTarget(T, this.sent);
      return;
    }
    this.sent.push(L);
    if (L.c !== T[this.sent.length - 1]) L.want = T[this.sent.length - 1] ?? '';   // a mistake ('' = one too many): marked on the timing strip
    renderTarget(T, this.sent);
    // The whole target, right, at the end of what you sent: judge it now. If something came
    // before it, you corrected yourself (a wrong try, then the right one straight away).
    const tail = this.sent.slice(-T.length);
    if (tail.length === T.length && tail.every((s, i) => s.c === T[i])) {
      for (const t of tail) delete t.want;   // the group, right at the end: only what came before it was a mistake
      if (this.sent.length > T.length) {
        this.slip = [...(this.slip || []), ...this.sent.slice(0, -T.length).map((s) => s.c)];
        this.sent = tail;
      }
      this.judge();
    }
  },
  // A wrong answer waits a little longer (and not while the paddle is in use) so you can correct it.
  tick() {
    if (this.st !== 'listening') return;
    const now = performance.now();
    const lastKey = clock.offset === null ? -Infinity : tl.lastActivity + clock.offset;
    const idle = now - Math.max(this.lastT, lastKey);
    if (this.sent.length >= this.target.length && idle > Math.max(1500, 10 * board.unitMs)) this.judge();
    else if (this.sent.length && idle > Math.max(3000, 14 * board.unitMs)) this.judge();
  },

  judge() {
    const T = this.target, S = this.sent;
    const ok = S.length === T.length && S.every((s, i) => s.c === T[i]);
    const fixed = ok && !!this.slip;   // right, after correcting yourself: no drill, but it isn't a clean right
    const want = T.map((c) => MORSE[c]).join(''), got = S.map((s) => s.p).join('');
    const spacing = !ok && want === got;   // right dits and dahs, split in the wrong places
    const showRh = this.rhOn();
    clearTimeout(this.hintTimer);
    clearTimeout(this.exTimer);
    this.revealed = true;
    let html = fixed ? `<span class="ok">✓ Corrected.</span> You sent ${this.slip.map(esc).join(' ')} first, so it doesn't count as right.`
      : ok ? '<span class="ok">✓ Correct.</span>' : '<span class="no">✗ Not quite.</span>';

    const rushed = S.slice(1).filter((s) => s.gap >= 0 && s.gap < SHORT).length;
    const long = S.slice(1).filter((s) => s.gap > LONG && s.gap <= WORD).length;
    if (ok && rushed) html += ` ${rushed === 1 ? 'One gap was' : `${rushed} gaps were`} a bit short; aim for 3 dits.`;
    else if (ok && long) html += ` ${long === 1 ? 'One gap was' : `${long} gaps were`} a bit long; aim for 3 dits.`;
    const missed = [];
    if (!ok) {
      if (spacing) {
        html += S.length < T.length
          ? ' Right dits and dahs, but the letters ran together. Leave about 3 dits of silence between letters.'
          : S.length > T.length
            ? ' Right dits and dahs, but a letter got split. Keep each letter\'s dits and dahs together.'
            : ' Right dits and dahs, split in the wrong places. Listen to where the pauses fall.';
      } else {
        const parts = [];
        for (let i = 0; i < Math.max(T.length, S.length); i++) {
          const w = T[i], g = S[i];
          if (w && g && g.c === w) continue;
          if (w && !missed.includes(w)) missed.push(w);
          const rw = showRh && w ? ` (${rhHTML(MORSE[w])})` : '', rg = showRh && g ? ` (${rhHTML(g.p)})` : '';
          parts.push(`letter ${i + 1}: wanted <b>${esc(w ?? '–')}</b>${rw}, you sent <b>${esc(g ? g.c : 'nothing')}</b>${rg}`);
        }
        html += ' ' + parts.join('; ') + '.';
      }
    }

    // Stages move once per round per letter (a letter twice in a group counts once; any miss of it is a miss).
    // Drill rounds repeat a letter back to back, which shows short-term memory, so a right one there doesn't climb.
    const notes = [], seen = {};
    T.forEach((c, i) => {
      const s = (this.stats[c] ||= { n: 0, ok: 0 });
      const right = !!S[i] && S[i].c === c && S.length === T.length;
      s.n++;
      s.t = Date.now();
      if (right && !fixed) s.ok++;
      seen[c] = (seen[c] ?? true) && right;
    });
    for (const [c, right] of Object.entries(seen)) {
      const s = this.stats[c];
      if (fixed || (this.fix && right)) { if (fixed) s.run = 0; continue; }
      if (this.fix) { s.run = 0; continue; }   // a miss while drilling: the first miss already stepped it back
      const note = this.climb(c, right);
      if (note) notes.push(`${esc(c)}: ${note}`);
    }

    const waitMs = this.wait * 1000;
    let pause = ok ? waitMs : Math.max(1400, waitMs);
    this.afterMiss = ok ? null : [...T];
    const counted = !this.isIntro && !this.fix && !fixed;   // drill rounds and corrections don't count toward the next letter
    if (counted) {
      this.res.push(ok);
      if (this.res.length > 10) this.res.shift();
      session.addTutor(ok, this.level);
      if (ok && this.advance !== 'manual' && (this.advance === 'auto' || this.readyAt !== this.level) && this.isReady()) {
        if (this.advance === 'auto') {
          this.level++;
          this.res = [];
          const c = this.newest();
          html += `<br><span class="levelup">Level up! New letter: ${esc(c)}${this.rh(c)}</span>`;
          this.intro = 3;
          pause = Math.max(2600, waitMs);
        } else {
          this.readyAt = this.level;
          html += `<br><span class="levelup">Ready for the next letter, ${esc(KOCH[this.level])}. Add it below when you like.</span>`;
        }
      }
    }

    if (notes.length) html += `<br><span class="t-stage">${notes.join(' · ')}.</span>`;
    if (fixed) html += this.fixedStep();
    else if (this.miss === 'drill') html += this.drillStep(ok, T, missed);
    else if (ok) this.retry = false;
    else if (++this.fails < 2) { this.retry = true; html += ' Try again.'; }
    else { this.retry = false; html += ' Moving on.'; }

    this.save();
    this.msg(html);
    renderTarget(T, S, true);
    renderTutor();
    this.st = 'pause';
    $('tState').textContent = this.fix ? this.fixState() : ok ? 'Nice.' : this.retry ? 'Listen again…' : 'Next one…';
    $('tState').className = 't-state';
    // The next round waits until your hand has been off the paddle for a moment, so it doesn't
    // start (or play its example) while you're still keying.
    const go = () => {
      if (this.st !== 'pause') return;
      const lastKey = clock.offset === null ? -Infinity : tl.lastActivity + clock.offset;
      if (performance.now() - lastKey < 1000) { this.timer = setTimeout(go, 250); return; }
      if (this.retry) { this.retry = false; this.present(); } else this.next();
    };
    this.timer = setTimeout(go, pause);
  },

  // A self-corrected answer: no new drill, but a drill round has to be clean to count.
  fixedStep() {
    this.retry = false;
    const f = this.fix;
    if (!f) return '';
    if (f.queue.length) return ` Still ${f.run} of ${this.streak} in a row.`;
    return ' The group once more.';
  },
  // Drill mode: a missed letter is played alone until it's right `streak` times in a
  // row; then a missed group comes back once more, and must be right to move on.
  // Returns text for the message.
  drillStep(ok, T, missed) {
    this.retry = false;
    const f = this.fix;
    const need = this.streak;
    if (f && f.queue.length) {                 // drilling one letter
      const c = f.queue[0];
      if (!ok) { f.run = 0; return ` Again: ${esc(c)} until it's right ${need} in a row.`; }
      if (++f.run < need) return ` ${f.run} of ${need} in a row.`;
      f.queue.shift();
      f.run = 0;
      if (f.queue.length) return ` Got ${esc(c)}. Next: ${esc(f.queue[0])}.`;
      if (f.group) return ` Got ${esc(c)}. Now the whole group again.`;
      this.fix = null;
      return ` Got ${esc(c)}. On to new ones.`;
    }
    if (ok) {
      if (f) { this.fix = null; return ' On to new ones.'; }   // the missed group, now right
      return '';
    }
    // A miss on a fresh target, an intro letter or the missed group.
    const group = T.length > 1 ? T : null;
    const queue = missed.length ? missed : group ? [] : [T[0]];
    this.fix = { queue, group, run: 0 };
    if (!queue.length) return ' Once more.';
    return ` Let's drill ${queue.map(esc).join(', then ')}: ${need === 1 ? 'right once' : `${need} right in a row`}${group ? ', then the group again' : ''}.`;
  },
  msg(html) { $('tMsg').innerHTML = html; },
};

// Stream mode (Tutor → Mode: Stream): a line of letters that flows right to left. Send the one
// at the head and it clears at once; the next one is the head where it stands. No check, no pause,
// nothing marked wrong, nothing ever played, nothing timed. The same rules as the firmware's
// stream (firmware/main/tutor.cpp, ui.cpp), with its spaced repetition: each letter has a Leitner
// box (stats[c].box, 0..5) and its last first-go results (stats[c].h, newest in bit 0, 1 = wrong).
const S_AHEAD = 4;                            // letters in the line behind the head
const S_GAPS = [2, 3, 5, 8, 12, 18];          // rounds until a letter right first go comes back, by box
const S_WEAK = 3;                             // wrong this many of the last 10: weak (held in the low boxes, picked first when due)
const S_MIN_MS = 500, S_MAX_MS = 5000;        // the line moves at the rate you clear letters, within these
const S_SMOOTH = 0.15;                        // how much each letter moves the pace
const S_BREAK_MS = 8000;                      // longer than this on a letter is a break, not your pace
const S_PITCH = 84;                           // px between letters
const S_LEFT = 60, S_MID = S_LEFT + 1.25 * S_PITCH, S_START = S_LEFT + 2 * S_PITCH;   // head: waits / settles / starts
const S_SPEED_MAX = 150, S_SPEED_LO = 80, S_SPEED_HI = 110;   // speed bar, % of the key's speed
const S_SHARE_MIN = 5;                        // letters before a share is shown

const stream = {
  line: [],          // [{c, intro}], head first
  due: {}, round: 0,
  chars: 0, tries: 0, firstOk: false, hint: false, sent: [], listenT: 0, note: '',
  pendingIntro: false,
  res: [], sessGood: 0, sessN: 0, cleared: 0,
  ms: 2500,          // your recent time per letter, smoothed (saved with the tutor)
  x: S_START, asked: false, lastF: 0,

  box(c) {
    const s = tutor.stats[c];
    if (!s) return 0;
    if (s.box === undefined) s.box = [0, 1, 3, 5][s.lv || 0];   // a letter from before the stream: start from its stage
    return s.box;
  },
  wrongs(c) { let n = 0; for (let h = (tutor.stats[c]?.h || 0) & 0x3ff; h; h >>= 1) n += h & 1; return n; },
  weak(c) { return this.wrongs(c) >= S_WEAK; },
  // The letter holding back the next one: the weak letter with the most misses, or one still
  // short of the stage that Ready asks for once the score is there. '' when nothing is.
  holding() {
    if (tutor.advance === 'manual' || tutor.level >= KOCH.length) return '';
    let best = '', most = 0;
    for (const c of tutor.letters()) { const w = this.wrongs(c); if (w >= S_WEAK && w > most) { most = w; best = c; } }
    if (best) return best;
    return this.scoreMet() ? tutor.behind()[0] || '' : '';
  },
  good() { return this.res.filter(Boolean).length; },
  scoreMet() { return this.res.length === 10 && this.good() >= 9; },
  lineMs() { return Math.min(S_MAX_MS, Math.max(S_MIN_MS, this.ms)); },   // ms for the line to move along one letter
  wpm() { return Math.round(12000 / this.lineMs()); },   // a letter every 12000 / wpm ms is that speed with standard spacing (PARIS)

  start() {
    const newest = tutor.newest();
    this.due = {};
    this.round = 0;
    for (const c of tutor.letters()) this.due[c] = Math.floor(Math.random() * (S_GAPS[this.box(c)] + 1));
    this.res = []; this.sessGood = this.sessN = this.cleared = 0;
    this.line = [];
    this.pendingIntro = !(tutor.stats[newest]?.n);   // a letter never sent starts the line, with its rhythm showing
    this.x = S_START;
    this.lastF = performance.now();
    tutor.st = 'stream';
    tutor.msg('');
    this.next();
  },
  // The letter most overdue (a little shuffled), other than `avoid`. A weak letter that is due goes
  // first, so it comes back at a short, even gap with others in between until its record improves.
  pickOne(avoid) {
    let best = null, bestScore = Infinity;
    for (const c of tutor.letters()) {
      if (c === avoid) continue;
      const d = (this.due[c] ?? 0) - this.round;
      let score = d + Math.floor(Math.random() * 3);
      if (this.weak(c) && d <= 0) score -= 1000;
      if (score < bestScore) { bestScore = score; best = c; }
    }
    best ??= tutor.letters()[0];
    this.due[best] = this.round + S_AHEAD + 2;   // not again while it is in the line; its result sets it properly
    return best;
  },
  // The letter behind the head becomes the one to send, and another joins the end of the line.
  next(note = '') {
    const newest = tutor.newest();
    if (this.line.length) this.line.shift();
    else if (this.pendingIntro) { this.pendingIntro = false; this.line.push({ c: newest, intro: true }); }
    else this.line.push({ c: this.pickOne(''), intro: false });
    this.round++;
    while (this.line.length < S_AHEAD + 1) this.line.push({ c: this.pickOne(this.line[this.line.length - 1].c), intro: false });
    if (this.pendingIntro) {   // a letter was just added: it joins at the end of the line
      this.pendingIntro = false;
      this.line[S_AHEAD] = { c: newest, intro: true };
    }
    const head = this.line[0];
    this.chars = this.tries = 0;
    this.firstOk = false;
    this.hint = head.intro;
    this.asked = false;
    this.sent = [];
    this.listenT = performance.now();
    this.note = head.intro ? `New letter: <b>${esc(head.c)}</b>${tutor.rh(head.c)}` : note;
    this.render();
  },
  skip() { this.next(); },
  // Help on request (Hint, or reaching the left edge): clears what was sent and shows the rhythm. Nothing is played.
  help() {
    this.sent = [];
    this.tries = 0;
    this.listenT = performance.now();
    this.hint = true;
    this.render();
  },
  onChar(L) {
    const head = this.line[0];
    if (!head) return;
    this.sent.push(L.c);
    if (this.sent.length > 6) this.sent.shift();
    this.chars++;
    this.tries++;
    if (this.chars === 1 && L.c === head.c && !this.hint) this.firstOk = true;
    if (L.c === head.c) { this.hit(); return; }
    L.want = head.c;   // a mistake: marked on the timing strip (only there)
    if (this.tries >= 3 && !this.hint) this.hint = true;   // having trouble: the rhythm appears, quietly
    this.render();
  },
  hit() {
    const head = this.line[0], c = head.c;
    const clean = this.chars === 1 && !this.hint;
    const neither = this.chars === 1 && !this.firstOk;   // right, but with the rhythm showing
    // The letter's own record, from its first go (silently).
    const s = (tutor.stats[c] ||= { n: 0, ok: 0 });
    this.box(c);
    s.t = Date.now();
    if (neither) {
      this.due[c] = this.round + 2;   // right, but with the rhythm showing: neither way
    } else {
      s.h = (((s.h || 0) << 1) | (this.firstOk ? 0 : 1)) & 0xffff;
      if (this.firstOk) {
        s.box = Math.min(5, s.box + 1);
        if (this.weak(c) && s.box > 1) s.box = 1;
        this.due[c] = this.round + S_GAPS[s.box];
      } else {
        s.box = Math.max(0, s.box - 2);
        this.due[c] = this.round + 2;
      }
    }
    let note = '';
    if (!head.intro) {
      s.n++;
      if (this.chars === 1) s.ok++;                  // the grid's accuracy: sent right in one go
      if (!neither) tutor.climb(c, clean);           // the smart stages on the letter grid follow too
      note = this.count(clean);
    }
    // Your pace, from letters sent unprompted (waiting for one to arrive included), and not from a break.
    const took = performance.now() - this.listenT;
    if (!head.intro && !this.hint && took <= S_BREAK_MS) this.ms += S_SMOOTH * (took - this.ms);
    this.cleared++;
    this.x = Math.min(this.x + S_PITCH, this.laneW() + S_PITCH);   // the next letter is the head where it stands
    tutor.save();
    this.next(note);
    renderTutor();
  },
  // A first go towards the next letter. Returns a note if one was added (or offered).
  count(clean) {
    this.res.push(clean);
    if (this.res.length > 10) this.res.shift();
    this.sessN++;
    if (clean) this.sessGood++;
    session.addTutor(clean, tutor.level);
    if (!clean || tutor.advance === 'manual' || tutor.level >= KOCH.length || !this.scoreMet()) return '';
    if (tutor.letters().some((c) => this.weak(c)) || tutor.behind().length) return '';
    if (tutor.advance === 'auto') {
      tutor.level++;
      this.res = [];
      this.pendingIntro = true;
      return `<span class="levelup">Level up! New letter: ${esc(tutor.newest())}${tutor.rh(tutor.newest())}. It's on its way.</span>`;
    }
    if (tutor.readyAt === tutor.level) return '';
    tutor.readyAt = tutor.level;
    return `<span class="levelup">Ready for ${esc(KOCH[tutor.level])}. Add it below when you like.</span>`;
  },
  // The offer's button (advance 'prompt'): the new letter joins the end of the line.
  addLetter() { this.res = []; this.pendingIntro = true; },

  laneW() { return $('sLane').clientWidth || 480; },
  // Moves the line along (every animation frame). It waits at the left edge; there the rhythm appears.
  frame(now) {
    const dt = Math.min(200, now - this.lastF);
    this.lastF = now;
    if (tutor.st !== 'stream' || !$('sLane').offsetParent || this.x <= S_LEFT) return;
    const gain = Math.min(2, 1 + 0.6 * (this.x - S_MID) / (S_MID - S_LEFT));   // faster right of mid, slower left of it
    this.x = Math.max(S_LEFT, this.x - gain * S_PITCH * dt / this.lineMs());
    this.place();
    if (this.x <= S_LEFT && !this.hint && !this.asked) { this.asked = true; this.hint = true; this.render(); }
  },
  place() {
    const lane = $('sLane');
    lane.querySelectorAll('.s-l').forEach((el, i) => { el.style.transform = `translateX(${this.x + i * S_PITCH - S_PITCH / 2}px)`; });
    const h = lane.querySelector('.s-rh');
    if (h) h.style.transform = `translateX(${Math.max(0, this.x - h.offsetWidth / 2)}px)`;
  },
  render() {
    if (tutor.st !== 'stream') return;
    const head = this.line[0];
    const lane = $('sLane');
    lane.innerHTML = this.line.map((l, i) => `<div class="s-l${i ? '' : ' head'}" aria-hidden="${i ? 'true' : 'false'}">${esc(l.c)}</div>`).join('')
      + (head && this.hint && tutor.rhOn() ? `<div class="s-rh">${rhHTML(MORSE[head.c])}</div>` : '');
    this.place();
    // The figures: recent share right first go (the window for the next letter), the same since Start, letters cleared.
    const n = this.res.length;
    $('sFigs').textContent = this.cleared || this.sessN
      ? `${n >= S_SHARE_MIN ? Math.round(100 * this.good() / n) + '%' : '–'}   ${this.sessN >= S_SHARE_MIN ? `avg ${Math.round(100 * this.sessGood / this.sessN)}%   ` : ''}✓ ${this.cleared}` : '';
    const pct = Math.min(S_SPEED_MAX, Math.round(this.wpm() * 100 / (board.cfg.wpm || 20)));
    const sp = $('sSpeed');
    sp.hidden = !this.cleared;
    sp.querySelector('.band').style.cssText = `left:${100 * S_SPEED_LO / S_SPEED_MAX}%;width:${100 * (S_SPEED_HI - S_SPEED_LO) / S_SPEED_MAX}%`;
    const mk = sp.querySelector('.mark');
    mk.style.left = `calc(${100 * pct / S_SPEED_MAX}% - 3px)`;
    mk.classList.toggle('in', pct >= S_SPEED_LO && pct <= S_SPEED_HI);
    sp.title = `Your speed through the line, ${this.wpm()} wpm, is ${pct}% of the key's ${board.cfg.wpm} wpm. The lighter stretch (80–110%) is the range to hold.`;
    const pr = $('sProg');
    pr.hidden = !this.cleared || tutor.advance === 'manual' || tutor.level >= KOCH.length;
    const w = Math.min(Math.min(this.good(), 9) / 9, n / 10);
    pr.firstElementChild.style.width = `${100 * w}%`;
    pr.classList.toggle('held', !!this.holding());
    // Status: what's holding the next letter back, or the letters, and your speed.
    const hold = this.holding();
    $('tState').textContent = !this.cleared ? 'Send the letter at the head of the line. It clears and the next one is up.'
      : `${hold ? `Working on ${hold}` : `${tutor.level} letters`} · ${this.wpm()} wpm`;
    $('tState').className = 't-state' + (this.cleared ? '' : ' turn');
    // The note ("New letter", "Level up!") until something is sent; then what was sent for this letter.
    tutor.msg(this.sent.length ? `<span class="s-sent">${this.sent.map(esc).join(' ')}</span>` : this.note);
  },
};

function renderTarget(T, S, judged = false) {
  renderTarget.last = [T, S, judged];   // to redraw when the rhythm style changes
  const row = $('tTarget');
  const parts = [];
  T.forEach((c, i) => {
    if (i > 0) {
      const g = S && S[i] && S[i].gap >= 0 ? S[i].gap : null;
      const v = g === null ? null : gapVerdict(g);
      parts.push(`<div class="t-gap">${gaugeHTML(g, [], true)}<span>${g === null ? '3 dit gap' : `<b>${v.head}</b>`}</span></div>`);
    }
    const got = S && S[i] ? S[i].c : '';
    const cls = judged ? (got === c && S.length === T.length ? 'ok' : 'no') : '';
    parts.push(`<div class="t-letter ${cls}"><div class="big">${esc(c)}</div><div class="rh">${tutor.showsHint(c) ? rhHTML(MORSE[c]) : '&nbsp;'}</div>
      <div class="got">${got ? `you: ${esc(got)}` : '&nbsp;'}</div></div>`);
  });
  if (S && S.length > T.length) {
    parts.push(`<div class="t-letter no"><div class="big">&nbsp;</div><div class="rh">extra</div><div class="got">you: ${S.slice(T.length).map((s) => esc(s.c)).join(' ')}</div></div>`);
  }
  row.innerHTML = parts.join('');
}

function paceText() {
  const { up, fade } = TUTOR_PACES[tutor.pace];
  return `${up[0]} right in a row makes a letter learning, ${up[1]} more familiar, ${up[2]} more known.`
    + (fade ? ` After ${fade === 1 ? 'a day' : `${fade} days`} away from a letter, it drops back a stage.` : ' Breaks don\'t step letters back.');
}

// The line beside the last-10 dots: the score and what adds the next letter.
function scoreText(good) {
  const n = tutor.res.length, score = n ? `${good}/${n} right` : '';
  const join = (t) => (score ? `${score} · ${t}` : t);
  if (tutor.level >= KOCH.length) return join('all letters added');
  if (tutor.advance === 'manual') return join('change Level when you want the next letter');
  if (tutor.offered()) return join(`ready for ${KOCH[tutor.level]}`);
  const behind = tutor.behind();
  if (tutor.scoreMet() && behind.length) return join(`still to reach ${tutor.ready}: ${behind.join(' ')}`);
  const rule = '9 of 10 right' + (tutor.ready === 'score' ? '' : `, with every letter ${tutor.ready},`);
  return join(`${rule} ${tutor.advance === 'auto' ? 'adds' : 'offers'} the next letter`);
}

// The stream's line beside the score: what adds the next letter.
function streamScoreText() {
  if (tutor.level >= KOCH.length) return 'All letters added.';
  if (tutor.advance === 'manual') return 'Change Level when you want the next letter.';
  if (tutor.offered()) return `Ready for ${KOCH[tutor.level]}.`;
  const hold = tutor.st === 'stream' ? stream.holding() : '';
  if (hold && stream.weak(hold)) return `Working on ${hold}: it comes back often until it's right more often. Then the next letter can come in.`;
  if (hold) return `Still to reach ${tutor.ready}: ${tutor.behind().join(' ')}.`;
  return `9 of the last 10 letters right first go ${tutor.advance === 'auto' ? 'adds' : 'offers'} the next letter (the green bar).`;
}

function renderTutor() {
  if (typeof drill !== 'undefined' && $('dChips')) { renderDrill(); renderRef(); }
  const lv = $('tLevel');
  if (!lv.options.length) {
    for (let n = 2; n <= KOCH.length; n++) lv.add(new Option(`${n} · up to ${KOCH[n - 1]}`, n));
    for (let g = 1; g <= 5; g++) $('tGroup').add(new Option(g === 1 ? '1 letter' : `${g} letters`, g));
    for (const n of TUTOR_OPTS.streak) $('tStreak').add(new Option(n === 1 ? 'once' : `${n} in a row`, n));
    for (const s of TUTOR_OPTS.wait) $('tWait').add(new Option(s === 0 ? 'right away' : `${s} s`, s));
    for (const s of TUTOR_OPTS.exampleDelay) $('tExampleDelay').add(new Option(`${s} s`, s));
    for (const s of TUTOR_OPTS.hintDelay) $('tHintDelay').add(new Option(`${s} s`, s));
    for (const s of TUTOR_OPTS.missDelay) $('tMissDelay').add(new Option(`${s} s`, s));
  }
  lv.value = tutor.level;
  $('tGroup').value = tutor.group;
  $('tMiss').value = tutor.miss;
  $('tStreak').value = tutor.streak;
  $('tStreakLbl').hidden = tutor.miss !== 'drill';
  $('tWait').value = tutor.wait;
  $('tMissEx').value = tutor.missEx;
  $('tMissDelay').value = tutor.missDelay;
  $('tMissDelayLbl').hidden = tutor.missEx !== 'try';
  const smart = tutor.smart === 'on';
  $('tSmart').value = tutor.smart;
  $('tExample').value = tutor.example;
  $('tExample').hidden = $('tHints').hidden = smart;
  for (const el of document.querySelectorAll('.t-smartnote')) el.hidden = !smart;
  $('tExampleDelay').value = tutor.exampleDelay;
  $('tExampleDelayLbl').hidden = !smart && tutor.example !== 'delay';
  $('tHints').value = tutor.hints;
  $('tHintDelay').value = tutor.hintDelay;
  $('tHintDelayLbl').hidden = !smart && tutor.hints !== 'delay';
  $('tLetters').textContent = tutor.letters().join(' ');
  $('tStart').textContent = tutor.st === 'off' ? 'Start' : 'Stop';
  const inStream = tutor.mode === 'stream';
  $('tMode').value = tutor.mode;
  $('tGroupLbl').hidden = inStream;
  $('tTarget').hidden = inStream;
  $('tStream').hidden = !inStream;
  $('tDots').hidden = $('tDotsLbl').hidden = inStream;
  $('tReplay').textContent = inStream ? 'Hint' : 'Replay';
  $('tReplay').title = inStream ? 'Show the rhythm of the letter at the head (nothing is played in a stream)' : 'Play the example';
  if (inStream && tutor.st === 'stream') stream.render();
  else if (inStream && tutor.st === 'off') { $('sLane').innerHTML = ''; $('sFigs').textContent = ''; $('sSpeed').hidden = $('sProg').hidden = true; }
  const good = tutor.res.filter(Boolean).length;
  $('tDots').innerHTML = Array.from({ length: 10 }, (_, i) => {
    const r = tutor.res[i];
    return r === undefined ? '<i></i>' : r ? '<i class="ok" title="right">✓</i>' : '<i class="no" title="wrong">✕</i>';
  }).join('');
  $('tPace').value = tutor.pace;
  $('tPaceText').textContent = paceText();
  $('tAdvance').value = tutor.advance;
  $('tReady').value = tutor.ready;
  $('tReadyLbl').hidden = tutor.advance === 'manual';
  $('tScoreText').textContent = inStream ? streamScoreText() : scoreText(good);
  const nx = $('tNext');
  nx.hidden = !tutor.offered();
  if (!nx.hidden) nx.textContent = `Add ${KOCH[tutor.level]}`;

  const showStage = smart || (tutor.advance !== 'manual' && tutor.ready !== 'score');
  $('tGrid').innerHTML = KOCH.split('').map((c, i) => {
    const s = tutor.stats[c];
    const pct = s && s.n ? Math.round((100 * s.ok) / s.n) : null;
    return `<div class="lg ${i < tutor.level ? '' : 'locked'}"><div class="l">${esc(c)}</div><div class="r">${rhHTML(MORSE[c])}</div>
      <div class="meter"><i style="width:${pct ?? 0}%"></i></div>
      <div class="n">${pct === null ? (i < tutor.level ? 'not tried yet' : 'locked') : `${pct}% of ${s.n}`}</div>
      ${showStage && i < tutor.level ? `<div class="n stage s${tutor.stage(c)}">${TUTOR_STAGES[tutor.stage(c)].name}</div>` : ''}</div>`;
  }).join('');
}

function bindTutor() {
  $('tStart').addEventListener('click', () => (tutor.st === 'off' ? tutor.start() : tutor.stop()));
  $('tReplay').addEventListener('click', () => tutor.replay());
  $('tSkip').addEventListener('click', () => tutor.skip());
  $('tLevel').addEventListener('change', () => {
    tutor.level = +$('tLevel').value;
    tutor.res = [];
    tutor.readyAt = 0;
    tutor.save();
    if (tutor.st !== 'off') { clearTimeout(tutor.timer); tutor.start(); } else renderTutor();
  });
  $('tGroup').addEventListener('change', () => { tutor.group = +$('tGroup').value; tutor.save(); renderTutor(); });
  if (tutor.mode === 'stream') $('tState').textContent = 'Press Start. Letters flow past; send the one at the head.';
  $('tMode').addEventListener('change', () => {
    const running = tutor.st !== 'off';
    if (running) { tutor.clearTimers(); tutor.fix = null; conn.up && conn.t.send('s'); }
    tutor.mode = $('tMode').value;
    tutor.st = 'off';
    tutor.msg('');
    tutor.save();
    if (running) tutor.start();
    else { $('tState').textContent = tutor.mode === 'stream' ? 'Press Start. Letters flow past; send the one at the head.' : 'Press Start. The board plays a letter; then you send it back.'; renderTutor(); }
  });
  $('tOptions').addEventListener('click', () => openSettings('tutor'));
  $('tNext').addEventListener('click', () => tutor.addNext());
  const opt = (id, key, num) => $(id).addEventListener('change', () => {
    tutor[key] = num ? +$(id).value : $(id).value;
    if (key === 'miss' && tutor.miss !== 'drill') tutor.fix = null;
    if ((key === 'hints' || key === 'hintDelay' || key === 'smart') && tutor.st === 'listening') {   // apply to the letter on screen now
      tutor.armHint();
      renderTarget(tutor.target, tutor.sent);
    }
    if ((key === 'example' || key === 'exampleDelay' || key === 'smart') && tutor.st === 'listening' && !tutor.heard) {
      clearTimeout(tutor.exTimer);
      if (tutor.exampleMode() === 'delay') tutor.armExample();
    }
    tutor.save();
    renderTutor();
  });
  opt('tSmart', 'smart'); opt('tMiss', 'miss'); opt('tStreak', 'streak', true); opt('tWait', 'wait', true);
  opt('tExample', 'example'); opt('tExampleDelay', 'exampleDelay', true);
  opt('tHints', 'hints'); opt('tHintDelay', 'hintDelay', true);
  opt('tMissEx', 'missEx'); opt('tMissDelay', 'missDelay', true);
  opt('tPace', 'pace'); opt('tAdvance', 'advance'); opt('tReady', 'ready');
}

// ======================================================================
// History charts (small multiples, one series each) + table
// ======================================================================
function historyRows() {
  const all = loadSessions();
  if (session.data.letters || session.data.tutor.attempts) {
    const i = all.findIndex((s) => s.id === session.data.id);
    if (i >= 0) all[i] = session.data; else all.push(session.data);
  }
  return all.sort((a, b) => a.start - b.start);
}

function lineChart(cv, pts, opt) {
  const { ctx, w, h } = fitCanvas(cv);
  const C = { ink: cssVar('--ink'), ink2: cssVar('--ink2'), grid: cssVar('--grid'), axis: cssVar('--axis'),
    s1: cssVar('--series-board'), surface: cssVar('--surface') };
  ctx.clearRect(0, 0, w, h);
  const L = 38, R = w - 14, T = 12, B = h - 26;
  cv._pts = [];
  if (!pts.length) {
    ctx.fillStyle = C.ink2;
    ctx.font = '13px system-ui, sans-serif';
    ctx.textAlign = 'center';
    ctx.fillText('No sessions yet', (L + R) / 2, (T + B) / 2);
    return;
  }
  const lo = opt.min, hi = Math.max(opt.max, ...pts.map((p) => p.y));
  const X = (i) => (pts.length === 1 ? (L + R) / 2 : L + (i / (pts.length - 1)) * (R - L));
  const Y = (v) => B - ((v - lo) / (hi - lo)) * (B - T);

  ctx.font = '11.5px system-ui, sans-serif';
  ctx.textAlign = 'right';
  for (const t of opt.ticks) {
    const y = Math.round(Y(t)) + 0.5;
    ctx.strokeStyle = C.grid;
    ctx.beginPath(); ctx.moveTo(L, y); ctx.lineTo(R, y); ctx.stroke();
    ctx.fillStyle = C.ink2;
    ctx.fillText(opt.fmt(t), L - 6, y + 4);
  }
  if (opt.target !== undefined) {
    const y = Math.round(Y(opt.target)) + 0.5;
    ctx.strokeStyle = C.ink2;
    ctx.setLineDash([4, 3]);
    ctx.beginPath(); ctx.moveTo(L, y); ctx.lineTo(R, y); ctx.stroke();
    ctx.setLineDash([]);
    ctx.textAlign = 'left';
    ctx.fillStyle = C.ink2;
    ctx.fillText('target', L + 4, y - 5);
  }
  ctx.strokeStyle = C.axis;
  ctx.beginPath(); ctx.moveTo(L, B + 0.5); ctx.lineTo(R, B + 0.5); ctx.stroke();

  // x labels: first and last date
  ctx.fillStyle = C.ink2;
  ctx.textAlign = 'left';
  ctx.fillText(pts[0].label, L, B + 17);
  if (pts.length > 1) { ctx.textAlign = 'right'; ctx.fillText(pts[pts.length - 1].label, R, B + 17); }

  ctx.strokeStyle = C.s1;
  ctx.lineWidth = 2;
  ctx.lineJoin = 'round';
  ctx.beginPath();
  pts.forEach((p, i) => (i ? ctx.lineTo(X(i), Y(p.y)) : ctx.moveTo(X(i), Y(p.y))));
  ctx.stroke();
  ctx.lineWidth = 1;
  pts.forEach((p, i) => {
    ctx.fillStyle = C.surface;
    ctx.beginPath(); ctx.arc(X(i), Y(p.y), 5, 0, 7); ctx.fill();
    ctx.fillStyle = C.s1;
    ctx.beginPath(); ctx.arc(X(i), Y(p.y), 4, 0, 7); ctx.fill();
    cv._pts.push({ x: X(i), y: Y(p.y), p });
  });
  cv._geom = { T, B };
  cv._fmt = opt.fmt;
}

function bindLineHover(cv) {
  const tip = cv.parentElement.querySelector('.tip');
  cv.addEventListener('mousemove', (e) => {
    if (!cv._pts || !cv._pts.length) return;
    const r = cv.getBoundingClientRect();
    const x = e.clientX - r.left;
    let best = cv._pts[0];
    for (const q of cv._pts) if (Math.abs(q.x - x) < Math.abs(best.x - x)) best = q;
    const ctx = cv.getContext('2d');
    lineChart(cv, cv._last.pts, cv._last.opt);  // redraw, then crosshair
    ctx.strokeStyle = cssVar('--axis');
    ctx.beginPath(); ctx.moveTo(best.x + 0.5, cv._geom.T); ctx.lineTo(best.x + 0.5, cv._geom.B); ctx.stroke();
    showTip(tip, `${best.p.full}<br><b>${cv._fmt(best.p.y)}</b>${best.p.extra ? ` · ${best.p.extra}` : ''}`, best.x, best.y);
  });
  cv.addEventListener('mouseleave', () => { tip.style.display = 'none'; if (cv._last) lineChart(cv, cv._last.pts, cv._last.opt); });
}

function drawLine(id, pts, opt) {
  const cv = $(id);
  cv._last = { pts, opt };
  lineChart(cv, pts, opt);
}

function renderHistory() {
  if (!$('tab-history').classList.contains('on')) return;
  const rows = historyRows();
  const day = (t) => new Date(t).toLocaleDateString(undefined, { month: 'short', day: 'numeric' });
  const full = (t) => new Date(t).toLocaleString(undefined, { month: 'short', day: 'numeric', hour: 'numeric', minute: '2-digit' });

  const sending = rows.map((s) => ({ s, st: sessionStats(s) })).filter((r) => r.st.n >= 10);
  drawLine('hGap', sending.map(({ s, st }) => ({ y: st.median, label: day(s.start), full: full(s.start), extra: `${st.n} gaps` })),
    { min: 0, max: 5, ticks: [0, 1, 2, 3, 4, 5], fmt: (v) => v.toFixed(1), target: 3 });
  drawLine('hRushed', sending.map(({ s, st }) => ({ y: st.onTarget, label: day(s.start), full: full(s.start), extra: `${Math.round(st.rushed)}% rushed · ${Math.round(st.long)}% long` })),
    { min: 0, max: 100, ticks: [0, 25, 50, 75, 100], fmt: (v) => Math.round(v) + '%' });
  const tutored = rows.filter((s) => s.tutor && s.tutor.attempts >= 3);
  drawLine('hTutor', tutored.map((s) => ({ y: (100 * s.tutor.right) / s.tutor.attempts, label: day(s.start), full: full(s.start), extra: `${s.tutor.right}/${s.tutor.attempts}` })),
    { min: 0, max: 100, ticks: [0, 25, 50, 75, 100], fmt: (v) => Math.round(v) + '%' });
  drawLine('hLevel', tutored.filter((s) => s.tutor.level).map((s) => ({ y: s.tutor.level, label: day(s.start), full: full(s.start), extra: `up to ${KOCH[s.tutor.level - 1]}` })),
    { min: 0, max: 10, ticks: [0, 5, 10, 15, 20, 25, 30, 35, 40].filter((t) => t <= Math.max(10, tutor.level + 2)), fmt: (v) => String(Math.round(v)) });

  const tb = $('hTable').querySelector('tbody');
  if (!rows.length) { tb.innerHTML = '<tr><td colspan="9" class="empty">No sessions yet. Send some letters or run the tutor.</td></tr>'; return; }
  tb.innerHTML = rows.slice().reverse().map((s) => {
    const st = sessionStats(s);
    const mins = Math.max(1, Math.round((s.end - s.start) / 60000));
    return `<tr><td>${full(s.start)}</td><td>${mins} min</td><td class="num">${s.letters}</td>
      <td class="num">${st.median === null ? '–' : st.median.toFixed(1)}</td>
      <td class="num">${st.onTarget === null ? '–' : Math.round(st.onTarget) + '%'}</td>
      <td class="num">${s.merged}</td>
      <td class="num">${s.drill && s.drill.attempts ? `${s.drill.right}/${s.drill.attempts}` : '–'}</td>
      <td class="num">${s.tutor.attempts ? `${s.tutor.right}/${s.tutor.attempts}` : '–'}</td>
      <td class="num">${s.tutor.level ?? '–'}</td></tr>`;
  }).join('');
}

function bindHistory() {
  ['hGap', 'hRushed', 'hTutor', 'hLevel'].forEach((id) => bindLineHover($(id)));
  $('btnExport').addEventListener('click', () => {
    session.save();
    const blob = new Blob([JSON.stringify({ sessions: loadSessions(), tutor: JSON.parse(localStorage.getItem(TSTORE) || '{}') }, null, 1)], { type: 'application/json' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = `cw-trainer-history-${new Date().toISOString().slice(0, 10)}.json`;
    a.click();
  });
  $('btnClear').addEventListener('click', () => {
    if (!confirm('Delete all saved sessions? Your tutor level and letter stats are kept.')) return;
    if (practice.pending) { clearTimeout(practice.pending.timer); practice.pending = null; }
    localStorage.removeItem(STORE);
    session.begin();
    renderTiles(); drawHist(); renderGauge(); renderHistory();
  });
  $('btnClearPractice').addEventListener('click', () => practice.clear());
  $('btnJust').addEventListener('click', () => practice.setCounting(!practice.counting));
}

// ======================================================================
// Boot
// ======================================================================
// The open tab is in the address bar (#tutor, #history; Practice has none), so a refresh keeps it.
function showTab(name) {
  const b = document.querySelector(`.tabs button[data-tab="${name}"]`) || document.querySelector('.tabs button[data-tab]');
  name = b.dataset.tab;
  document.querySelectorAll('.tabs button[data-tab]').forEach((x) => x.classList.toggle('on', x === b));
  document.querySelectorAll('.tab').forEach((t) => t.classList.toggle('on', t.id === 'tab-' + name));
  // Live timing is one card: on the Tutor tab it sits above Your letters, and it folds separately there.
  const tc = $('timingCard');
  if (name === 'tutor') { $('tLettersCard').before(tc); tc.dataset.fold = 'tTiming'; } else { $('tiles').before(tc); tc.dataset.fold = 'timing'; }
  applyFolds();
  const hash = name === 'practice' ? '' : '#' + name;
  if (location.hash !== hash) history.replaceState(null, '', location.pathname + location.search + hash);
  drawHist(); renderTutor(); renderHistory();
}
function bindTabs() {
  document.querySelectorAll('.tabs button[data-tab]').forEach((b) => b.addEventListener('click', () => showTab(b.dataset.tab)));
  addEventListener('hashchange', () => showTab(location.hash.slice(1)));
}

function frame() {
  drawStrip();
  tutor.tick();
  stream.frame(performance.now());
  requestAnimationFrame(frame);
}

function boot() {
  session.begin();
  tutor.load();
  bindTabs(); bindSettings(); bindHistHover(); bindStripHover(); bindTutor(); bindDrill(); bindRef(); bindHelp(); bindHistory(); bindSelfTest(); bindDiagnostics();
  bindFolds();
  if (location.hash) showTab(location.hash.slice(1));
  showVersion(); showCfg(); renderTiles(); drawHist(); renderGauge(); renderKeying(); renderTutor();
  $('btnBridge').addEventListener('click', () => connectWith(BridgeTransport));
  $('btnSerial').addEventListener('click', () => connectWith(SerialTransport));
  $('btnBle').addEventListener('click', () => connectWith(BleTransport));
  window.addEventListener('resize', () => { drawHist(); renderHistory(); });
  matchMedia('(prefers-color-scheme: dark)').addEventListener('change', () => { drawHist(); renderHistory(); });
  setInterval(() => session.save(), 5000);
  window.addEventListener('beforeunload', () => { session.save(); practice.commit(); });
  requestAnimationFrame(frame);
  // The bridge (web/serve.py) only ever serves on this computer. Hosted copies (k0jin.com)
  // hide its button and use Web Serial or Bluetooth instead.
  const local = ['localhost', '127.0.0.1', '[::1]'].includes(location.hostname);
  $('btnBridge').hidden = !local;
  if (local && location.protocol.startsWith('http')) connectWith(BridgeTransport);  // served by the bridge
}

boot();
