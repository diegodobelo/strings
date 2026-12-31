// The chords of the page: shapes for any root and kind, their names, and ready-made sets of eight.
// Frets go from the 6th string to the 1st; -1 = not played.
const ROOTS = ['C', 'C#', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'G#', 'A', 'Bb', 'B'];
const KINDS = {                                            // tones above the root; the shape with the root on the 6th string, and on the 5th
  '': [[0, 4, 7], [0, 2, 2, 1, 0, 0], [-1, 0, 2, 2, 2, 0]],
  m: [[0, 3, 7], [0, 2, 2, 0, 0, 0], [-1, 0, 2, 2, 1, 0]],
  7: [[0, 4, 7, 10], [0, 2, 0, 1, 0, 0], [-1, 0, 2, 0, 2, 0]],
  m7: [[0, 3, 7, 10], [0, 2, 0, 0, 0, 0], [-1, 0, 2, 0, 1, 0]],
  maj7: [[0, 4, 7, 11], [0, 2, 1, 1, 0, 0], [-1, 0, 2, 1, 2, 0]],
  sus2: [[0, 2, 7], null, [-1, 0, 2, 2, 0, 0]],
  sus4: [[0, 5, 7], [0, 2, 2, 2, 0, 0], [-1, 0, 2, 2, 3, 0]],
  dim: [[0, 3, 6], null, [-1, 0, 1, 2, 1, -1]],
  m7b5: [[0, 3, 6, 10], null, [-1, 0, 1, 0, 1, -1]],
  dim7: [[0, 3, 6, 9], null, null],                        // every one of them is in OPEN_SHAPES
  aug: [[0, 4, 8], null, [-1, 0, 3, 2, 2, -1]],
  'm(maj7)': [[0, 3, 7, 11], [0, 2, 1, 0, 0, 0], [-1, 0, 2, 1, 1, 0]],
  'maj7#5': [[0, 4, 8, 11], [0, -1, 1, 1, 1, -1], [-1, 0, 3, 1, 2, -1]],
  5: [[0, 7], [0, 2, 2, -1, -1, -1], [-1, 0, 2, 2, -1, -1]],
};
const KIND_ORDER = ['', 'm', '7', 'm7', 'maj7', 'sus2', 'sus4', 'dim', 'm7b5', 'dim7', 'aug', 'm(maj7)', 'maj7#5', '5'];
const OPEN_SHAPES = {                                      // the ones every guitarist plays another way
  C: 'x32010', D: 'xx0232', G: '320003', Dm: 'xx0231', C7: 'x32310', D7: 'xx0212', G7: '320001', B7: 'x21202', Cmaj7: 'x32000', Dmaj7: 'xx0222',
  Gmaj7: '320002', Fmaj7: 'xx3210', Dm7: 'xx0211', Dsus2: 'xx0230', Dsus4: 'xx0233', Gsus4: '330013', D5: 'xx023x',
  Caug: 'x32110', Daug: 'xx0332', Eaug: '032110', Faug: 'xx3221', 'F#aug': 'xx4332', Gaug: '321003', 'G#aug': 'xx6554', 'Dm(maj7)': 'xx0221', 'Cmaj7#5': 'x32100', 'Dmaj7#5': 'xx0322',
  Em7b5: '010030', Fm7b5: '1x110x', 'F#m7b5': '2x221x', Gm7b5: '3x332x', 'G#m7b5': '4x443x',
  Adim7: 'x01212', Bbdim7: 'x1202x', Bdim7: 'x2313x', Cdim7: 'x3424x', 'C#dim7': 'x4535x', Ddim7: 'xx0101', Ebdim7: 'xx1212', Edim7: 'xx2323', Fdim7: 'xx3434', 'F#dim7': 'xx4545', Gdim7: 'xx5656', 'G#dim7': 'xx6767',
};
// Fingers of the fretting hand, 1 = index, for the same shapes. With the root on the 6th string: open, barred; on the 5th: open, barred.
const FINGERS = {
  '': ['023100', '134211', '-01230', '-12341'], m: ['023000', '134111', '-02310', '-13421'], 7: ['020100', '131211', '-02030', '-13141'], m7: ['020000', '131111', '-02010', '-13121'],
  maj7: ['031200', '142311', '-02130', '-13241'], sus2: [, , '-01200', '-13411'], sus4: ['023400', '123411', '-01240', '-12341'], dim: [, , '-0132-', '-1243-'], m7b5: [, , '-0102-', '-1324-'],
  aug: [, , '-0312-', '-1423-'], 'm(maj7)': ['021000', '132111', '-03120', '-14231'], 'maj7#5': ['0-123-', '1-234-', '-0312-', '-1423-'], 5: ['012---', '134---', '-012--', '-134--'],
};
const OPEN_FINGERS = {
  C: '-32010', D: '--0132', G: '210003', Dm: '--0231', C7: '-32410', D7: '--0213', G7: '320001', B7: '-21304', Cmaj7: '-32000', Dmaj7: '--0123',
  Gmaj7: '320001', Fmaj7: '--3210', Dm7: '--0211', Dsus2: '--0130', Dsus4: '--0134', Gsus4: '230014', D5: '--013-',
  Caug: '-32110', Daug: '--0231', Eaug: '032110', Faug: '--4231', 'F#aug': '--4231', Gaug: '321004', 'G#aug': '--4231', 'Dm(maj7)': '--0231', 'Cmaj7#5': '-32100', 'Dmaj7#5': '--0312',
  Em7b5: '010040', Fm7b5: '1-230-', 'F#m7b5': '2-341-', Gm7b5: '2-341-', 'G#m7b5': '2-341-',
  Adim7: '-01324', Bbdim7: '-1203-', Bdim7: '-2314-', Cdim7: '-2314-', 'C#dim7': '-2314-', Ddim7: '--0102', Ebdim7: '--1324', Edim7: '--1324', Fdim7: '--1324', 'F#dim7': '--1324', Gdim7: '--1324', 'G#dim7': '--1324',
};
// 'Dbm7' is 'Db' and 'm7'; Db and C# are the same pitch, 1.
const splitName = name => { const n = /^.[#b]/.test(name) ? 2 : 1; return [name.slice(0, n), name.slice(n)]; };
const pitchOf = note => ([0, 2, 4, 5, 7, 9, 11]['CDEFGAB'.indexOf(note[0])] + (note[1] === '#' ? 1 : note[1] === 'b' ? 11 : 0)) % 12;
const STRING_NOTES = [4, 9, 2, 7, 11, 4];                  // counted from C
function chordShape(root, kind) {
  const open = OPEN_SHAPES[ROOTS[root] + kind];
  if (open) return [...open].map(c => c === 'x' ? -1 : +c);
  const [, six, five] = KINDS[kind], a = (root + 8) % 12, b = (root + 3) % 12, up = (s, n) => s.map(f => f < 0 ? f : f + n);
  return six && a <= b ? up(six, a) : up(five, b);
}
function chordFingers(root, kind) {
  const a = (root + 8) % 12, b = (root + 3) % 12, six = KINDS[kind][1] && a <= b;
  return OPEN_FINGERS[ROOTS[root] + kind] || FINGERS[kind][six ? (a ? 1 : 0) : b ? 3 : 2];
}
// A chord box as an SVG: strings from the 6th on the left, four frets, and where they start when that is not the nut.
function chordBox(frets, fingers) {
  const X = s => 22 + 12 * s, high = Math.max(...frets), first = high <= 4 ? 1 : Math.min(...frets.filter(f => f > 0)), Y = f => 16 + 17 * (f - first) + 8.5;
  let d = '';
  for (let s = 0; s < 6; ++s) d += `<path d="M${X(s)} 16v68"/>`;
  for (let f = 0; f <= 4; ++f) d += `<path d="M22 ${16 + 17 * f}h60"/>`;
  d += first === 1 ? '<path class="nut" d="M21 15h62"/>' : `<text class="at" x="7" y="${Y(first) + 3.5}">${first}</text>`;
  const bar = [0, 1, 2, 3, 4, 5].filter(s => fingers[s] === '1');
  if (bar.length > 1) d += `<path class="bar" d="M${X(bar[0])} ${Y(frets[bar[0]])}H${X(bar.at(-1))}"/>`;
  frets.forEach((f, s) => {
    if (f <= 0) d += f < 0 ? `<text class="off" x="${X(s)}" y="11">×</text>` : `<circle class="open" cx="${X(s)}" cy="7" r="3"/>`;
    else if (bar.length < 2 || fingers[s] !== '1' || s === bar[0]) d += `<circle class="dot" cx="${X(s)}" cy="${Y(f)}" r="5.8"/><text class="num" x="${X(s)}" y="${Y(f) + 3}">${fingers[s]}</text>`;
  });
  return `<svg viewBox="2 0 90 88" aria-hidden="true">${d}</svg>`;
}
// The notes as they are written in this chord: each tone has its own letter, so C minor has Eb and not D#. letters: the names from C to B.
function spell(rootName, kind, letters) {
  const LETTER = 'CDEFGAB', NATURAL = [0, 2, 4, 5, 7, 9, 11], step = { 0: 0, 2: 1, 3: 2, 4: 2, 5: 3, 6: 4, 7: 4, 8: 4, 9: 6, 10: 6, 11: 6 }, from = LETTER.indexOf(rootName[0]), root = pitchOf(rootName);
  return KINDS[kind][0].map(t => {
    const l = (from + step[t]) % 7, off = (root + t - NATURAL[l] + 18) % 12 - 6;
    return letters[l] + (off < 0 ? 'b' : '#').repeat(Math.abs(off));
  });
}
function chordNamed(name) {
  const [rootName, kind] = splitName(name);
  return { name, frets: chordShape(pitchOf(rootName), kind) };
}
// The name of any shape, or '' if it has none here. A bass that is not the root goes after a slash. Four-note
// chords are often played without the fifth.
function nameChord(frets) {
  const notes = frets.map((f, i) => f < 0 ? -1 : (STRING_NOTES[i] + f) % 12).filter(n => n >= 0), all = new Set(notes);
  for (const root of new Set(notes)) for (const [kind, [tones]] of Object.entries(KINDS))     // the bass comes first
    if ([...all].every(n => tones.includes((n - root + 12) % 12)) && tones.every(t => all.has((root + t) % 12) || (t === 7 && tones.length > 3)))
      return ROOTS[root] + kind + (root === notes[0] ? '' : '/' + ROOTS[notes[0]]);
  return '';
}
const SETS = {
  start: 'Em G C D Am E A F', C: 'C Dm Em F G G7 Am E7', G: 'G Am Bm C D D7 Em F', D: 'D Em F#m G A A7 Bm B7', A: 'A Bm C#m D E E7 F#m G',
  E: 'E F#m G#m A B B7 C#m D', F: 'F Gm Am Bb C C7 Dm D7', blues: 'A7 D7 E7 G7 C7 B7 Am7 Em7',
};
