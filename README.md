# Strings

Acoustic and electric guitars simulated live in C++, with no audio samples and no
third-party libraries. An experiment that grew out of
[Firing Order](https://github.com/Meenic/firing-order).

![Playing a chord and bending a note on the measured Gibson SG](media/screenshot.png)

## Download and listen

The [latest release](https://github.com/diegodobelo/strings/releases/latest) has the program for
64-bit Windows and a few MP3s to hear it first. Unpack the zip and run `strings.exe` in a terminal.
If Windows says it protected your PC, choose "More info", then "Run anyway": the program isn't signed.

On Linux and macOS, build it yourself.

## Play in the browser

<https://diegodobelo.github.io/strings/> plays the same guitars on a phone, by touch, in English or Portuguese: tap a fret
for a note, swipe across the strings to strum the chosen chord, drag along a string to slide. Choose from a list of chords or build your own on the neck.
The [chord chart](https://diegodobelo.github.io/strings/#table) shows where the fingers go and plays each chord,
and the [chords of a key](https://diegodobelo.github.io/strings/#key) lists its degrees, substitutes, secondary dominants and borrowed chords. The page is in [web](web), and
`web/build.sh` builds it with [Emscripten](https://emscripten.org).

## Build and run

```sh
cmake -S . -B build
cmake --build build --config Release
build/Release/strings          # play live
build/Release/strings wav      # write the demo WAV files to the folder wav
build/Release/strings --list   # list the guitars
build/Release/strings --test   # check the tuning of every string and all the keys
```

Without Visual Studio the program is `build/strings`. Keep optimisation on.

## Play live

| Keys | What they play |
|---|---|
| `1` to `8` | Chords: Em, G, C, D, Am, E, A, F |
| `Space` | Strums the last chord again, up and down in turn |
| `Q` to `P`, `A` to `L` | Single notes, E minor pentatonic |
| `Z` to `M` | Power chords |
| `9` (hold) | Bends the last note up two semitones, like pushing the string |
| `0` (hold) | Vibrato on the last note |
| `[` `]` | Slides the last note or chord two frets down or up |
| `;` | Legato on or off: notes on a string that is ringing are hammered on or pulled off instead of picked |
| `.` | Harmonics: natural, then artificial, then pinch, then off. Natural: `Q` to `Y` over fret 7, `A` to `H` over fret 12 and `Z` to `N` over fret 5, one key for each string; `1` to `8` and `Space` play all six strings over fret 12. Artificial: the single notes sound an octave higher, and chords stay as they are. Pinch: the single notes squeal, best on Metal Machine with high gain and `0` held for vibrato |
| `\` | Tremolo: each note is picked again and again while you hold its key. Press `\` again for trills, which hammer on to the next note and pull off, and again to stop |
| `,` | Plays a 36-second rock solo on the guitar you chose, using almost every technique here; again to stop, or play a note to take over |
| `/` | Plays Greensleeves on the guitar you chose; again for a study by Matteo Carcassi, again for Rumores de la Caleta by Isaac Albéniz (4 minutes), and again to stop. Try them on Measured Nylon |
| `Tab` | Palm damping on or off |
| `Backspace` | Opens the list of guitars: `↑` and `↓` change the guitar at once, and the other keys go on playing, so you can try each one. `Enter` keeps it, `Esc` goes back to the one before |
| `←` `→` | Next guitar, without the list |
| `-` | Pickup switch |
| `=` | Amplifier: clean, crunch, high gain, measured (a real one, clean) |
| `↑` `↓` | Volume |
| `Enter` | Silence |
| `Esc` | Quit |

The screen shows the neck: a string glows while it rings, and the dots are your fingers
(a triangle is a bend). The terminal must be at least 80 x 24.

![The list of guitars, open](media/guitars.png)

## The guitars

| Guitar | In the style of |
|---|---|
| Acoustic | A steel-string acoustic |
| First Electric | Nothing in particular: where this project began |
| Single-coil Three | Fender Stratocaster |
| Twang Plank | Fender Telecaster |
| Humbucker Classic | Gibson Les Paul |
| Metal Machine | Ibanez RG |
| Out-of-phase '59 | "Greeny", Kirk Hammett's 1959 Les Paul |
| Measured Three | A real Fender Stratocaster, fitted to recordings |
| Measured Acoustic | A real steel-string acoustic of unknown make, fitted to recordings |
| Measured Nylon | A real nylon-string guitar of unknown make, played with the fingers, fitted to recordings |
| Measured Horns | A real Gibson SG Standard from 2005, fitted to recordings |
| Measured Flats | A real Ibanez Performer PF300, in the shape of a Les Paul, with flat-wound strings, fitted to recordings. Bridge pickup only |
| Measured Rosewood | A real Martin HD-28 from 2017, a large steel-string acoustic, fitted to recordings |

The others use typical dimensions and were not copied from a real instrument. For Measured Three,
the strings, the pick, the pickups and the coils were worked out from the recorded notes of
[EGFxSet](https://zenodo.org/records/7044411) (CC BY 4.0). For Measured Acoustic, the
strings, the pick and the resonances of the wood come from
[Meta Steel Guitar](https://github.com/facebookincubator/Meta-open-sound) (CC0), and for
Measured Nylon from Meta Nylon Guitar, in the same place (CC0). Measured Horns was worked out from
the direct signal of [EG-IPT](https://zenodo.org/records/15205644), by Marco Fiorini, Nicolas Brochec,
Joakim Borg and Riccardo Pasini (CC BY 4.0). The measured amplifier comes from the same place: an EVH 5150 III and a Mesa 4x12" cabinet, heard by a
Shure SM57. The bends, the vibrato, the slides, the
hammer-ons, the pull-offs, the tremolo, the trills, the harmonics and the palm damping of every guitar come from the same recordings. Measured Flats and the pinch harmonics were worked out from the direct signal of
[Guitar-TECHS](https://zenodo.org/records/14963133), by Hegel Pedroza, Termeh Taheri, Wallace Abreu, Ryan Corey and Iran Roman (CC BY 4.0). Measured Rosewood was worked out from 15 notes of a Martin HD-28 recorded by Jeff Learman for the
[Discord SFZ GM Bank](https://github.com/sfzinstruments/Discord-SFZ-GM-Bank) (CC0). They come close,
but they are not identical. The program holds only the resulting numbers, none of the recordings.

Greensleeves is an old English tune, arranged here. The study in A major, opus 60 number 3, by Matteo Carcassi (1792-1853) follows the
[Mutopia Project](https://www.mutopiaproject.org/ftp/CarcassiM/O60/carcassi-op60-03/) score, typeset by Jeff Covey and placed in the public domain.
Rumores de la Caleta, opus 71 number 6, by Isaac Albéniz (1860-1909), was written for the piano and is arranged for guitar here, from the
[Mutopia Project](https://www.mutopiaproject.org/ftp/AlbenizIMF/O71/Rumores_de_la-caleta/) score, typeset by David Surtees and placed in the public domain.

The brand names belong to their owners, who have nothing to do with this project.

To add one, copy an entry in `guitars()` in `strings.cpp` and change the numbers.

## How it works

- **String:** a delay as long as one round trip between the bridge and the fret. On every
  trip, filters take away a little energy (more from the highs) and add the stiffness of steel.
- **Bend and vibrato:** the round trip gets shorter while the string rings. Their speed and depth are those of a real Gibson SG.
- **Slide:** the finger goes fret by fret along the ringing string and rubs a little of the note away.
- **Hammer-on and pull-off:** the ringing string changes length at once, and the finger adds a small pluck of its own.
- **Tremolo and trill:** in a tremolo the pick lies on the string just before each stroke and silences it, and the strokes are soft. A trill is a chain of light hammer-ons and pull-offs.
- **Harmonics:** a finger touches the string half way, a third or a quarter along. Only the vibrations that stand still under it go on.
  In an artificial harmonic the string is also held at a fret, and the finger touches it half way from there to the bridge.
  In a pinch harmonic the thumb brushes the string right after the pick, about 8 cm from the bridge, so each fret squeals at a different harmonic.
- **Palm damping:** the palm takes the highs and leaves the lows, as measured on damped notes of the same SG.
- **The other strings:** each string moves the bridge a little, and the bridge makes the others ring. It takes from one what it gives to the rest.
  How much comes from recordings of one real Stratocaster; the other guitars borrow that number.
- **Pick:** a step in force, let go at one point of the string. On Measured Three and Measured Horns, that point depends on the pickup in use, as in the recordings.
- **Acoustic:** the force on the bridge goes through the resonances of the body. On the measured ones the wood also takes energy back from the strings,
  and on Measured Rosewood the air inside the body does too.
- **Electric:** each pickup coil hears one point of the string. The switch adds them up, or
  subtracts them when they are out of phase. Then come distortion and the speaker.

## What to change in `strings.cpp`

| To change | Look for |
|---|---|
| Strings, sustain, pick, pickups | `guitars()`, `electricStrings()` |
| Sound of the acoustic body | `Body` |
| Distortion and speaker | `AMPS`, `Amp`, `measuredAmp()` |
| How much the other strings ring | `sympathy` |
| Live keys, chords and notes | `CHORDS`, `LOW`, `HIGH`, `POWER` |
| The solo, Greensleeves, Carcassi and Albéniz | `solo()`, `greensleeves()`, `study()`, `rumores()` |
| Demo music | `song()`, `riff()` |

## Not there yet

- The body of the first Acoustic was made by hand; only the measured ones have a measured body.
- Measured Nylon: the low thump of the body is too strong on the first frets of the 1st string, and the low F# and G are a little too loud.
- Measured Three: the neck pickup is a little less open than the real one at the start of the note.
- Measured Horns: on the real one the low E string is a little louder, and the D and G strings quieter.
- Measured Flats: the lowest strings are the least faithful, and the neck pickup was not recorded.
- Measured Rosewood: only 15 notes were recorded, so most frets are worked out from their neighbours. The highest notes are the least faithful.
- Pinch harmonics are too quiet on the high strings of Measured Horns, whose pickup is dark.
- No amplifier feedback.
- Only the clean sound of a real amplifier was measured. Crunch and high gain were made by hand.
- Live playing was only tried on Windows. On Linux and macOS only the automatic checks were run.

## Licence

[MIT](LICENSE). The parts from Firing Order are also MIT, by Meenic: see
[LICENSE-firing-order](LICENSE-firing-order).
