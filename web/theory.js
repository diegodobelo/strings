// The chords of a key: its degrees, what can stand in for them, and what it borrows from the modes with the same tonic.
// A place in the key is [step, tone]: step 0 to 6 gives the letter, tone 0 to 11 the semitones above the tonic.
const TONICS = {                                           // the usual name of each key
  major: ['C', 'Db', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'Ab', 'A', 'Bb', 'B'], minor: ['C', 'C#', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'G#', 'A', 'Bb', 'B'],
};
const MODES = {
  ionian: [0, 2, 4, 5, 7, 9, 11], dorian: [0, 2, 3, 5, 7, 9, 10], phrygian: [0, 1, 3, 5, 7, 8, 10], lydian: [0, 2, 4, 6, 7, 9, 11],
  mixolydian: [0, 2, 4, 5, 7, 9, 10], aeolian: [0, 2, 3, 5, 7, 8, 10],
};
const BORROW = { major: ['aeolian', 'dorian', 'mixolydian', 'lydian', 'phrygian'], minor: ['ionian', 'dorian', 'phrygian'] };
const ROLES = { major: 'TSTSDTD', minor: 'TSTSDSS' };      // tonic, subdominant, dominant
const NUMERALS = ['I', 'II', 'III', 'IV', 'V', 'VI', 'VII'];

// The note at a place of the key. Two sharps or flats are right on paper but nobody wants to read them on a chord.
function noteAt(tonic, step, tone) {
  const l = ('CDEFGAB'.indexOf(tonic[0]) + step) % 7, pitch = (pitchOf(tonic) + tone) % 12, off = (pitch - MODES.ionian[l] + 18) % 12 - 6;
  return Math.abs(off) > 1 ? ROOTS[pitch] : 'CDEFGAB'[l] + (off < 0 ? 'b' : off > 0 ? '#' : '');
}
// The chord that a scale builds on one of its steps, by skipping every other note.
function kindOn(scale, step, sevenths) {
  const up = n => (scale[(step + n) % 7] - scale[step] + 12) % 12, tones = [0, up(2), up(4)]; if (sevenths) tones.push(up(6));
  return KIND_ORDER.find(k => KINDS[k][0].join() === tones.join());
}
function numeral(step, tone, kind, classic) {
  const off = (tone - MODES.ionian[step] + 18) % 12 - 6, sign = off < 0 ? 'b' : off > 0 ? '#' : '';
  if (!classic) return sign + NUMERALS[step] + kind;       // IIm7, as Brazilian books write it
  const small = KINDS[kind][0][1] === 3;                   // ii7
  return sign + (small ? NUMERALS[step].toLowerCase() : NUMERALS[step]) + ({ m: '', m7: '7', dim: '°', m7b5: 'ø7', dim7: '°7' }[kind] ?? kind);
}
// Every chord comes as { name, step, tone, kind } and what the page says under it: role, or instead/toward with the name of another chord.
function harmony(root, mode, sevenths) {
  const tonic = TONICS[mode][root], scale = MODES[mode === 'major' ? 'ionian' : 'aeolian'];
  const own = scale.map((t, i) => noteAt(tonic, i, t)), plain = n => own.includes(n) ? n : { Fb: 'E', Cb: 'B' }[n] ?? n;   // E7 and not Fb7, unless the key has an Fb
  const at = (step, tone, kind, more) => ({ step: step % 7, tone: tone % 12, kind, name: plain(noteAt(tonic, step % 7, tone % 12)) + kind, ...more });
  const on = (modeScale, step) => at(step, modeScale[step], kindOn(modeScale, step, sevenths));
  const degrees = scale.map((_, i) => ({ ...on(scale, i), role: ROLES[mode][i] })), V7 = at(4, 7, '7'), seventh = sevenths ? 'dim7' : 'dim';
  // In a minor key the leading note comes from the harmonic scale, and the raised sixth from the melodic one.
  const raised = mode === 'major' ? [] : [at(4, 7, sevenths ? '7' : '', { role: 'D' }), at(6, 11, seventh, { role: 'D' }), at(3, 5, sevenths ? '7' : '', { role: 'S' }), at(1, 2, sevenths ? 'm7' : 'm', { role: 'S' })];
  const pairs = mode === 'major' ? [[2, 0], [5, 0], [1, 3], [6, 4]] : [[2, 0], [1, 3], [5, 3], [6, 3]];
  const swaps = pairs.map(([a, b]) => ({ ...degrees[a], role: undefined, instead: degrees[b].name }));
  if (mode === 'minor') swaps.push({ ...raised[1], role: undefined, instead: V7.name });
  swaps.push(at(1, 1, '7', { instead: V7.name, label: 'subV7' }));
  const toward = [];
  degrees.forEach((d, i) => {
    if (!i || KINDS[d.kind][0][2] === 6) return;           // the tonic has its own dominant, and a diminished chord is no place to rest
    const dominant = at(d.step + 4, d.tone + 7, '7', { toward: d.name, target: d });
    toward.push(dominant, at(d.step + 1, d.tone + 1, '7', { instead: dominant.name, target: d, sub: true }));
  });
  const seen = new Set([...degrees, ...raised].map(c => c.name)), borrowed = [];
  for (const m of BORROW[mode]) {
    const chords = MODES[m].map((_, i) => on(MODES[m], i)).filter(c => !seen.has(c.name)); chords.forEach(c => seen.add(c.name));
    if (chords.length) borrowed.push({ mode: m, chords });
  }
  const other = mode === 'major' ? [5, 9] : [2, 3];
  return { tonic, scale: own, relative: noteAt(tonic, ...other), degrees, raised, swaps, toward, borrowed, V7 };
}
