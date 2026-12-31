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
  5: [[0, 7], [0, 2, 2, -1, -1, -1], [-1, 0, 2, 2, -1, -1]],
};
const KIND_ORDER = ['', 'm', '7', 'm7', 'maj7', 'sus2', 'sus4', 'dim', '5'];
const OPEN_SHAPES = {                                      // the ones every guitarist plays another way
  C: 'x32010', D: 'xx0232', G: '320003', Dm: 'xx0231', C7: 'x32310', D7: 'xx0212', G7: '320001', B7: 'x21202', Cmaj7: 'x32000', Dmaj7: 'xx0222',
  Gmaj7: '320002', Fmaj7: 'xx3210', Dm7: 'xx0211', Dsus2: 'xx0230', Dsus4: 'xx0233', Gsus4: '330013', D5: 'xx023x',
};
const STRING_NOTES = [4, 9, 2, 7, 11, 4];                  // counted from C
function chordShape(root, kind) {
  const open = OPEN_SHAPES[ROOTS[root] + kind];
  if (open) return [...open].map(c => c === 'x' ? -1 : +c);
  const [, six, five] = KINDS[kind], a = (root + 8) % 12, b = (root + 3) % 12, up = (s, n) => s.map(f => f < 0 ? f : f + n);
  return six && a <= b ? up(six, a) : up(five, b);
}
function chordNamed(name) {
  const root = ROOTS.indexOf(name.slice(0, /^.[#b]/.test(name) ? 2 : 1)), kind = name.slice(ROOTS[root].length);
  return { name, frets: chordShape(root, kind) };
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
