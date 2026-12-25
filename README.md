# Strings

Acoustic and electric guitars simulated live in C++, with no audio samples and no
third-party libraries. An experiment that grew out of
[Firing Order](https://github.com/Meenic/firing-order).

## Build and run

```sh
cmake -S . -B build
cmake --build build --config Release
build/Release/strings          # play live
build/Release/strings wav      # write the demo WAV files to the folder wav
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
| `Tab` | Palm damping on or off |
| `←` `→` | Change guitar |
| `↑` `↓` | Volume |
| `Enter` | Silence |
| `Esc` | Quit |

The terminal must be at least 80 x 24.

## How it works

- **String:** a delay as long as one round trip between the bridge and the fret. On every
  trip, filters take away a little energy (more from the highs) and add the stiffness of steel.
- **Bend and vibrato:** the round trip gets shorter while the string rings.
- **Pick:** a step in force, let go at one point of the string.
- **Acoustic:** the force on the bridge goes through dozens of body resonances.
- **Electric:** the pickup hears one point of the string; then come distortion and the speaker.

## What to change in `strings.cpp`

| To change | Look for |
|---|---|
| Strings, sustain, position of the pick and pickup | `acousticGuitar()`, `electricGuitar()` |
| Sound of the acoustic body | `Body` |
| Distortion and speaker | `Rig`, `Amp` |
| Live keys, chords and notes | `CHORDS`, `LOW`, `HIGH`, `POWER` |
| Demo music | `song()`, `riff()`, `solo()` |

## Not there yet

- The body resonances were picked by hand, not measured on a real guitar.
- One string does not make the others ring.
- No slides or amplifier feedback.
- Only tested on Windows.

## Licence

[MIT](LICENSE). The parts from Firing Order are also MIT, by Meenic: see
[LICENSE-firing-order](LICENSE-firing-order).
