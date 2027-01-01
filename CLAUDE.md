# Strings: project notes

Read this first when starting a new session. `README.md` is for people who use the program;
this file is for whoever continues the work.

## What it is

Acoustic and electric guitars simulated live in the terminal, in C++17, with no audio samples and
no third-party libraries. Everything is in `strings.cpp`, except the browser version, in `web/`. It grew out of
[Firing Order](https://github.com/Meenic/firing-order), by Meenic, a separate project that must not be changed from here.

**Goal:** more real guitars, electric and acoustic. Take recordings of single notes, work out the
parameters from them, simulate the same notes and compare. Nobody on the project has an instrument
to record, so the recordings must be public and their licence must allow this use.

**State:** version 1.17.0 is published at https://github.com/diegodobelo/strings, with thirteen guitars.
Six were fitted to recordings:

| Guitar | Recordings | Average difference on unseen notes |
|---|---|---|
| Measured Three (Stratocaster) | [EGFxSet](https://zenodo.org/records/7044411), CC BY 4.0, credit required | 4.5 dB (5.2 for its version in 1.4.0; 6.8 for Single-coil Three, by an older measure) |
| Measured Acoustic | [Meta Steel Guitar](https://github.com/facebookincubator/Meta-open-sound), CC0 | 6.2 dB (9.8 for Acoustic) |
| Measured Nylon | Meta Nylon Guitar, same place, CC0 | 5.1 dB (11.7 for Measured Acoustic; 7.3 between two real takes) |
| Measured Horns (2005 Gibson SG Standard) | [EG-IPT](https://zenodo.org/records/15205644), direct signal, CC BY 4.0, credit required | 4.0 dB (7.7 for Humbucker Classic) |
| Measured Flats (Ibanez PF300, flat-wound strings) | [Guitar-TECHS](https://zenodo.org/records/14963133), player 1, direct signal, bridge pickup only, CC BY 4.0, credit required | 3.6 dB (7.9 for Humbucker Classic, 6.3 for Measured Horns) |
| Measured Rosewood (2017 Martin HD-28) | [Discord SFZ GM Bank](https://github.com/sfzinstruments/Discord-SFZ-GM-Bank), by Jeff Learman, CC0 | 5.0 dB (8.5 for Measured Acoustic) |

Measured Three was fitted again in 1.5.0, with a hand that stays put and a string that fades in two stages: closer in 142 of 180
unseen notes. The user listened to three fits and found the last one the closest.

The user listened to Measured Horns and could not tell it from the real one.

Since 1.7.0 the strings make each other ring, through the bridge, on every guitar (`sympathy`, 0.002). The user could not tell with from
without on Measured Three, asked for it on all of them and liked the result. Strings at rest are damped with the palm, and open again on the
next clean note 0.5 s after they were stopped.

Since 1.8.0 bends, vibrato, slides (live keys `[` and `]`) and palm damping follow what was measured on the SG (EG-IPT, bridge pickup), on every
guitar. The user tried it and said it worked.

Since 1.9.0 there are hammer-ons and pull-offs (`;`) and natural harmonics (`.`), fitted to the same recordings. The user
said the harmonics sound as they imagined and liked the solo better with them. They then asked for a new solo, more rock, with every technique: `solo()`
was written again (126 beats a minute, 36 s, `wav/pilot/24_*`), and the user approved it for publishing. `sy/raw/solonotes.cpp` checks the pitch of each note.

Since 1.10.0 there are two pieces for the nylon guitar on the key `/`: Greensleeves (our own arrangement; the user said it was very good)
and Carcassi's study op. 60 no. 3 (notes from a public-domain Mutopia score); the user approved both. The user found Measured Nylon too quiet: the live volume of the
acoustics now follows the mean level of a chord, not its peak, which gave the nylon 5 dB. Against the recordings, our low G was 10 dB too loud, because the
resonance of the air sat exactly on it: it moved from 98.1 to 95.0 Hz (`ny/boom.py`, `ny/airfit.py`), with the same error on unseen notes (5.3 dB).
`nylon_in.py` still writes 98.1, and knows nothing of `wear` and `mark`: do not run it again.

Since 1.11.0 Albeniz's Rumores de la Caleta (public-domain Mutopia piano score) is the third piece on `/`, arranged for guitar here
(`rumores()`, `CALETA`, 3 min 54 s). The sung bars and the call at bar 72 are an octave lower: at the 17th fret the nylon was 15 dB too quiet. Bar 5 follows
bar 101, because the score seems to have a slip there. The user heard it and asked to publish it.

Since 1.12.0 Measured Nylon fades faster up the neck (`wear`) and the place of the finger only weakens
harmonics (`mark` 0.7). Error on unseen notes 5.32 to 5.13 dB, on fitted ones 5.49 to 5.03. The user compared both with the real one and found the new one closer.
In `rumores()` the last note of the dance now stops when the next one is a step away on another string.

Since 1.13.0 a third press of `.` plays pinch harmonics (`Way::Pinch`, `PINCH`), fitted to player 1 of
[Guitar-TECHS](https://zenodo.org/records/14963133) (CC BY 4.0, credit required): an Ibanez PF300, bridge pickup, direct signal. The user said the squeal is convincing. A second press of `.` plays artificial harmonics (`Way::Octave`, `OCTAVE`), on every guitar.
The user said they sound real. Two long notes of the solo are pinched (10.3 and 30.1 s); the user asked to publish it.

Since 1.14.0 there is a twelfth guitar, Measured Flats, and a drop-down list of guitars (Backspace, `List`, `guitarList()`), which ended the
limit of 12. The user compared Measured Flats with the real one and said it sounds identical, and said the list is good.

Since 1.15.0 there are tremolo and trills (`\`, `Repeat`, `TREMOLO`, `TRILL`), on every guitar, for as long as the key of the note is held. The user liked
the trills; they found the gaps of the first tremolo wrong and some notes too open. It was fitted again, and they said it is closer to the real one now. The demos are the same as in 1.14.0. The browser version does not have them yet.

Since 1.16.0 there is a thirteenth guitar, Measured Rosewood, fitted to the 15 notes of a 2017 Martin HD-28 by Jeff Learman
([Discord SFZ GM Bank](https://github.com/sfzinstruments/Discord-SFZ-GM-Bank), CC0). 5.0 dB on unseen notes, 8.5 for Measured Acoustic by the same measure. The user heard the first
version (`wav/pilot/35_*`) and found it a little different, without knowing why. The second one (`36_*`) has wavering harmonics and a spread attack; the user heard it and asked to publish it.

Since 1.17.0 there is a fourth amplifier, "measured" (`measuredAmp()`, `MEASURED_AMP`), from the same EG-IPT notes through an EVH 5150 III 50 W 6L6, controls flat,
Mesa 4x12" with Celestion V30, SM57 at 2.5 cm. The user said it sounds like the real one (`wav/pilot/37_*`). The browser version has it too.

The guitars were measured in different ways, so do not compare them with each other.

## Working rules

- Code, comments, commits and repository documents in English. Talk to the user in Portuguese.
- Commit, push and publish only when the user asks. Until then, work on a branch.
- Never publish the recordings, only the numbers. Credit the source in `strings.cpp` and `README.md`.
- Let the user listen before calling a guitar done. Their ear found what the averages missed: a muffled
  tone, a loudness difference and a note that never stopped ringing.
- The user may have `strings.exe` open, which blocks the build. Do not close it; build in another folder.
- The screen must fit 80 x 24; it uses 22 rows. The list of guitars shows 12 at a time and scrolls. A guitar's name has at most 18 characters, or `testList` fails.
- `README.md` says who made what: keep its guitar table, its credits and "Not there yet" up to date.

## How the sound is made

Simulation runs at 192 kHz and comes out at 48 kHz.

1. `String`: two `Loop`s, one per direction of swing. A loop is a delay of one round trip, with loss
   filters, `Stiffness` (all-pass filters) and, on the measured acoustic, `Drain`.
2. `StringSpec`: frequency, stiffness, `t60` (fade in the lows), `t60hi` (at 5 kHz), `mid` (extra loss
   above 900 Hz) and `bright` (of the pluck).
3. Electric: `Pickup` positions and `Position` (levels and coil peak), then `Amp`. Acoustic: `Body`,
   resonances in parallel. Then `Room`.
4. `guitars()` holds every number. `solo()`, `greensleeves()`, `study()`, `rumores()`, `song()` and `riff()` hold the music. `runLive()` is the live program.

## What the recordings taught

- **The picking hand stays put**, about 13 cm from the bridge on the acoustic, whatever the fret
  (`still = true`). The nylon does the same, at 15 cm. The other seven guitars, all but the measured ones, still move the pick along with the fretting hand.
- **The wood takes energy from the string.** The top resonates near 193 Hz, so the open G (196 Hz)
  dies fast. Without `Drain` it rang through the whole phrase.
- **Each pickup position needs its own coil filter**, and each string its own brightness.
- **Nylon swings almost only up and down** (`side`: 5%, against 25% for the others), and a fingertip scrapes less (`scrape`).
- **The body rings by itself.** On the nylon the air (98 Hz) lasts over 0.25 s. Harmonics alone smooth it away: fit the
  body on the sound of whole notes, in windows of time (`ny/direct.py`).
- **Averages over the neck hide errors that cancel out.** The 1st nylon string was dark up to fret 12 and too bright above:
  look at low and high frets apart. Its brightness now falls up the neck (`dull`).
- **On the Stratocaster the hand stays put too, but near the pickup in use** (`Position::pick`): 0.22 of the open string at the neck,
  0.14 to 0.17 at the others. The place leaves only a soft mark (`mark`): real harmonics weaken, they do not vanish.
  With complete notches the fit ran away to 0.05, which was not a real place.
- **Fit the fade on the loudness over time too** (`sh/sustain.py`). When a note rings too long, matching the average loudness makes its attack weak.
- **A real string fades in two stages**, fast and then slowly (1st string near 600 Hz: 24, 15, then 12 dB per second). One fade for both
  swings is always wrong at one end. `linger` and `side` give the second swing its own (`sh/stage.py`, `sh/two.py`). Only Measured Three and Measured Flats use it.
- **The SG player keeps the hand still too**, at 0.19 of the open string with the neck or the bridge pickup, note after note (`sg/where.py`).
  With both pickups it was at 0.10 and moved on some frets, so the fit uses the place measured on each note.
- **Fit the fade before the tone** (`sg/fades.py`): each band against its own mean over time does not depend on the pick or the coils.
- **The other strings ring only in the Stratocaster recordings** (`sy/symp.py`), mostly the open D, A and E. The SG player muted them, and
  nothing shows on the two acoustics (tones added at -60 dB are found in about 6 of 10 cases). So only the Stratocaster can tell how much: 0.001 to 0.003.
  The others borrow 0.002: no recording confirms it there, but on unseen notes none of the four measured guitars got worse (`sy/cmpall.py`).
- **Limit what the bridge takes to half of what each string loses** (`give`). A fixed amount cut short the high notes of guitars that ring for long.
- **The palm keeps the lows and takes the highs** (`PALM_LOSS`, `sg/palmfit.py`): 6 dB in 0.1 s below 300 Hz, over 25 dB above 800 Hz. Before, everything
  died alike, in 0.14 s. Fits within 2.2 dB on frets set aside. The player stops these notes after 0.21 s, so how they would go on is not known.
- **What the hand does** (`sg/tech.py`, medians): a bend takes 60 ms and starts 50 ms or more after the pick; vibrato goes at 5.1 Hz, 66 cents up and never down;
  a slide takes 25 ms for one fret, 55 for two, and costs about 3 dB; a hammer-on 15 ms, a pull-off 25 ms.
- **Hammer-ons and pull-offs are small plucks** (`HAMMER`, `PULL`, `sg/legfit.py`). On the low strings a hammer-on adds 15 dB above 2 kHz. Unseen notes: 2.3 dB for
  hammer-ons. Pull-offs vary a lot from note to note (-10 to +1 dB): 2.1 dB fitted and about 3 unseen, no better there than changing the length alone (2.7), and the loss was set by hand between the two.
- **Tremolo** (`sg/beats.py`, `strfit.py`, `lawfit.py`, 138 notes): 9.6 strokes per second, down and up a little different. The pick lies on the string about 26 ms before it lets go, and the note falls to about -20 dB (less on the low E).
  A stroke is 6 dB quieter than a plain note on the low E and 17 on the 2nd string, and equally dull on all of them, so the brightness of the string does not count. Error against the plain note, by band, on frets set aside: 3.3 dB. The live program picks harder.
  Counting peaks gives 20 per second, or misses strokes: the landing of the pick also makes a peak. The first fit had that mistake, and the user heard it: wrong gaps and notes too open. `beats.py` asks for a low level before and a high one after.
- **Trills** (`sg/trillcmp.py`, `trillmed.py`, 152 notes): 5.5 per second, up and down for about as long. The finger is much lighter than in a single hammer-on or pull-off (`TRILL`: a third of the loss, a quarter of the strength).
  Error note by note on frets set aside 5.7 dB, 6.5 with plain hammer-ons and pull-offs: real trills vary a lot. After the first second ours fade too fast on the low strings (about 6 dB).
- **A finger on a harmonic is an average of the string with itself one node later** (`touch` in `Loop`, `sg/harmfit.py`, 2.9 dB, all 18 notes used in the fit). The other
  vibrations end up 50 to 60 dB lower, as in the recordings. Over frets 7 and 5 ours fade faster after 1 s (18 dB against 10).
- **Artificial harmonics** (`sg/artfit.py`, `artfit2.py`, `artcheck.py`): the 72 of EG-IPT are frets 1 to 12 with a finger 12 frets above, on every string, not
  pinch harmonics. 4.6 dB on frets set aside (plain notes: 2.9 by the same measure). The pluck is equally soft on all strings, so the brightness of the string does not count. They
  are 13 dB quieter than plain notes; the live program picks them harder. How firmly the finger touches is not known: 0.15 to 0.5 fit alike.
- **Two swings that are slightly out of tune cancel in the tail** (`ib/decay.py`): a formula that adds their levels promises 3 to 6 dB more after 1 s than the program gives.
  Fit the fade against the start of the note, not its mean (`ib/decay2.py`), and check the program's own notes with the same tracker (`ib/prog.py`).
- **Pinch harmonics** (`tc/what.py`, `pinfit*.py`, `pinside.py`, `pingrid.py`): the thumb stays 1/8 of the open string from the bridge, so the harmonic falls from the 8th at fret 1
  to the 4th at fret 12 (right in 53 of 72 notes, within one in 66). Player 2, on the neck pickup, was nearer 1/6 and moved the hand above fret 16, never below the 3rd. The touch is short and
  leaves the note itself 20 to 35 dB under the squeal on every string: that needs a thumb that stays longer on low notes and stops the sideways swing less.
  Error on frets set aside 9.9 dB; the real notes differ by 8.0 from their own median, and plain notes in their place give 14.6. The real guitar is not the simulated one: each partial
  is compared with the plain notes of its own guitar. `hold` was set by hand between the lowest error (0.37) and the clearest squeal (0.5).
- **A nylon string fades faster the higher the finger is** (`wear`, `ny/why.py`, `ny/wear.py`): every string asks for it, up to twice as fast at the high frets,
  in the takes with the finger and with a pick. After 1 s the 1st string is now within 2 dB of the real one below fret 7 (it was 9 dB short).
- **The high frets are quieter on the real nylon too**, with a finger. With a pick they are not, so that part is the player, not the wood: the level was left alone.
- **With few notes, fit on half and test on the other half, both ways** (`martin/wood.py`). Strings and frets of the Martin were not documented: they come from the stiffness (`martin/which.py`),
  and C#4 and E4 are the doubtful ones. The pick is at 0.13 of the open string.
- **The air drains the strings too** (`Guitar::air`), not only the top: on the Martin 96.8 Hz, Q 24, and 172.5 Hz, Q 18, read from how the body rings under the high notes (`martin/ring.py`).
  The fit wanted almost no sideways swing (`side` 0.04); see the next item. How much the two take is loosely known: 120 to 200 fit alike for the top.
- **An average error punishes wavering at the wrong moment more than none at all**, so the fit makes the harmonics too smooth. Count how much they waver, not when
  (`martin/wobble.py`): 0.5 to 0.9 dB on the Martin, 0.1 to 0.3 on ours with `side` 0.04, right with `side` 0.10 and the two swings 0.08% apart (`Guitar::apart`).
- **The wood spreads each pulse of the string over some ms** (`Guitar::spread`, three all-pass delays, `martin/spread.py`). Without it there was silence between the first pulses of a low note, 25 to 35 dB
  below the real one in the highs. Error of the first 30 ms: 8.0 to 2.5 dB. Only Measured Rosewood has it; the other two measured acoustics were not checked.
- **Bring the real notes to the same tuning before comparing by ear:** the Martin was recorded about 12 cents low.
- **The real amplifier was clean: a plain filter explains all but -23 dB of it** (`sg/amplin.py`). The direct signal and the microphones are the same take, so the two can be divided, string and pick left out.
  Real direct signal on frets set aside: 2.1 dB with 12 resonances, 6.1 with our clean amplifier. Whole chain, our string too: 4.4 and 6.7. Ours has 10 dB too little below 120 Hz and too much around 700 Hz.
  Do not guard the division with a number tied to the loudest band: it erased everything above 3.6 kHz, which looked like distortion.
- **Test the test.** Before trusting that something is not in the recordings, run the same method where the answer is known (`sh/control2.py`).
- **Match loudness before comparing by ear** (`loud.py`, ITU-R BS.1770). The louder one always seems more open.
- **Keep four significant digits in the resonances.** Rounding to four decimals removed the bass.

## How to fit a guitar

1. Check the licence and the checksum. Keep the download out of the repository.
2. Set some frets aside for the final check. So far: 1, 4, 8, 10, 14 and 17. Never fit to them.
3. For each string, measure tuning, stiffness, the level of each harmonic at the pluck and its fade.
4. Acoustic: separate the pick from the wood, then follow the curve of the wood with about 12 resonances.
   Electric: fit the pick, the pickup positions and the coils.
5. Simulate the same notes and compare them by band and time, on the frets set aside.
6. Write loudness-matched files with the real and the simulated guitar: single notes and a phrase.
   Look for notes that ring too long in the phrase, not only in single notes.
7. Add the guitar at the end of `guitars()`, run every check, update `README.md` and ask the user to listen.

## Build and check

```sh
cmake -S . -B build && cmake --build build --config Release
build/Release/strings --test     # must end with "All checks passed."
bash analysis/check.sh           # builds apart, runs the tests, compares the demos with version 1.17.0
```

When only a new guitar was added, the demos of the others must stay byte-identical.

GitHub runs `--test` on Windows, Linux and macOS on every push (`.github/workflows/test.yml`). It does not compare the demos: only `check.sh` does.
Each check starts from the same `strumHand`, so the result does not depend on which core runs what: before, one switch check failed now and then.

### The browser version, `web/`

The same engine as WebAssembly, played by touch at https://diegodobelo.github.io/strings/. The page is in Portuguese and English.

| File | What it does |
|---|---|
| `web.cpp` | Includes `strings.cpp` as it is and gives JavaScript a few functions. It uses `Stage`, `Rig`, `strum()`, `liveRig()` and the pieces: a change to those can break it, and `--test` will not notice, so build it too |
| `build.sh` | Makes `strings.wasm`, which git ignores. Needs Emscripten (7.0.5 in the workflow) |
| `engine.js` | Starts `strings.wasm`; loaded by the page and by the audio thread |
| `worklet.js` | The audio thread |
| `index.html` | The page: drawing, touch, and a sound check behind "Sem som?". The neck stands up or lies down with the screen. The chord dictionary and the chords of a key are other screens of the same page, at `#table` and `#key` |
| `chords.js` | The chord shapes, their fingers and names, the drawing of a chord box, and the ready-made sets. The page has its own chords, not `CHORDS` |
| `theory.js` | The chords of a major key and of the three minor ones (natural, harmonic, melodic): degrees, substitutes, secondary dominants and borrowed chords, with the spelling of each note. New files must also go in the `cp` line of `pages.yml` |
| `words.js` | Every text in both languages: a new one goes in both |

To try it, run `web/build.sh` and serve the folder: `python3 -m http.server -d web`. Opened as a file it does not load.
`.github/workflows/pages.yml` builds and publishes it when `web/` or `strings.cpp` changes on `main`, so **a push to `main` is public at once**.

- **Tiny numbers:** WebAssembly cannot round them to zero, and fading notes took up to 35% of a core instead of about 15%. So `render()` rests after a second of silence.
- **Levels:** `liveRig()` is too slow for the audio thread. The page works out the gain (`gainOf`) and sends it with `setRig`.
- **iPhone:** the first version was silent there. It now keeps a silent sound file playing, so that silent mode does not mute the page, and loads the audio thread
  from its own files, because WebKit refused a copy made in the page. Both changed at once, so which one cured it is not known.
- **Buttons answer to `pointerdown`:** browsers drop the click that comes right after a swipe.
- **A swipe strums the chosen chord**, which the user preferred to the fret under the finger. The first string sounds on touch, before a swipe can be told from a tap, and then moves to the chord.

### The folder `analysis/`

It exists only on the user's computer: git ignores it through `.git/info/exclude`. The scripts are
rough working tools and their file names are fixed inside. Run the Python ones from `analysis/an`.
They need Python 3.9 or later and `analysis/requirements.txt`.

| File | What it does |
|---|---|
| `check.sh`, `ref/` | All checks, and the demos of 1.17.0 as reference |
| `chk/check.cpp` | Renders every string and fret of one guitar: `check <index> <strength> <file>` |
| `an/analyse.py` | Shared tools: onset, harmonics, envelopes, fades |
| `an/guit.py`, `an/steel1.py` | Load Meta's notes; measure one string into `gt/` |
| `an/body3.py`, `an/modes.py` | Curve of the wood, then its resonances |
| `an/drain.py`, `an/refade.py` | What the wood takes from the strings, then the sustain again |
| `an/cmpac.py`, `an/drone.py` | Compare simulated and real notes; find what rings too long |
| `an/listen_ac2.py`, `an/loud.py` | Files to listen to; perceived loudness |
| `an/strat.py`, `an/fitst.py`, `an/coil.py`, `an/bright.py` | The Stratocaster fit |
| `ac.py`, `body_in.py`, `drain_in.py` | Examples of writing the numbers into `strings.cpp`. Already applied: do not run them again |
| `ny/` | The nylon guitar, run from there: `meas.py`, `fades3.py`, `wood2.py`, `direct.py`, `modes2.py`, `render.sh`, `cmpny.py`, `listen_ny.py`; `att.py`, `ear.py` and `dull.py` look at the attack and the highs; `why.py`, `wear.py`, `try.py` (scores any set of numbers), `scan3.py`, `joint3.py`, `tail.py`, `final3.py`, `listen_ny2.py 28` are the fit of `wear` and `mark`. The numbers in use are in `gt/final.pkl` and `gt/modes_12.pkl`: running `final2.py` or `modes2.py` again overwrites them |
| `carcassi/` | `s3.ly` and `s3.mid` (Mutopia), `midi.py`, `finger.py` (chooses strings and frets, writes `tab.txt`) |
| `albeniz/` | `r.ly` and `r.mid` (Mutopia), `bars.py`, `arrange.py` (the arrangement and the fingering, writes `tab.txt`), `check.py` (against the MIDI), `look.py`; `alb_in.py` is already applied |
| `nylon_in.py` | Writes the nylon numbers into `strings.cpp`. Out of date: do not run it again |
| `sh/` | The still hand on the Stratocaster, run from there: `control2.py`, `groups.py` (is there a place?), `soft.py`, `joint.py` (first fit), `decayfit.py`, `final.py`, `sustain.py` (second fit, in `gt/v3.pkl`; running `sustain.py` again overwrites it, and the 1st string's `t60` was set to 5.5 by hand), `two.py v3 v4`, `pick4.py`, `final4.py` (third fit, in `gt/v4.pkl`), `punch.py` (attack by band), `open.py` (highs and tail by band), `build.sh`, `cmp.py`, `listen_sh.py` |
| `still_in.py` | Writes it into `strings.cpp`: `still_in.py v4 -6.88 -7.28 -7.17 -4.99 -5.23` |
| `sg/` | The Gibson SG, run from there: `remote.py`, `index.py`, `fetch.py` (only the 414 plain direct notes, 0.84 GB of 24), `sgload.py`, `survey.py`, `fades.py`, `tone.py` (is there a place?), `where.py`, `final.py 7 .014` (the fit, in `gt/final.014.pkl`), `build.sh`, `cmpsg.py new hum`, `listen_sg.py 19 new 2.8`; `raw/ampli.cpp` plays a recording through the program's amplifier |
| `sy/` | Strings that make the others ring, run from there: `symp.py <recordings>` (are they there?), `raw/sym.cpp`, `raw/play.cpp`, `raw/each.cpp` (every guitar without and with), `raw/fit.cpp`, `cmpall.py`, `listen_sy.py`, `listen_all.py` |
| `sg/` techniques | `fetch_tec.py` (1855 files, 0.47 GB, in `raw_tec/`), `track.py` (pitch every 5 ms, `gt/tracks.pkl`), `tech.py`, `muted.py`, `palmfit.py`, `moves.py` (ours through the same tracker), `listen_tec.py`; `fetch_har.py`, `legato.py`, `legfit.py 1` or `-1`, `pullcheck.py`, `harm.py`, `harmfit.py`, `listen_leg.py`; `art.py` (which notes they are), `artfit2.py`, `artcheck.py`, `listen_art.py` (artificial ones; `art_in.py` and `art_in2.py` are already applied); tremolo and trills: `fetch_tre.py` (291 files, in `raw_tre/`), `tremolo.py`, `beats.py` (when each stroke lets go), `tremcmp.py` (old strokes; `strfit.py` writes the right ones in `gt/tremreal.pkl`), `lawfit.py`, `stepcheck.py`, `trillcmp.py`, `tune_build.sh`, `trefit.py trem` or `trill`, `listen_tre.py` (`tre_in*.py` are already applied; renders `trem`, `trem2`, `hold`); the renders are in `sy/raw/`: `tec`, `palm`, `moves`, `items_new`, `items_old`, `items_leg`, `leg`, `harm` (the last two on `leg_strings.cpp`, a copy whose constants can change) |
| `sg/` amplifier | `fetch_mic.py dyn rib` (into `raw_mic/`), `ampsee.py`, `amplin.py` (filter, `gt/amp_*.npy`), `ampmodes.py dyn 12`, `ampeval.py dyn fir dyn_12 prog0`, `listen_amp.py`; `amphiss.py` has a wrong idea of the hiss; `../amp_in.py` is already applied |
| `tc/` | Pinch harmonics from Guitar-TECHS, run from there: `get.py`, `tcload.py` (one note every 4 s; string and fret from the place in the grid, not from the MIDI, which misses notes), `what.py P1`, `pinfit.py` (shared tools), `pinside.py`, `pingrid.py`, `pinlast.py`, `pinloud.py`, `listen_pin.py`; renders in `sy/raw/`: `pin`, `pintune`, `pincase`, `pinguit`. `pin_in*.py` are already applied |
| `ib/` | The Ibanez, run from there: `ibload.py`, `survey.py`, `ibstiff2.py` (stiffness and partials over time, `gt/part.pkl`), `decay2.py` (fade), `ibtone.py .12 14` (pick, pickup, coil, brightness), `build.sh`, `prog.py new`, `cmpib.py new:0 hum:2`, `listen_ib.py`; `ib_in.py 12.8` writes it into `strings.cpp` and can be run again. The renders come from `raw/b/Release/full.exe 11 ga/new` |
| `martin/` | The Martin, run from there: `get.py`, `mload.py`, `which.py`, `ring.py`, `mtools.py`, `fades.py` (string fades), `wood.py` (body, pluck), `scan.sh`, `modes.py 14 all`, `same.py` and `cmp.py 12 8` (comparisons), `differ.py` (what averages hide), `wobble2.py`, `spread.py`, `step2.py`, `listen_mar.py`, `listen_mar2.py`; `../mar_in.py all 14` writes it into `strings.cpp` and can be run again; `../air_in.py`, `../two_in.py` and `../spread_in.py` are already applied |
| `sg_in.py` | Writes it into `strings.cpp`: `sg_in.py final.014 -0.75 -2.54 9.00` |
| `levels.cpp`, `shot.py` | Draw the screen into pictures: the third is `media/screenshot.png`, the fourth `media/guitars.png` |
| `steel/`, `nylon/`, `audio/` | The downloaded recordings |
| `venv/` | Python with the packages of `requirements.txt` |

`wav/pilot/`, also ignored by git, has the files the user listened to.

## Next steps

In the suggested order. The user has not chosen yet.

1. **The still hand and the two-stage fade on the other electrics.** Done on Measured Three. The others have no recordings to fit to,
   and it changes how they sound, so the user must hear it first.
2. **More of the amplifier:** the other microphones of EG-IPT (ribbon at 24 cm already here for bridge and both pickups) and the measured cabinet on crunch and high gain. Zenodo refused access
   (403, unusual traffic) after 1.5 GB on 2027-01-01: do not insist, and ask for less at a time.
No suitable recordings of a Telecaster or a Les Paul were found.

### Known gaps

- Measured Nylon: string 1 is the least faithful (6.7 dB), and its low thump is too strong on the first frets.
- Measured Acoustic: strings 1 and 2 are the least faithful (7.3 and 6.9 dB); some notes near 175 and
  233 Hz ring a little too long; the knock of the pluck on the wood fades too soon, mostly in the bass.
- Measured Horns: on the real one the low E is about 3 dB louder than here and the D and G strings quieter; there is no level per string yet.
- Measured Flats: strings 5 and 6 are the least faithful (4.2 and 4.1 dB); above 2.4 kHz their tails are too short. The stiffness of string 6 is uncertain, because few of its harmonics can be heard. It has only the bridge pickup.
- Measured Rosewood: the highest notes are the least faithful (6 to 8 dB), and the 3rd string rings for very long (`t60` 23), from two notes only.
- Measured Three: the neck pickup is still about 3 dB short above 600 Hz at the attack.
- A string still fading from an earlier note is not damped by the palm.
- Artificial harmonics: single notes are up to 8 dB louder or quieter than the real ones, whose player varies too.
- Pinch harmonics: the squeal is 4 to 6 dB weaker than the real one from 0.2 to 0.5 s. On strings 1 to 3 of Measured Horns they are 8 to 15 dB quieter than plain notes, because of its dark pickup; 3 to 7 dB on the other electrics (real: 0 to 4).
- Tremolo and trills: both hands keep the same rate on every string and guitar, and trills always go to the next note of E minor.
- No amplifier feedback.
- macOS did not compile until after 1.14.0, because Apple's headers already have a type called `Size`.
- Linux and macOS: GitHub builds the program and runs `--test` there, but nobody has played it live on them.
- The browser version was heard on one iPhone. Its volume cannot be changed on the page, and only `1` to `8` and `Space` work on a keyboard.

## Publishing a version

1. Change the version in `CMakeLists.txt` and in `--version` in `strings.cpp`. Refresh the screenshot if the screen changed.
2. Build, run every check, commit, push `main`, then tag `vX.Y.Z`.
3. Release on GitHub: a Windows zip with `strings.exe`, `README.md` and both licence files, plus the demo MP3s.
4. Download it again, compare the files and run `--test` on the program from the zip.
5. Copy the new demos to `analysis/ref`.
