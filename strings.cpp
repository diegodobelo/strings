// =============================================================================
//  STRINGS  -  acoustic and electric guitars by physical modelling, in C++17
// =============================================================================
//
//  No audio samples. Each string is a wave that runs back and forth between the
//  fret and the bridge, and loses a little energy on every trip:
//
//    pick -> string -> bridge -> wooden body             (acoustic)
//                   -> pickup -> amplifier -> speaker    (electric)
//
//  Rng, OnePole, Biquad, Delay, WavWriter, AudioOut and the reverb come from Firing Order
//  (MIT, Copyright (c) 2026 Meenic; see LICENSE-firing-order).
//
//  USAGE
//    strings            play live with the keyboard
//    strings <folder>   write the demo WAV files
//    strings --list     list the guitars
//    strings --test     check the tuning and decay of every string

#if defined(_WIN32)
  #ifndef NOMINMAX
  #define NOMINMAX
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <mmsystem.h>
  #ifdef _MSC_VER
    #pragma comment(lib, "winmm.lib")
    #pragma comment(lib, "user32.lib")
  #endif
#else
  #include <dlfcn.h>
  #include <fcntl.h>
  #include <signal.h>
  #include <sys/ioctl.h>
  #include <termios.h>
  #include <unistd.h>
  #if defined(__APPLE__)
    #include <AudioToolbox/AudioToolbox.h>
  #endif
#endif
#if defined(__SSE2__) || defined(_M_X64)
  #include <xmmintrin.h>
  #define HAS_SSE 1
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// =============================================================================
//  1. CONSTANTS AND SMALL HELPERS
// =============================================================================

constexpr double PI   = 3.14159265358979323846;
constexpr int    RATE = 48000;            // output sample rate
constexpr int    OVER = 4;                // distortion makes high notes that need headroom
constexpr double SR   = RATE * OVER;      // simulation rate

static double clampd(double x, double lo, double hi) { return x < lo ? lo : (x > hi ? hi : x); }

// Very small numbers make CPUs crawl; tell the CPU to round them to zero.
static void flushDenormals() {
#ifdef HAS_SSE
    _mm_setcsr(_mm_getcsr() | 0x8040);
#endif
}

struct Rng {
    uint32_t s = 0x9E3779B9u;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    double uni() { return next() * (1.0 / 4294967296.0); }          // 0..1
    double bi()  { return uni() * 2.0 - 1.0; }                      // -1..1
};

struct OnePole {                                                    // 6 dB/oct
    double a = 1, z = 0;
    void   set(double fc, double sr = SR) { a = 1.0 - std::exp(-2 * PI * fc / sr); }
    double lp(double x) { z += a * (x - z); return z; }
    double hp(double x) { z += a * (x - z); return x - z; }
    double phaseDelay(double f) const {                             // delay in samples at frequency f
        const double w = 2 * PI * f / SR, r = 1 - a;
        return std::atan2(r * std::sin(w), 1 - r * std::cos(w)) / w;
    }
};

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void bandpass(double f, double q, double sr) {
        double w = 2 * PI * f / sr, al = std::sin(w) / (2 * q), a0 = 1 + al;
        b0 = al / a0; b1 = 0; b2 = -b0; a1 = -2 * std::cos(w) / a0; a2 = (1 - al) / a0;
    }
    void lowpass(double f, double q, double sr) {
        double w = 2 * PI * f / sr, al = std::sin(w) / (2 * q), a0 = 1 + al, c = std::cos(w);
        b1 = (1 - c) / a0; b0 = b2 = b1 / 2; a1 = -2 * c / a0; a2 = (1 - al) / a0;
    }
    void resonance(double f, double q, double now, double before, double sr) {
        const double w = 2 * PI * f / sr, r = std::exp(-w / 2 / q);
        b0 = now; b1 = before; b2 = 0; a1 = -2 * r * std::cos(w); a2 = r * r;
    }
    double run(double x) {
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

struct Delay {
    std::vector<float> buf;
    size_t mask = 0, w = 0;
    void init(double maxSamples) {
        size_t n = 16;
        while (n < static_cast<size_t>(maxSamples) + 8) n <<= 1;
        buf.assign(n, 0.0f); mask = n - 1; w = 0;
    }
    void write(double x) { buf[w & mask] = static_cast<float>(x); ++w; }
    double read(double d) const {                                   // d >= 1
        size_t i = static_cast<size_t>(d);
        double f = d - static_cast<double>(i);
        return buf[(w - i) & mask] * (1 - f) + buf[(w - i - 1) & mask] * f;
    }
};

// =============================================================================
//  2. THE STRING
// =============================================================================

// Steel strings are a little stiff: high harmonics travel faster and end up
// slightly sharp. A few all-pass filters do the same.
struct Stiffness {
    struct Section { double a1 = 0, a2 = 0, s1 = 0, s2 = 0, angle = 0, radius = 0; } sections[4];
    // Fitted to the formula of a stiff string: angle and radius of each section, and how they follow B.
    void set(double B, double period) {
        static const double FIT[4][4] = {{0.8561, -0.2750, 1.6090, -0.2231}, {2.0164, -0.2788, 1.5275, -0.2007},
                                         {3.0627, -0.2661, 1.2972, -0.0520}, {2.5990, -0.2706, 1.4191, -0.1494}};
        const double w = 2 * PI / period, k = std::log(std::max(B, 1e-6) / 1e-4);
        for (int i = 0; i < 4; ++i) {
            Section& s = sections[i]; const double* c = FIT[i];
            s.angle = std::min(w * std::exp(c[0] + c[1] * k), 2.8);
            s.radius = std::exp(-w * std::exp(c[2] + c[3] * k));
            s.a1 = -2 * s.radius * std::cos(s.angle); s.a2 = s.radius * s.radius;
        }
    }
    double phaseDelay(double f) const {
        const double w = 2 * PI * f / SR;
        double phase = 0;
        for (const Section& s : sections) for (double a : {w - s.angle, w + s.angle})
            phase += w + 2 * std::atan2(s.radius * std::sin(a), 1 - s.radius * std::cos(a));
        return phase / w;
    }
    double run(double x) {
        for (Section& s : sections) {
            const double y = s.a2 * x + s.s1;
            s.s1 = s.a1 * (x - y) + s.s2; s.s2 = x - s.a2 * y;
            x = y;
        }
        return x;
    }
};

// Where the wood resonates it takes the energy out of the string, in dB per second.
struct Drain { double f = 0, q = 1, loss = 0; };

// One full round trip between the bridge and the fret.
struct Loop {
    Drain drain, air; Biquad wood, hole; double part = 0, airPart = 0;
    Delay past; double touch = 0, node = 2;                          // a finger touching the string at 1/node of its length
    Delay line; OnePole loss, shelf; Stiffness stiff;
    double len = 100, gain = 0, keep = 1, whole = 100, trip = 100, lossDelay = 0, stiffDelay = 0;
    // t60: seconds to fade by 60 dB in the lows; t60hi: the same at 5 kHz; mid: see StringSpec.
    void tune(double f, double B, double t60, double t60hi, double mid) {
        const double period = SR / f;
        gain = std::pow(10, -3 / (f * t60));
        const double dB = std::max(1e-4, 60 / f * (1 / t60hi - 1 / t60));
        loss.set(std::min(5000 / std::sqrt(std::pow(10, dB / 10) - 1), SR * 0.45));
        stiff.set(B, period);
        whole = period; lossDelay = loss.phaseDelay(f); stiffDelay = stiff.phaseDelay(f);
        keep = std::pow(10, -mid / f / 20); shelf.set(900);
        if (keep < 1) {
            const double w = 2 * PI * f / SR, r = 1 - shelf.a, lag = w * shelf.phaseDelay(f);
            const double low = (1 - keep) * shelf.a / std::sqrt(1 - 2 * r * std::cos(w) + r * r);
            lossDelay += std::atan2(low * std::sin(lag), keep + low * std::cos(lag)) / w;
        }
        if (drain.loss > 0) part = resonate(drain, wood, f);
        if (air.loss > 0) airPart = resonate(air, hole, f);
        bend(1);
    }
    // Returns how much of each round trip a resonance takes, and makes up for the delay it adds.
    double resonate(const Drain& d, Biquad& filter, double f) {
        const double taken = 1 - std::pow(10, -d.loss / f / 20); filter.bandpass(d.f, d.q, SR);
        const double off = d.q * (f / d.f - d.f / f), share = taken / (1 + off * off);
        lossDelay -= std::atan2(share * off, 1 - share) * SR / (2 * PI * f);
        return taken;
    }
    // shrink: 1 = the plain note, less = higher. The filters add delay too.
    void bend(double shrink) { trip = whole * shrink; len = std::max(1.0, trip - lossDelay - stiffDelay); }
    double step(double in) {
        double y = loss.lp(stiff.run(line.read(len)));
        if (keep < 1) y = keep * y + (1 - keep) * shelf.lp(y);
        if (part > 0) y -= part * wood.run(y);
        if (airPart > 0) y -= airPart * hole.run(y);
        // Only the harmonics that stand still under the finger go on: the others meet themselves out of step.
        if (touch > 0) { past.write(y); y = (1 - touch) * y + touch * past.read(trip / node); }
        const double v = in + gain * y;
        line.write(v);
        return v;
    }
};

struct StringSpec {
    double freq, stiffness, t60, t60hi;
    double mid = 0;                                                  // extra loss above 900 Hz, in dB per second
    double bright = 1;                                               // of the pluck: more than 1 is brighter
    double dull = 0;                                                 // how fast that falls up the neck: 1 = by half in 12 frets
    double wear = 0;                                                 // the higher the finger, the faster every pitch fades: 1 = twice as fast at the 12th fret
};

// How the palm resting on the bridge damps a string: it keeps the lows and takes the highs. Units as in StringSpec.
// Fitted to the damped notes of a real Gibson SG in EG-IPT, like the speed of bends, vibrato and slides below.
struct Palm { double t60, t60hi, mid, bright; };
static const Palm PALM_LOSS = {1.8, 0.07, 280, 0.28};
// A finger of the fretting hand makes the note without the pick: it hammers the string onto the fret, or pulls it as it leaves.
// loss in dB; strength and bright as for the pluck. From the same recordings, and so is the finger that touches a harmonic.
struct Finger { double loss, strength, bright; };
static const Finger HAMMER = {2.8, 0.154, 0.65}, PULL = {5.0, 0.35, 6.0};
struct Touch { double hold, seconds, strength; };                    // how much of the string it stops, for how long, and how hard the pluck is
static const Touch TOUCH = {0.5, 0.4, 0.7};
// An artificial harmonic: a finger of the picking hand touches the string half way from the fret to the bridge, and the pick is behind it.
// It sounds equally soft on every string, so bright does not add to the brightness of the string.
struct Octave { double hold, seconds, strength, place, bright; };    // place: of the pick, 0 = bridge, 1 = fret
static const Octave OCTAVE = {0.23, 0.33, 0.35, 0.15, 0.27};
// A pinch harmonic, the squeal of rock guitar: the thumb brushes the string as it leaves the pick, always about as far from the bridge.
// So the shorter the string, the lower the harmonic it leaves: the 8th at fret 1, the 4th at fret 12.
// Fitted to the pinch harmonics of player 1 in Guitar-TECHS (CC BY 4.0): https://zenodo.org/records/14963133. It holds none of the recordings.
static const Octave PINCH = {0.43, 0.028, 1.5, 0.5, 0.47};           // place: of the pick, 1 = under the thumb; seconds: at 440 Hz, longer on low notes
constexpr double THUMB_SIDE = 0.45;                                  // the thumb stops this part of the sideways swing, so some of the note itself goes on
constexpr double THUMB = 8;                                          // the open string is this many times longer than the way from the bridge to the thumb
// Both fitted to a real Gibson SG in EG-IPT. Tremolo: the pick goes back and forth on one note. Before each stroke it lies on the string and silences it; the strokes are soft and dull.
// land: how long it lies there; hush: how fast the low E dies under it, in seconds to lose 60 dB (the higher the string, the faster); gap: from stroke to stroke.
// strength: on the low E; lighter: how fast the hand gets lighter towards the thin strings. The strokes are equally dull on every string, so bright does not add to the brightness of the string.
struct Strokes { double land, hush, strength, lighter, bright, gap; };
static const Strokes TREMOLO = {0.026, 0.09, 0.40, 0.25, 0.16, 0.104};
// A trill: one finger hammers and pulls, over and over, lighter than in a single hammer-on or pull-off. loss and strength: compared with those; first: how long the picked note lasts.
struct Trill { double loss, strength, gap, first; };
static const Trill TRILL = {0.34, 0.24, 0.090, 0.21};
constexpr double PALM = 0.12;                                        // the value of mute that means the palm

struct String {
    StringSpec spec{};
    Loop vert, horiz;             // it swings in two directions: one dies early, the other sustains
    Delay pick, tap;
    struct Coil { double early, late, level; };                      // it hears each wave twice: before and after the bridge
    std::vector<Coil> coils;
    OnePole tip1, tip2, scrapeHp, settle;
    Rng rng;
    double period = 1000, force = 0, scrape = 0, side = 0.25, noise = 0.03, mark = 1, linger = 0, sympathy = 0, muted = -1, apart = 0.9998;
    double up = 0, give = 0;                                         // what reaches the bridge up and down, and how far the bridge gives way to it
    double bendTo = 0, vibratoTo = 0;                                // where the finger is going, in semitones
    double push = 0, bent = 0, vibrato = 0, wave = 0;                // where it is now
    double wait = 0;                                                 // the note is heard for this long before it bends
    int at = 0, to = 0; double glide = 0, stepIn = 0, stepTime = 0, stepLoss = 0, resting = 0;   // a slide: from fret at to fret to, one by one
    double pluckAt = 0, touching = 0;                                // where a finger plucked instead of the pick; how long one still touches the string

    static constexpr double SLIDE_LOSS = 2.2;                          // dB

    void init(const StringSpec& s, uint32_t seed) {
        spec = s; rng.s = seed;
        const double longest = SR / s.freq * 1.2;
        for (Delay* d : {&vert.line, &horiz.line, &vert.past, &horiz.past, &pick, &tap}) d->init(longest);
        scrapeHp.set(2500);
        note(0, 1);
    }
    // mute: 1 = open string, 0 = damped by the hand.
    void note(int fret, double mute) {
        muted = mute; at = to = fret;
        const double f = spec.freq * std::pow(2, fret / 12.0), B = spec.stiffness * std::pow(2, fret / 6.0);
        const bool palm = mute == PALM;
        const double worn = 1 + spec.wear * fret * fret / 144, t60 = spec.t60 / worn, t60hi = spec.t60hi / worn, loss = spec.mid * worn;
        const double t = palm ? std::min(t60, PALM_LOSS.t60) : 0.08 * std::pow(t60 / 0.08, mute);
        const double hi = palm ? std::min(t60hi, PALM_LOSS.t60hi) : 0.035 * std::pow(t60hi / 0.035, mute);
        const double mid = palm ? std::max(loss, PALM_LOSS.mid) : loss;
        period = SR / f; settle.set(f / 3);
        vert.tune(f * 1.0001, B, t, hi, mid);
        const double taken = std::min(sympathy, (1 - vert.gain) / 2);  // the bridge takes part of what the string loses, never more
        give = std::sqrt(taken); vert.gain /= 1 - taken;              // t60 already counts it
        const double more = linger > 0 ? std::pow(linger, mute) : 0;  // a damped string stops both ways
        if (palm) horiz.tune(f * apart, B, t, hi, mid);
        else if (more > 0) horiz.tune(f * apart, B, t * more, hi * more, mid / more);
        else horiz.tune(f * apart, B, t * 1.8, hi * 1.3, mid);
    }
    // The finger pushes the string sideways. That tightens it, so vibrato only goes up too.
    void finger() {
        if (resting > 0 && --resting <= 0) note(at, muted);
        if (touching > 0 && --touching <= 0) vert.touch = horiz.touch = 0;
        if (at != to && --stepIn <= 0) nextFret();
        if (wait > 0) --wait;
        if (bendTo == 0 && vibratoTo == 0 && bent == 0 && vibrato == 0 && glide == 0) return;
        if (wait <= 0) push += (bendTo - push) * 57 / SR;  // a real bend takes 60 ms
        bent += (push - bent) * 57 / SR; glide -= glide * 300 / SR;
        vibrato += (vibratoTo - vibrato) * 12 / SR;
        wave += 5.1 / SR; wave -= std::floor(wave);
        if (bendTo == 0 && vibratoTo == 0 && bent < 1e-4 && vibrato < 1e-4) push = bent = vibrato = wave = 0;
        if (std::fabs(glide) < 1e-4) glide = 0;
        const double shrink = std::exp2(-(bent + glide + vibrato * 0.5 * (1 - std::cos(2 * PI * wave))) / 12);
        vert.bend(shrink); horiz.bend(shrink);
    }
    // The finger slides along the ringing string. Every fret on the way sounds, and rubbing them costs some of the note.
    void slide(int fret) {
        if (fret == to) return;
        to = fret; const int frets = std::abs(to - at);
        stepTime = SR * std::max(0.0175, 0.06 / std::max(2, frets)); stepLoss = SLIDE_LOSS / std::max(1, frets); stepIn = 0;
    }
    void nextFret() {
        const int goal = to, way = to > at ? 1 : -1;
        note(at + way, muted); to = goal; glide -= way; stepIn = stepTime;
        const double rub = std::pow(10, -stepLoss / 20 * period / stepTime);
        vert.gain *= rub; horiz.gain *= rub;
        if (at == to) resting = stepTime;                             // then the finger lies still again
    }
    // Hammer-on or pull-off: the ringing string changes length at once, and the finger adds a little pluck of its own.
    void legato(int fret, double strength, double lossPart = 1) {
        if (fret == at) return;
        const Finger& h = fret > at ? HAMMER : PULL; const int frets = std::abs(fret - at), way = fret - at;
        note(fret, muted); glide = -way; resting = 0.01 * SR;
        const double rub = std::pow(10, -h.loss * lossPart / 20 * period / resting);
        vert.gain *= rub; horiz.gain *= rub;
        pluckAt = std::pow(2, -frets / 12.0);                        // the place of the other fret, on the string as it is now
        const double pull = h.strength * strength; force += force > 50 ? -pull : pull;
        brighten(pull, h.bright);
    }
    // The pick comes back and lies on the ringing string. At fret, because the hand may have moved.
    void land(int fret) {
        note(fret, 0);
        const double t = TREMOLO.hush * std::sqrt(82.41 / spec.freq), f = SR / period, B = spec.stiffness * std::pow(2, fret / 6.0);
        vert.tune(f * 1.0001, B, t, t / 2, 0); horiz.tune(f * apart, B, t, t / 2, 0);
    }
    // One stroke of a tremolo. A bend or a vibrato goes on through it.
    void stroke(double strength) {
        strength *= TREMOLO.strength * std::pow(82.41 / spec.freq, TREMOLO.lighter);
        pluckAt = touching = vert.touch = horiz.touch = 0; scrape = strength;
        force += force > 50 ? -strength : strength;
        brighten(strength, TREMOLO.bright / spec.bright * (muted == PALM ? PALM_LOSS.bright : 1));
    }
    // A finger touches the open string over a fret: half way, a third or a quarter along. It leaves soon after the pluck.
    void harmonic(int fret) {
        vert.node = horiz.node = std::round(1 / (1 - std::pow(2, -fret / 12.0)));
        vert.touch = horiz.touch = TOUCH.hold; touching = TOUCH.seconds * SR;
    }
    void octave(double strength) { grip(OCTAVE, 2, OCTAVE.place, strength); }
    // Which harmonic a pinch leaves at this fret: the player finds the nearest place that rings, and moves the hand high on the neck.
    static int squeal(int fret) { return std::max(3, static_cast<int>(std::lround(THUMB * std::pow(2, -fret / 12.0)))); }
    void pinch(double strength) {
        const int node = squeal(at);
        grip(PINCH, node, PINCH.place / node, strength);
        horiz.touch *= THUMB_SIDE; touching *= std::sqrt(period * 440 / SR);
    }
    void grip(const Octave& o, double node, double place, double strength) {
        vert.node = horiz.node = node; vert.touch = horiz.touch = o.hold; touching = o.seconds * SR;
        pluckAt = place; brighten(strength, o.bright / spec.bright);
    }
    void brighten(double strength, double more) {
        const double bright = (2500 + 9000 * strength) * spec.bright * more * std::pow(period * spec.freq / SR, spec.dull); // harder is brighter
        tip1.set(bright); tip2.set(bright * 1.6);
    }
    // The pick holds the string and lets go at once. Letting go is a step in force.
    void pluck(double strength) {
        pluckAt = touching = vert.touch = horiz.touch = 0;
        force += force > 50 ? -strength : strength;                  // pick the other way before it grows too big to be exact
        scrape = strength; push = bent = vibrato = wave = glide = resting = 0; wait = 0.045 * SR;
        brighten(strength, muted == PALM ? PALM_LOSS.bright : 1);
    }
    // Returns the force on the bridge; pickup gets what the pickup hears. shake: what the moving bridge gives back.
    double step(double pickPos, double& pickup, double shake) {
        finger();
        scrape -= scrape * 350 / SR;
        const double f = tip2.lp(tip1.lp(force)) + scrapeHp.hp(rng.bi()) * scrape * noise;
        pick.write(f);
        if (pluckAt > 0) pickPos = pluckAt;
        // One wave goes straight to the bridge; the other visits the fret first and comes back inverted.
        double in = f - pick.read(std::max(1.0, period * (1 - pickPos)));
        if (mark < 1) in = mark * in + (1 - mark) * (f - settle.lp(f));   // part of the pluck leaves no trace of its place
        up = vert.step(in + give * shake);
        const double v = (1 - side) * up + side * horiz.step(in);
        tap.write(v);
        for (const Coil& c : coils) pickup += c.level * (tap.read(c.early) - tap.read(c.late));
        return v;
    }
};

// =============================================================================
//  3. THE GUITAR AND THE PLAYER
// =============================================================================

// bend and vibrato in semitones. Without a pluck: mute 0 stops the string, mute 1 only moves the finger.
// way: how the note comes about. Slide and Legato need no pluck: the finger goes to this fret; with string -1, all strings played
// last go up or down by this many frets. Legato with a pluck uses the pick only if the string is not ringing. Harmonic is a pluck of the open string, with a finger touching it over this fret.
// Octave is an artificial harmonic: the note of the fret, sounding an octave higher. Pinch is the squeal of rock guitar.
// Tremolo and Trill go on for as long as the key is held; a Trill goes up by step frets and back (down, if step is negative).
enum class Way { Plain, Slide, Legato, Harmonic, Octave, Pinch, Tremolo, Trill };
struct Event { double t; int string, fret; double strength, mute; bool pluck; double bend = 0, vibrato = 0; Way way = Way::Plain; int step = 0; };
using Score = std::vector<Event>;

// Frets from the 6th (lowest) string to the 1st; -1 = not played.
using Frets = std::vector<int>;

static thread_local Rng strumHand;                                   // no two strums are quite alike
static void strum(Score& s, double t, const Frets& c, double strength, bool down = true, double mute = 1, double spread = 0.011) {
    int k = 0;
    for (int i = 0; i < 6; ++i) {
        const int str = down ? i : 5 - i;
        if (c[str] < 0) continue;
        s.push_back({t + k++ * spread * (0.8 + 0.4 * strumHand.uni()), str, c[str], strength * (0.85 + 0.3 * strumHand.uni()), mute, true});
    }
}
static void stop(Score& s, double t) { for (int i = 0; i < 6; ++i) s.push_back({t, i, 0, 0, 0, false}); }

static const Frets Em{0, 2, 2, 0, 0, 0}, C{-1, 3, 2, 0, 1, 0}, G{3, 2, 0, 0, 0, 3}, D{-1, -1, 0, 2, 3, 2};

struct Pickup { double pos; bool humbucker; };                       // distance from the bridge: 0 = bridge, 1 = nut
struct Position {                                                    // one position of the pickup switch
    const char* name;
    std::vector<double> level;                                       // one per pickup; a minus sign turns its phase around
    double peakHz, q;                                                // the coils and the cable ring here, and cut what is above
    double pick = 0;                                                 // where the hand goes to pick here; 0 = pickPos of the guitar
};
struct Resonance { double f, q, now, before; };                       // its strength: from this sample and the one before
struct Guitar {
    const char *name, *about;
    bool acoustic;
    std::vector<StringSpec> strings;                                 // 6th to 1st
    double pickPos;
    std::vector<Pickup> pickups;                                     // neck to bridge
    std::vector<Position> positions;
    int start;                                                       // the position it is known for
    bool still = false;                                              // the picking hand stays put; otherwise it follows the fretting hand
    std::vector<Resonance> body = {};                                // acoustic only; empty = the hand-made one
    Drain drain = {};
    double side = 0.25, sideDrain = 0.4;                             // how much of the swing is sideways, and how much of that the wood drains
    double scrape = 0.03;                                            // noise of the pick on the string; a fingertip makes less
    double mark = 1;                                                 // how much of the place of the pick is heard: 1 = some harmonics vanish, less = they only weaken
    double linger = 0;                                               // how many times longer the sideways swing sounds, at every pitch; 0 = 1.8 in the lows, 1.3 in the highs
    double sympathy = 0.002;                                         // how much the strings move the bridge, which makes the others ring; 0 = not at all
    Drain air = {};                                                  // the air inside the body drains the strings too, as the top does
    double apart = 0.9998;                                           // tuning of the sideways swing: the further from 1, the faster the two beat against each other
    std::vector<int> spread = {};                                    // the wood spreads each pulse of the string over some ms: delays at 48 kHz, which leave every harmonic as loud as it was
};

// scale in inches, gauge of the 1st string in thousandths of an inch, sustain compared with the first electric.
static std::vector<StringSpec> electricStrings(double scale, double gauge, double sustain) {
    std::vector<StringSpec> v = {{ 82.41, 8e-5, 12, 1.3}, {110.00, 5e-5, 11, 1.3}, {146.83, 3e-5, 10, 1.2},
                                 {196.00, 6e-5, 9, 1.1}, {246.94, 3e-5, 8, 1.0}, {329.63, 1e-5, 7, 0.9}};
    for (StringSpec& s : v) {
        s.stiffness *= std::pow(25.5 / scale, 4) * std::pow(gauge / 10, 2);     // short, thick strings are stiffer
        s.t60 *= sustain; s.t60hi *= sustain;
    }
    return v;
}

// In the style of well-known guitars: typical dimensions, then tuned by measuring. Add your own at the end.
static const std::vector<Guitar>& guitars() {
    static const std::vector<Guitar> list = {
        {"Acoustic", "Steel strings on a wooden body, no amplifier", true,
         {{ 82.41, 1.2e-4, 6.0, 0.70}, {110.00, 9e-5, 5.5, 0.70}, {146.83, 6e-5, 5.0, 0.65},
          {196.00, 5e-5, 4.2, 0.60}, {246.94, 6e-5, 3.4, 0.55}, {329.63, 2e-5, 2.8, 0.50}},
         0.22, {}, {{"none", {}, 0, 0}}, 0},
        {"First Electric", "Where this project began: one coil, near the bridge", false, electricStrings(25.5, 10, 1),
         0.13, {{0.09, false}}, {{"bridge", {1}, 3800, 1.8}}, 0},
        {"Single-coil Three", "In the style of a Fender Stratocaster: glassy, hollow in between", false, electricStrings(25.5, 10, 0.9),
         0.14, {{0.250, false}, {0.152, false}, {0.063, false}},
         {{"neck", {0.62, 0, 0}, 4600, 2.6}, {"neck + middle", {0.36, 0.42, 0}, 5200, 2.4}, {"middle", {0, 0.72, 0}, 4600, 2.6},
          {"middle + bridge", {0, 0.42, 0.62}, 5200, 2.4}, {"bridge", {0, 0, 1.1}, 4500, 2.6}}, 3},
        {"Twang Plank", "In the style of a Fender Telecaster: bright, biting bridge pickup", false, electricStrings(25.5, 10, 0.95),
         0.11, {{0.245, false}, {0.058, false}},
         {{"neck", {0.58, 0}, 3400, 1.6}, {"both", {0.34, 0.68}, 4400, 2.0}, {"bridge", {0, 1.35}, 4000, 3.0}}, 2},
        {"Humbucker Classic", "In the style of a Gibson Les Paul: thick and warm, short scale", false, electricStrings(24.75, 10, 1.2),
         0.15, {{0.245, true}, {0.075, true}},
         {{"neck", {0.85, 0}, 2700, 1.5}, {"both", {0.48, 0.75}, 3100, 1.5}, {"bridge", {0, 1.4}, 3000, 1.7}}, 0},
        {"Metal Machine", "In the style of an Ibanez RG: hot humbuckers, thin strings", false, electricStrings(25.5, 9, 1.05),
         0.09, {{0.235, true}, {0.060, true}},
         {{"neck", {1.45, 0}, 2900, 1.4}, {"both", {0.8, 1.35}, 3100, 1.4}, {"bridge", {0, 2.3}, 2600, 1.6}}, 2},
        {"Out-of-phase '59", "In the style of Greeny, Kirk Hammett's 1959 Les Paul", false, electricStrings(24.75, 10, 1.2),
         0.15, {{0.245, true}, {0.075, true}},
         {{"neck", {0.85, 0}, 2900, 1.6}, {"both, out of phase", {-0.55, 0.95}, 3400, 1.7}, {"bridge", {0, 1.4}, 3200, 1.8}}, 1},
        // Numbers fitted to EGFxSet: https://zenodo.org/records/7044411 (CC BY 4.0). It holds none of the recordings.
        {"Measured Three", "Fitted to recordings of a real Fender Stratocaster", false,
         {{ 82.41, 1.51e-4, 4.9, 4.15, 68, 0.14}, {110.00, 8.9e-5, 9.0, 0.60, 68, 0.21}, {146.83, 5.3e-5, 6.5, 0.15, 4, 0.69},
          {196.00, 1.02e-4, 6.5, 1.00, 30, 0.38}, {246.94, 2.75e-5, 4.9, 0.96, 8, 5.06}, {329.63, 1.53e-5, 2.8, 4.55, 8, 5.06}},
         0.160, {{0.254, false}, {0.151, false}, {0.064, false}},
         {{"neck", {0.774, 0, 0}, 3050, 2.21, 0.218}, {"neck + middle", {0.549, 0.549, 0}, 4089, 1.29, 0.160},
          {"middle", {0, 1.06, 0}, 3155, 1.50, 0.128}, {"middle + bridge", {0, 0.76, 0.76}, 3506, 3.12, 0.149},
          {"bridge", {0, 0, 1.57}, 2741, 1.74, 0.168}}, 0, true, {}, {}, 0.40, 0.4, 0.03, 0.25, 2.5},
        // Numbers fitted to Meta Steel Guitar (CC0): https://github.com/facebookincubator/Meta-open-sound. No recordings here either.
        {"Measured Acoustic", "Fitted to recordings of a real steel-string acoustic", true,
         {{ 82.41, 1.09e-4, 7.6, 0.83, 23.4}, {110.00, 5.2e-5, 8.3, 0.67, 13.5}, {146.83, 4.1e-5, 12.2, 0.78, 11.9},
          {196.00, 3.2e-5, 14.5, 1.74, 14.7}, {246.94, 4.8e-5, 12.7, 7.30, 18.6}, {329.63, 2.1e-5, 5.3, 3.75, 4.1}},
         0.197, {}, {{"none", {}, 0, 0}}, 0, true,
         {{78.9, 1.04, 0.001033, 0.00268}, {99.2, 7.51, -0.007384, 0.01149}, {192.5, 14.59, -0.05295, 0.007057},
          {196.2, 0.80, -0.04035, -0.03472}, {700.2, 5.18, -0.6087, 0.5377}, {1083.7, 3.21, 0.256, -1.276},
          {1152.0, 2.50, 1.582, 0.4036}, {1684.0, 5.01, 1.346, -1.244}, {2698.0, 2.56, 8.299, -7.737},
          {3532.2, 6.03, 4.371, -5.707}, {6126.3, 1.82, -32.54, 25.29}, {7588.0, 1.27, 62.48, -0.04389}},
         {193.3, 11.6, 40}},
        // Numbers fitted to Meta Nylon Guitar (CC0), from the same place. No recordings here either.
        {"Measured Nylon", "Fitted to recordings of a real nylon-string guitar", true,
         {{ 82.41, 1.82e-5, 9.0, 0.81, 10.9, 0.36, 0, 0.45}, {110.00, 1.35e-5, 11.5, 1.24, 10.2, 0.51, 0, 0.49}, {146.83, 1.49e-5, 11.0, 2.02, 8.7, 0.36, 0, 0.55},
          {196.00, 1.50e-4, 10.9, 0.37, 24.6, 0.30, 0, 0.50}, {246.94, 7.42e-5, 7.0, 0.53, 18.1, 0.42, 0, 0.37}, {329.63, 4.97e-5, 4.9, 0.85, 18.1, 0.71, 1.5, 0.35}},
         0.235, {}, {{"none", {}, 0, 0}}, 0, true,
         {{95.0, 38.61, -0.5327, 0.5329}, {159.3, 7.42, -0.1813, 0.1581}, {191.1, 23.12, 1.348, -1.358},
          {316.4, 9.95, 1.051, -1.019}, {407.6, 41.93, 0.2745, -0.2674}, {508.1, 7.03, 0.6295, -0.5572},
          {1256.7, 4.43, 1.615, -1.572}, {1760.6, 2.15, -1.218, 0.7571}, {3190.6, 2.99, 2.892, -3.663},
          {4838.7, 2.62, -4.998, -2.565}, {7087.7, 0.80, -185.3, 222.1}, {9286.3, 0.80, 390.7, -382.3}},
         {188.6, 11.2, 133}, 0.052, 0.12, 0.0079, 0.7},
        // Numbers fitted to EG-IPT: https://zenodo.org/records/15205644 (CC BY 4.0). It holds none of the recordings.
        {"Measured Horns", "Fitted to recordings of a real Gibson SG Standard", false,
         {{ 82.41, 1.55e-04, 9.0, 8.00, 50, 0.13}, {110.00, 8.00e-05, 9.0, 0.30, 10, 0.19}, {146.83, 6.50e-05, 6.0, 0.30, 10, 0.42},
          {196.00, 1.46e-04, 11.2, 8.00, 50, 0.88}, {246.94, 5.90e-05, 7.5, 3.50, 25, 2.03}, {329.63, 2.90e-05, 7.5, 1.50, 25, 2.03}},
         0.19, {{0.228, true}, {0.060, true}},
         {{"neck", {0.917, 0}, 1556, 1.58, 0.19}, {"both", {1.08, 0.746}, 1729, 1.42, 0.10},
          {"bridge", {0, 2.82}, 1263, 1.15, 0.19}}, 1, true, {}, {}, 0.50, 0.4, 0.03, 0.57, 2.5},
        // Numbers fitted to Guitar-TECHS, player 1: https://zenodo.org/records/14963133 (CC BY 4.0). It holds none of the recordings.
        {"Measured Flats", "Fitted to recordings of a real Ibanez PF300, flat-wound strings", false,
         {{ 82.41, 2.80e-04, 4.6, 3.49, 300, 0.06, 0.00, 0.27}, {110.00, 1.55e-04, 9.6, 0.11, 46, 0.16, 0.24, 0.43}, {146.83, 8.20e-05, 7.7, 0.16, 35, 0.19, 0.00, 0.36},
          {196.00, 5.00e-05, 9.3, 0.24, 14, 0.23, 0.00, 0.53}, {246.94, 6.50e-05, 20.0, 1.42, 27, 0.48, 0.26, 0.49}, {329.63, 2.10e-05, 5.0, 1.56, 15, 0.62, 0.37, 0.18}},
         0.124, {{0.063, true}}, {{"bridge", {4.37}, 2336, 1.25}}, 0, true, {}, {}, 0.50, 0.4, 0.03, 0.42, 2.0},
        // Numbers fitted to the 15 notes of a 2017 Martin HD-28 recorded by Jeff Learman (CC0): https://github.com/sfzinstruments/Discord-SFZ-GM-Bank. It holds none of the recordings.
        {"Measured Rosewood", "Fitted to recordings of a real Martin HD-28", true,
         {{ 82.41, 1.10e-04, 7.9, 1.41, 10.5, 0.74, 0, 0.44}, {110.00, 5.14e-05, 9.2, 2.58, 19.7, 0.46, 0, 0.35}, {146.83, 3.70e-05, 8.8, 1.57, 10.9, 0.53, 0, 0.33},
          {196.00, 3.14e-05, 23.1, 3.01, 21.4, 0.80, 0, 0.30}, {246.94, 7.13e-05, 7.9, 2.98, 14.9, 0.40, 0, 0.35}, {329.63, 2.50e-05, 6.3, 3.45, 12.6, 0.44, 0, 0.28}},
         0.13, {}, {{"none", {}, 0, 0}}, 0, true,
         {{96.4, 20.93, -0.0001034, 0.0001085}, {140.0, 4.21, -0.0001059, 8.603e-05}, {171.4, 11.25, -0.0001563, 0.0001196}, {253.6, 5.37, 0.0001014, -8.421e-05},
          {343.0, 19.33, 0.0001779, -0.0001723}, {377.4, 4.78, -0.00045, 0.0004454}, {493.5, 8.66, 0.0006138, -0.0007068}, {550.0, 2.19, -0.0008556, 0.001012},
          {819.1, 3.17, -3.008e-05, -0.000157}, {1468.4, 3.35, 0.001921, -0.002082}, {2417.2, 3.10, 0.001412, -0.004481}, {3503.2, 2.49, -0.007489, 0.005232},
          {6841.4, 2.31, -0.0004307, 0.01079}, {13542.9, 1.07, 0.2341, -0.05993}},
         {172.5, 18.0, 150}, 0.10, 0.10, 0.003, 0.80, 0.0, 0.002, {96.8, 24.0, 60}, 0.9993, {8, 41, 53}},
    };
    return list;
}

// What the screen shows of a string.
struct StringView { int fret = 0; double level = 0; bool bent = false, shaking = false; };

// Plays notes one sample at a time.
class Player {
public:
    Player(const Guitar& g, int position) : pickPos(g.positions[position].pick > 0 ? g.positions[position].pick : g.pickPos), still(g.still) {
        struct Place { double pos, level; };
        std::vector<Place> places; double farthest = 0;
        for (size_t p = 0; p < g.pickups.size(); ++p) {
            const double part = g.positions[position].level[p], pos = g.pickups[p].pos;
            if (part == 0) continue;
            if (g.pickups[p].humbucker) { places.push_back({pos - 0.014, part / 2}); places.push_back({pos + 0.014, part / 2}); }
            else places.push_back({pos, part});
        }
        for (const Place& p : places) farthest = std::max(farthest, p.pos);
        for (int i = 0; i < 6; ++i) {
            str[i].vert.drain = str[i].horiz.drain = g.drain;
            str[i].vert.air = str[i].horiz.air = g.air;
            str[i].horiz.drain.loss *= g.sideDrain; str[i].horiz.air.loss *= g.sideDrain;      // the top moves up and down, not sideways
            str[i].side = g.side; str[i].noise = g.scrape; str[i].mark = g.mark; str[i].linger = g.linger; str[i].sympathy = g.sympathy; str[i].apart = g.apart;
            str[i].init(g.strings[i], 0x1234567u * (i + 1));
            // A wave passes the far coils first, then the near ones, the bridge, and all of them again.
            const double half = SR / g.strings[i].freq / 2;          // pickups do not move with the fret
            for (const Place& p : places) str[i].coils.push_back({1 + half * (farthest - p.pos), half * (farthest + p.pos), p.level});
        }
    }
    // Carries on with the strings of the same guitar as they ring now, heard through these pickups.
    void takeOver(const Player& from) {
        for (int i = 0; i < 6; ++i) {
            auto coils = std::move(str[i].coils);
            str[i] = from.str[i]; str[i].coils = std::move(coils);
            latest[i] = from.latest[i]; fret[i] = from.fret[i]; level[i] = from.level[i]; bend[i] = from.bend[i]; vibrato[i] = from.vibrato[i]; rest[i] = from.rest[i]; bell[i] = from.bell[i];
        }
        again = from.again; once = from.once; away = from.away; back = from.back;
        carryOn(from);
    }
    // Plays the notes the other one still had to play.
    void carryOn(const Player& from) {
        std::copy(from.next, from.next + 6, next); score = from.score; n = from.n; lastPluck = from.lastPluck;
    }
    void clear() { score.clear(); for (Pending& p : next) p.t = -1; once.clear(); }
    // While the key is held, a tremolo or a trill goes on.
    void hold(bool on) { held = on; }
    StringView view(int i) const { return {fret[i], level[i], str[i].bendTo > 0, str[i].vibratoTo > 0}; }
    // Event times count from now.
    void add(const Score& s) {
        for (Event e : s) { e.t += n / SR; score.push_back(e); }
        std::stable_sort(score.begin(), score.end(), [](const Event& a, const Event& b) { return a.t < b.t; });
    }
    // Bends the strings that were played last; the others follow the score.
    void finger(double bendBy, double vibratoBy) {
        for (int i = 0; i < 6; ++i) {
            str[i].bendTo = latest[i] && bendBy > 0 ? bendBy : bend[i];
            str[i].vibratoTo = latest[i] && vibratoBy > 0 ? vibratoBy : vibrato[i];
        }
    }
    // Returns the bridge or the pickup signal.
    double step(bool usePickup) {
        const double t = n++ / SR;
        size_t k = 0;
        for (; k < score.size() && score[k].t <= t; ++k) {
            const Event& e = score[k];
            if (e.way == Way::Slide || (e.way == Way::Legato && (!e.pluck || rings(e)))) { go(e, t); continue; }
            if (e.way == Way::Trill && !e.pluck) { trill(e); continue; }
            if (e.pluck) once.clear();
            if (e.pluck && e.way == Way::Tremolo) { stroke(e, t); continue; }
            if (e.pluck) { str[e.string].note(e.way == Way::Harmonic ? 0 : e.fret, 0); next[e.string] = {t + HUSH, e}; rest[e.string] = PLAYED; }
            else if (e.mute == 1) move(e);
            else         { str[e.string].note(e.fret, 0.25); next[e.string].t = -1; rest[e.string] = t; }
        }
        if (k) score.erase(score.begin(), score.begin() + static_cast<std::ptrdiff_t>(k));
        if (!once.empty() && t >= again) repeat(t);
        double bridge = 0, pickup = 0, all = 0;
        // The bridge gives way to the sum of the strings, so it takes from the loud ones what it gives to the others: it can never build up.
        for (const String& q : str) all -= q.give * q.up;
        for (int i = 0; i < 6; ++i) {
            if (next[i].t >= 0 && t >= next[i].t) {
                const bool harmonic = next[i].e.way == Way::Harmonic, octave = next[i].e.way == Way::Octave, pinch = next[i].e.way == Way::Pinch;
                str[i].note(harmonic ? 0 : next[i].e.fret, next[i].e.mute);
                if (next[i].e.way == Way::Tremolo) str[i].stroke(next[i].e.strength);
                else str[i].pluck(next[i].e.strength * (harmonic ? TOUCH.strength : octave ? OCTAVE.strength : pinch ? PINCH.strength : 1));
                if (harmonic) str[i].harmonic(next[i].e.fret);
                if (octave) str[i].octave(next[i].e.strength * OCTAVE.strength);
                if (pinch) str[i].pinch(next[i].e.strength * PINCH.strength);
                bell[i] = harmonic;
                fret[i] = next[i].e.fret;
                move(next[i].e); settle(t, next[i].e.mute);
                if (t - lastPluck > 0.06) std::fill(latest, latest + 6, false);     // closer together is one chord
                latest[i] = true; lastPluck = t; next[i].t = -1;
                if (next[i].e.way == Way::Tremolo || next[i].e.way == Way::Trill) {       // may go on
                    if (std::none_of(once.begin(), once.end(), [&](const Event& o) { return o.string == i; })) once.push_back(next[i].e);
                    again = t + (next[i].e.way == Way::Trill ? TRILL.first : TREMOLO.gap * ((back ? 1.04 : 0.96) + 0.12 * (hand.uni() - 0.5)) - TREMOLO.land); away = false;
                }
            }
            const double v = str[i].step(still ? pickPos * SR / str[i].spec.freq / str[i].period : pickPos, pickup, all);
            level[i] = std::max(level[i] * FALL, std::fabs(v));
            bridge += v;
        }
        return usePickup ? pickup : bridge;
    }
private:
    void stroke(const Event& e, double t) {
        const bool ringing = rest[e.string] == PLAYED && level[e.string] > 0.02;
        if (ringing) str[e.string].land(e.fret); else str[e.string].note(e.fret, 0);
        next[e.string] = {t + (ringing ? TREMOLO.land : HUSH), e}; rest[e.string] = PLAYED;
    }
    void trill(const Event& e) { fret[e.string] = e.fret; str[e.string].legato(e.fret, e.strength * TRILL.strength, TRILL.loss); }
    // The next stroke of a tremolo or the next note of a trill, if the key is still held. A trill ends on the note it began with.
    void repeat(double t) {
        const bool trilling = once[0].way == Way::Trill;
        if (!held && !(trilling && away)) { once.clear(); return; }
        if (trilling) {
            Event e = once[0]; away = !away; e.fret += away ? e.step : 0; trill(e);
            again = t + TRILL.gap * (0.9 + 0.2 * hand.uni());
        } else {
            back = !back;                                             // down and up are not quite alike, in time or in strength
            const double strength = (back ? 0.92 : 1.08) * (0.85 + 0.3 * hand.uni());
            for (Event e : once) { e.strength *= strength; stroke(e, t); }
            again = 1e18;                                             // until the pick lets go
        }
    }
    // Can a finger make this note from the one that sounds now?
    bool rings(const Event& e) const {
        const int i = e.string;
        return rest[i] == PLAYED && next[i].t < 0 && !bell[i] && fret[i] != e.fret && level[i] > 0.02;
    }
    void go(const Event& e, double t) {
        for (int i = 0; i < 6; ++i) if (e.string < 0 && latest[i] && (fret[i] + e.fret < 0 || fret[i] + e.fret > 22)) return;   // off the neck
        for (int i = 0; i < 6; ++i) if (e.string == i || (e.string < 0 && latest[i] && !bell[i])) {
            fret[i] = e.string < 0 ? fret[i] + e.fret : e.fret;
            if (next[i].t >= 0) next[i].e.fret = fret[i];
            else if (e.way == Way::Slide) str[i].slide(fret[i]); else str[i].legato(fret[i], e.strength);
        }
        if (e.string >= 0) { std::fill(latest, latest + 6, false); latest[e.string] = true; lastPluck = t; }
    }
    void move(const Event& e) {
        str[e.string].bendTo = bend[e.string] = e.bend; str[e.string].vibratoTo = vibrato[e.string] = e.vibrato;
    }
    // The palm lies on the strings at rest too. Without it they are open again, once the hand that stopped them has left.
    void settle(double t, double mute) {
        for (int i = 0; i < 6; ++i) if (t - rest[i] > 0.5 && str[i].muted != mute) str[i].note(0, mute);
    }
    static constexpr double PLAYED = 1e18;
    static constexpr double HUSH = 0.012;                            // the hand touches the string before the next note
    struct Pending { double t = -1; Event e{}; };
    double pickPos; bool still; String str[6]; Pending next[6]; Score score;
    static constexpr double FALL = 1 - 12 / SR;                      // the level shown falls this fast
    bool latest[6]{}, bell[6]{}; int fret[6]{};                       // bell: it sounds a harmonic
    double level[6]{}, bend[6]{}, vibrato[6]{}, lastPluck = -1;
    double rest[6] = {-1, -1, -1, -1, -1, -1};                       // since when each string is at rest; PLAYED = it is not
    std::vector<Event> once; double again = 0; bool away = false, back = false, held = false; Rng hand;      // what goes on while the key is held, and when the next one comes
    uint64_t n = 0;
};

constexpr double BEND = 2, VIBRATO = 0.66;                           // semitones
constexpr char SOLO_KEY = ',', TUNE_KEY = '/', REPEAT_KEY = '\\';

// =============================================================================
//  4. BODY AND AMPLIFIER
// =============================================================================

// Down to 48 kHz, first removing what does not fit.
class Decimator {
public:
    Decimator() {
        const double fc = 2 * 20500 / SR;
        for (int i = 0; i < TAPS; ++i) {
            const double m = i - (TAPS - 1) / 2.0, p = 2 * PI * i / (TAPS - 1);
            h[i] = (m == 0 ? fc : std::sin(PI * fc * m) / (PI * m)) * (0.42 - 0.5 * std::cos(p) + 0.08 * std::cos(2 * p));
            sum += h[i];
        }
    }
    void push(double x) { pos = (pos + TAPS - 1) % TAPS; past[pos] = past[pos + TAPS] = static_cast<float>(x); }
    double read() const {
        double s = 0;
        for (int i = 0; i < TAPS; ++i) s += h[i] * past[pos + i];
        return static_cast<float>(s / sum);
    }
private:
    static constexpr int TAPS = 161;
    double h[TAPS], sum = 0;
    float past[2 * TAPS]{};                                          // newest first, stored twice so it never wraps
    int pos = 0;
};

// The guitar body: the air inside, the top plate and many smaller resonances.
class Body {
public:
    explicit Body(const std::vector<Resonance>& measured, const std::vector<int>& spread = {}) {
        for (int d : spread) { late.push_back({Delay(), d}); late.back().line.init(d); }
        if (!measured.empty()) {
            for (const Resonance& m : measured) { Mode x; x.f.resonance(m.f, m.q, m.now, m.before, RATE); x.l = x.r = 1; modes.push_back(x); }
            return;
        }
        hollow = 0.25;
        add(102, 9, 0.6, 0); add(196, 12, 0.55, 0.05); add(285, 14, 0.4, -0.1); add(390, 16, 0.5, 0.1); add(480, 16, 0.4, -0.15);
        Rng rng;
        for (double f = 570; f < 9000; f *= 1.07 + 0.05 * rng.uni()) {
            const double pan = 0.5 * rng.bi(), sign = rng.uni() < 0.5 ? -1 : 1, size = 0.35 + 0.4 * rng.uni(), q = 10 + 8 * rng.uni();
            add(f, q, sign * size * std::pow(f / 570, 0.35), pan);
        }
        direct.set(1500, RATE);
    }
    void run(double x, double& l, double& r) {
        for (Late& a : late) { const double was = a.line.read(a.by), y = was - SPREAD * x; a.line.write(x + SPREAD * y); x = y; }
        l = r = hollow * direct.hp(x);
        for (Mode& m : modes) { const double y = m.f.run(x); l += y * m.l; r += y * m.r; }
    }
private:
    static constexpr double SPREAD = 0.57;
    struct Mode { Biquad f; double l, r; };
    struct Late { Delay line; int by; };
    std::vector<Mode> modes;
    std::vector<Late> late;
    OnePole direct; double hollow = 0;
    void add(double f, double q, double gain, double pan) {
        Mode m; m.f.bandpass(f, q, RATE); m.l = gain * (1 - pan); m.r = gain * (1 + pan); modes.push_back(m);
    }
};

struct AmpSpec { const char* name; double lowCut, drive1, drive2, live; };   // live: peak level while playing; distortion sounds louder
static const AmpSpec AMPS[] = {{"clean", 70, 0.35, 0.8, 0.7}, {"crunch", 110, 2.6, 1.8, 0.5}, {"high gain", 140, 9, 5, 0.35}, {"measured", 0, 0, 0, 0.7}};
constexpr int AMP_COUNT = 4, MEASURED_AMP = 3;

// A real amplifier, all controls in the middle: an EVH 5150 III (50 W, 6L6) into a Mesa 4x12" cabinet, heard by a Shure SM57 2.5 cm away. It was so clean that
// resonances alone describe it. Fitted to EG-IPT: https://zenodo.org/records/15205644 (CC BY 4.0). It holds none of the recordings.
static const std::vector<Resonance>& measuredAmp() {
    static const std::vector<Resonance> list = {
        {102.4, 1.85, 0.0005104, 0.00186}, {104.3, 1.82, -0.001978, -0.0006102}, {178.6, 0.78, -0.00467, 0.0002951}, {187.4, 0.58, -0.0007914, 0.006786},
        {580.0, 4.77, -0.00102, 0.00117}, {749.7, 4.80, 0.0006389, -0.0002333}, {1892.9, 4.34, -0.04676, 0.05863}, {2230.5, 2.89, 0.3875, -0.4129},
        {3199.2, 7.62, 0.1634, -0.1228}, {4373.9, 4.67, -0.313, 0.4216}, {5515.9, 8.24, -0.06094, 0.06869}, {7151.3, 12.41, -0.004477, -0.004404}};
    return list;
}

// Two tube stages and a guitar speaker, which has hardly any treble.
class Amp {
public:
    explicit Amp(const AmpSpec& spec) : a(spec) {
        lowCut.set(a.lowCut); between.set(60); dull.set(7000); dc.set(20); spkLow.set(75);
        spk1.lowpass(4600, 0.9, SR); spk2.lowpass(5200, 0.7, SR); thump.bandpass(115, 1.2, SR); bite.bandpass(2600, 1.1, SR);
    }
    double run(double x) {
        double y = lowCut.hp(x);
        y = std::tanh(a.drive1 * y + 0.25) - std::tanh(0.25);         // lopsided on purpose: even harmonics
        y = std::tanh(a.drive2 * between.hp(dull.lp(y)));
        y = spkLow.hp(dc.hp(y));
        y = y + 0.5 * thump.run(y) + 0.8 * bite.run(y);
        return spk2.run(spk1.run(y));
    }
private:
    AmpSpec a;
    Biquad spk1, spk2, thump, bite;
    OnePole lowCut, between, dull, dc, spkLow;
};

// A small room.
class Room {
public:
    explicit Room(double wetness) : wet(wetness) {
        for (int i = 0; i < 4; ++i) { d[i].init(len[i] * RATE); lp[i].set(3500, RATE); }
    }
    void run(double& l, double& r) {
        double f[4], sum = 0;
        for (int i = 0; i < 4; ++i) { f[i] = lp[i].lp(d[i].read(len[i] * RATE)) * 0.86; sum += f[i]; }
        for (int i = 0; i < 4; ++i) d[i].write((i & 1 ? r : l) * 0.5 + f[i] - 0.5 * sum);
        l += wet * (f[0] + f[2] - f[3]); r += wet * (f[1] + f[3] - f[2]);
    }
private:
    static constexpr double len[4] = {0.0297, 0.0371, 0.0411, 0.0437};
    double wet; Delay d[4]; OnePole lp[4];
};

struct Setup { int guitar = 0, position = 0, amp = 0; };
static Setup setup(int guitar, int amp) { return {guitar, guitars()[guitar].start, amp}; }

// A guitar with everything it is plugged into.
class Rig {
public:
    explicit Rig(const Setup& s)
        : guitar(s.guitar), acoustic(guitars()[s.guitar].acoustic), player(guitars()[s.guitar], s.position), amp(AMPS[s.amp]), real(!acoustic && s.amp == MEASURED_AMP), body(real ? measuredAmp() : guitars()[s.guitar].body, guitars()[s.guitar].spread), room(acoustic ? 0.20 : 0.15) {
        const Position& p = guitars()[s.guitar].positions[s.position];
        if (!acoustic) coil.lowpass(p.peakHz, p.q, SR);
    }
    void takeOver(const Rig& from) { if (from.guitar == guitar) player.takeOver(from.player); else player.carryOn(from.player); }
    void clear() { player.clear(); }
    void add(const Score& s) { player.add(s); }
    StringView view(int i) const { return player.view(i); }
    void finger(double bend, double vibrato) { player.finger(bend, vibrato); }
    void hold(bool on) { player.hold(on); }
    void step(double& l, double& r) {
        for (int i = 0; i < OVER; ++i) {
            const double x = static_cast<float>(player.step(!acoustic));
            down.push(acoustic ? x : real ? coil.run(x) : amp.run(coil.run(x)));
            if (i == 0) l = r = down.read();
        }
        if (acoustic || real) { const double x = l; body.run(x, l, r); }
        room.run(l, r);
    }
    double gain = 1;                                                 // for live playing, see liveRig()
private:
    int guitar; bool acoustic;
    Player player; Biquad coil; Amp amp; Decimator down; bool real; Body body; Room room;
};

// Plays a chord on a copy to find how loud it gets, so every setup plays at about the same level.
static std::unique_ptr<Rig> liveRig(const Setup& s) {
    auto rig = std::make_unique<Rig>(s);
    Rig trial = *rig; Score chord;
    for (int i = 0; i < 6; ++i) chord.push_back({i * 0.011, i, Em[i], 0.6, 1, true});
    trial.add(chord);
    double peak = 1e-9, power = 1e-18, l, r;
    for (int n = 0; n < RATE / 2; ++n) { trial.step(l, r); peak = std::max({peak, std::fabs(l), std::fabs(r)}); power += (l * l + r * r) / RATE; }
    // Acoustic: the attack stands far above the rest of the note, so equal peaks would sound much softer than an electric.
    rig->gain = guitars()[s.guitar].acoustic ? 0.23 / std::sqrt(power) : AMPS[s.amp].live / peak;
    return rig;
}

// =============================================================================
//  5. WAV FILES
// =============================================================================

class WavWriter {
public:
    bool open(const std::string& path) {
        f = std::fopen(path.c_str(), "wb");
        if (!f) return false;
        n = 0; header(); return true;
    }
    void write(const float* x, size_t samples) {
        if (!f) return;
        std::vector<unsigned char> b(samples * 2);
        for (size_t i = 0; i < samples; ++i) {
            int v = static_cast<int>(std::lround(clampd(x[i], -1, 1) * 32767));
            b[2 * i] = static_cast<unsigned char>(v & 255); b[2 * i + 1] = static_cast<unsigned char>((v >> 8) & 255);
        }
        std::fwrite(b.data(), 1, b.size(), f); n += static_cast<uint32_t>(b.size());
    }
    void close() { if (f) { std::fseek(f, 0, SEEK_SET); header(); std::fclose(f); f = nullptr; } }
    ~WavWriter() { close(); }
private:
    FILE* f = nullptr; uint32_t n = 0;
    void u32(uint32_t v) { unsigned char b[4] = {(unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24)}; std::fwrite(b, 1, 4, f); }
    void u16(uint16_t v) { unsigned char b[2] = {(unsigned char)v, (unsigned char)(v >> 8)}; std::fwrite(b, 1, 2, f); }
    void header() {
        std::fwrite("RIFF", 1, 4, f); u32(36 + n); std::fwrite("WAVEfmt ", 1, 8, f);
        u32(16); u16(1); u16(2); u32(RATE); u32(RATE * 4); u16(4); u16(16);
        std::fwrite("data", 1, 4, f); u32(n);
    }
};

struct Stereo { std::vector<float> l, r; };

static bool save(const std::string& path, const Stereo& s) {
    float peak = 1e-9f;
    for (size_t n = 0; n < s.l.size(); ++n) peak = std::max({peak, std::fabs(s.l[n]), std::fabs(s.r[n])});
    std::vector<float> both(s.l.size() * 2);
    for (size_t n = 0; n < s.l.size(); ++n) { both[2 * n] = s.l[n] * 0.89f / peak; both[2 * n + 1] = s.r[n] * 0.89f / peak; }
    WavWriter w;
    if (!w.open(path)) { std::fprintf(stderr, "Cannot write %s\n", path.c_str()); return false; }
    w.write(both.data(), both.size());
    std::printf("%s  (%.1f s)\n", path.c_str(), s.l.size() / static_cast<double>(RATE));
    return true;
}

// =============================================================================
//  6. LIVE AUDIO OUTPUT: from Firing Order, talks straight to the operating system
// =============================================================================

using FillFn = std::function<void(float* stereo, int frames)>;
constexpr int BLOCK = 256;                // small, so a key sounds soon after it is pressed

static void toPcm(const float* in, int16_t* out, int n) {
    for (int i = 0; i < n; ++i) out[i] = static_cast<int16_t>(std::lround(clampd(in[i], -1, 1) * 32767));
}

#if defined(_WIN32)
class AudioOut {
public:
    bool start(FillFn fn, std::string& err) {
        fill = std::move(fn);
        WAVEFORMATEX wf{}; wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 2; wf.nSamplesPerSec = RATE;
        wf.wBitsPerSample = 16; wf.nBlockAlign = 4; wf.nAvgBytesPerSec = RATE * 4;
        ev = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        if (waveOutOpen(&dev, WAVE_MAPPER, &wf, reinterpret_cast<DWORD_PTR>(ev), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
            err = "no Windows audio output device could be opened"; return false;
        }
        run = true;
        th = std::thread([this] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); flushDenormals();
            std::vector<float> f(BLOCK * 2);
            for (int i = 0; i < NB; ++i) {
                hdr[i] = WAVEHDR{}; hdr[i].lpData = reinterpret_cast<LPSTR>(pcm[i]); hdr[i].dwBufferLength = BLOCK * 4;
                waveOutPrepareHeader(dev, &hdr[i], sizeof(WAVEHDR)); hdr[i].dwFlags |= WHDR_DONE;
            }
            while (run) {
                bool any = false;
                for (auto& h : hdr) if (h.dwFlags & WHDR_DONE) {
                    fill(f.data(), BLOCK); toPcm(f.data(), reinterpret_cast<int16_t*>(h.lpData), BLOCK * 2);
                    h.dwFlags &= ~static_cast<DWORD>(WHDR_DONE); waveOutWrite(dev, &h, sizeof(WAVEHDR)); any = true;
                }
                if (!any) WaitForSingleObject(ev, 50);
            }
        });
        return true;
    }
    void stop() {
        if (!run) return;
        run = false; SetEvent(ev); th.join();
        waveOutReset(dev); for (auto& h : hdr) waveOutUnprepareHeader(dev, &h, sizeof(WAVEHDR));
        waveOutClose(dev); CloseHandle(ev);
    }
    ~AudioOut() { stop(); }
private:
    static constexpr int NB = 5;
    HWAVEOUT dev = nullptr; HANDLE ev = nullptr; WAVEHDR hdr[NB]{}; int16_t pcm[NB][BLOCK * 2]{};
    std::thread th; std::atomic<bool> run{false}; FillFn fill;
};

#elif defined(__APPLE__)
class AudioOut {
public:
    bool start(FillFn fn, std::string& err) {
        fill = std::move(fn);
        AudioStreamBasicDescription d{}; d.mSampleRate = RATE; d.mFormatID = kAudioFormatLinearPCM;
        d.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
        d.mBytesPerPacket = d.mBytesPerFrame = 4; d.mFramesPerPacket = 1; d.mChannelsPerFrame = 2; d.mBitsPerChannel = 16;
        if (AudioQueueNewOutput(&d, cb, this, nullptr, nullptr, 0, &q) != noErr) { err = "no macOS audio output could be opened"; return false; }
        run = true;
        for (int i = 0; i < 4; ++i) { AudioQueueBufferRef b; AudioQueueAllocateBuffer(q, BLOCK * 4, &b); cb(this, q, b); }
        AudioQueueStart(q, nullptr); return true;
    }
    void stop() { if (run) { run = false; AudioQueueStop(q, true); AudioQueueDispose(q, true); } }
    ~AudioOut() { stop(); }
private:
    static void cb(void* u, AudioQueueRef q, AudioQueueBufferRef b) {
        auto* self = static_cast<AudioOut*>(u); if (!self->run) return;
        flushDenormals(); float f[BLOCK * 2]; self->fill(f, BLOCK);
        toPcm(f, static_cast<int16_t*>(b->mAudioData), BLOCK * 2);
        b->mAudioDataByteSize = BLOCK * 4; AudioQueueEnqueueBuffer(q, b, 0, nullptr);
    }
    AudioQueueRef q = nullptr; std::atomic<bool> run{false}; FillFn fill;
};

#else   // Linux: ALSA, loaded at run time so no -dev package is needed (works with PipeWire / PulseAudio too)
static void alsaSilent(const char*, int, const char*, int, const char*, ...) {}

class AudioOut {
public:
    bool start(FillFn fn, std::string& err) {
        fill = std::move(fn);
        lib = dlopen("libasound.so.2", RTLD_NOW);
        if (!lib) { err = "libasound.so.2 (ALSA) is not installed"; return false; }
        auto open = reinterpret_cast<int (*)(void**, const char*, int, int)>(dlsym(lib, "snd_pcm_open"));
        auto params = reinterpret_cast<int (*)(void*, int, int, unsigned, unsigned, int, unsigned)>(dlsym(lib, "snd_pcm_set_params"));
        writei = reinterpret_cast<long (*)(void*, const void*, unsigned long)>(dlsym(lib, "snd_pcm_writei"));
        recover = reinterpret_cast<int (*)(void*, int, int)>(dlsym(lib, "snd_pcm_recover"));
        closeFn = reinterpret_cast<int (*)(void*)>(dlsym(lib, "snd_pcm_close"));
        // ALSA prints its own complaints to stderr; keep them off the screen.
        auto quiet = reinterpret_cast<int (*)(void*)>(dlsym(lib, "snd_lib_error_set_handler"));
        if (quiet) quiet(reinterpret_cast<void*>(&alsaSilent));
        if (!open || !params || !writei || !recover || !closeFn || open(&pcm, "default", 0, 0) < 0) { err = "no ALSA output device could be opened"; return false; }
        if (params(pcm, 2 /*S16_LE*/, 3 /*interleaved*/, 2, RATE, 1, 45000) < 0) { closeFn(pcm); err = "the audio device refused 48 kHz stereo"; return false; }
        run = true;
        th = std::thread([this] {
            flushDenormals();
            std::vector<float> f(BLOCK * 2); std::vector<int16_t> s(BLOCK * 2);
            while (run) {
                fill(f.data(), BLOCK); toPcm(f.data(), s.data(), BLOCK * 2);
                int done = 0;
                while (done < BLOCK && run) {
                    long r = writei(pcm, s.data() + done * 2, static_cast<unsigned long>(BLOCK - done));
                    if (r < 0) { if (recover(pcm, static_cast<int>(r), 1) < 0) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); break; } }
                    else done += static_cast<int>(r);
                }
            }
        });
        return true;
    }
    void stop() { if (run) { run = false; th.join(); closeFn(pcm); } }
    ~AudioOut() { stop(); }
private:
    void *lib = nullptr, *pcm = nullptr;
    long (*writei)(void*, const void*, unsigned long) = nullptr;
    int (*recover)(void*, int, int) = nullptr; int (*closeFn)(void*) = nullptr;
    std::thread th; std::atomic<bool> run{false}; FillFn fill;
};
#endif

// =============================================================================
//  7. KEYBOARD AND SCREEN
// =============================================================================

static std::atomic<bool> g_quit{false};

// Send a UTF-8 string to the terminal in one go.
static void screenWrite(const std::string& s) {
#if defined(_WIN32)
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    DWORD done = 0;
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), w.data(), static_cast<DWORD>(n), &done, nullptr);
#else
    std::fwrite(s.data(), 1, s.size(), stdout); std::fflush(stdout);
#endif
}

struct WindowSize { int columns = 80, rows = 24; };
static WindowSize terminalSize() {
    WindowSize s;
#if defined(_WIN32)
    CONSOLE_SCREEN_BUFFER_INFO b;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &b)) s = {b.srWindow.Right - b.srWindow.Left + 1, b.srWindow.Bottom - b.srWindow.Top + 1};
#else
    winsize w{};
    if (ioctl(1, TIOCGWINSZ, &w) == 0 && w.ws_col > 0) s = {w.ws_col, w.ws_row};
#endif
    return s;
}

enum Key { KUp = 1000, KDown, KLeft, KRight };

// Is a key held? Some terminals (Git Bash, VS Code) never say so: they send a quick down and up
// for every repeat. Then it counts as held until the repeats stop.
class Hold {
public:
    void key(bool isDown) {
        const auto now = Clock::now();
        if (isDown) { if (!down) since = now; down = true; return; }
        if (down && now - since < std::chrono::milliseconds(20))      // too quick for a finger
            until = now + std::chrono::milliseconds(now < until ? 140 : 650);
        else until = now;
        down = false;
    }
    bool on() const { return down || Clock::now() < until; }
private:
    using Clock = std::chrono::steady_clock;
    bool down = false; Clock::time_point since{}, until{};
};

class Console {
public:
#if defined(_WIN32)
    static bool available() { DWORD m; return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &m) && GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &m); }
    Console() {
        hin = GetStdHandle(STD_INPUT_HANDLE); hout = GetStdHandle(STD_OUTPUT_HANDLE);
        GetConsoleMode(hin, &oldIn); GetConsoleMode(hout, &oldOut);
        SetConsoleMode(hin, ENABLE_EXTENDED_FLAGS);
        SetConsoleMode(hout, oldOut | 0x0001 | 0x0004 /*ANSI colours*/);
        enter();
    }
    ~Console() { leave(); SetConsoleMode(hin, oldIn); SetConsoleMode(hout, oldOut); }
    std::vector<int> poll() {
        std::vector<int> keys; DWORD n = 0;
        while (GetNumberOfConsoleInputEvents(hin, &n) && n > 0) {
            INPUT_RECORD r; DWORD got = 0; if (!ReadConsoleInputW(hin, &r, 1, &got) || !got) break;
            if (r.EventType == FOCUS_EVENT && !r.Event.FocusEvent.bSetFocus) { std::fill(isDown, isDown + 256, false); std::fill(holds, holds + 128, Hold()); }
            if (r.EventType != KEY_EVENT) continue;
            const auto& k = r.Event.KeyEvent; const bool down = k.bKeyDown != 0; WORD vk = k.wVirtualKeyCode;
            if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) vk = static_cast<WORD>('0' + vk - VK_NUMPAD0);
            if (vk >= 256) continue;
            if (down) character[vk] = k.uChar.UnicodeChar;
            if (const int c = lower(vk == '9' || vk == '0' ? vk : character[vk])) holds[c].key(down);
            const bool volume = vk == VK_UP || vk == VK_DOWN, repeat = down && isDown[vk] && !volume;
            isDown[vk] = down;
            if (!down || repeat) continue;                           // one press is one note
            if (vk == VK_UP) keys.push_back(KUp); else if (vk == VK_DOWN) keys.push_back(KDown);
            else if (vk == VK_LEFT) keys.push_back(KLeft); else if (vk == VK_RIGHT) keys.push_back(KRight);
            else if (k.uChar.UnicodeChar) keys.push_back(k.uChar.UnicodeChar);
        }
        return keys;
    }
    bool held(int key) const { return holds[lower(key)].on(); }
private:
    Hold holds[128];
    bool isDown[256]{}; int character[256]{};
    HANDLE hin, hout; DWORD oldIn = 0, oldOut = 0;
#else
    static bool available() { return isatty(0) && isatty(1); }
    Console() {
        tcgetattr(0, &old); termios t = old; t.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO); t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
        tcsetattr(0, TCSANOW, &t); enter();
    }
    ~Console() { leave(); tcsetattr(0, TCSANOW, &old); }
    std::vector<int> poll() {                                        // a held key repeats here: the terminal sends it again
        std::vector<int> keys; char b[256];
        const ssize_t n = read(0, b, sizeof b);
        for (ssize_t i = 0; i < n; ++i) {
            if (b[i] == 27 && i + 2 < n && (b[i + 1] == '[' || b[i + 1] == 'O')) {
                const char c = b[i += 2];
                if (c >= 'A' && c <= 'D') { const int k[4] = {KUp, KDown, KRight, KLeft}; keys.push_back(k[c - 'A']); }
            } else {
                keys.push_back(static_cast<unsigned char>(b[i]));
                if (const int c = lower(b[i])) { holds[c].key(true); holds[c].key(false); }
            }
        }
        return keys;
    }
    bool held(int key) const { return holds[lower(key)].on(); }
private:
    Hold holds[128];
    termios old{};
#endif
    static int lower(int key) { return key >= 'A' && key <= 'Z' ? key + 32 : key > 0 && key < 128 ? key : 0; }
    static void enter() { screenWrite("\x1b[?1049h\x1b[?25l\x1b[2J"); }
    static void leave() { screenWrite("\x1b[0m\x1b[?25h\x1b[?1049l"); }
};

// =============================================================================
//  8. LIVE PLAYING
// =============================================================================

// Frets for each chord key: 1 to 8.
struct NamedChord { const char* name; Frets frets; };
static const NamedChord CHORDS[8] = {
    {"Em", Em}, {"G", G}, {"C", C}, {"D", D}, {"Am", {-1, 0, 2, 2, 1, 0}},
    {"E", {0, 2, 2, 1, 0, 0}}, {"A", {-1, 0, 2, 2, 2, 0}}, {"F", {1, 3, 3, 2, 1, 1}}};

// Notes above the open low E, in semitones. Two rows of E minor pentatonic: it is hard to hit a wrong note.
static const char ROW_LOW[] = "asdfghjkl", ROW_HIGH[] = "qwertyuiop", ROW_POWER[] = "zxcvbnm";
static const int  LOW[]  = {12, 15, 17, 19, 22, 24, 27, 29, 31}, HIGH[] = {24, 27, 29, 31, 34, 36, 39, 41, 43, 46};
static const int  POWER[] = {0, 3, 5, 7, 8, 10, 12};                 // E G A B C D E

static const int  OPEN[6] = {0, 5, 10, 15, 19, 24};
// Harmonics: which row plays them over which fret, and how many semitones above the open string they sound.
struct Touched { const char* row; int fret, above; };
static const Touched TOUCHED[3] = {{ROW_HIGH, 7, 19}, {ROW_LOW, 12, 12}, {ROW_POWER, 5, 24}};

static int keyIn(const char* row, int key) {
    const char* p = key > 0 && key < 128 ? std::strchr(row, key) : nullptr;
    return p ? static_cast<int>(p - row) : -1;
}

// Semitones above the open low E.
static std::string noteName(int semitones) {
    static const char* names[12] = {"E", "F", "F#", "G", "G#", "A", "A#", "B", "C", "C#", "D", "D#"};
    return names[semitones % 12];
}

enum class Bells { Off, Natural, Artificial, Pinch };                // what the harmonics key chose
// What a note does while its key is held.
enum class Repeat { Off, Tremolo, Trill };

struct Hand {
    Repeat repeat = Repeat::Off;
    int held = 0;                                                    // the key to hold for it
    bool damped = false, down = true, legato = false;
    Bells bells = Bells::Off;
    int chord = 0;
    // The notes for a key; empty if the key plays nothing.
    Score play(int key, std::string& label) {
        Score s; int i;
        const double mute = damped ? PALM : 1;
        if (bells == Bells::Natural && key != '[' && key != ']') {                  // a row for each fret, a key for each string; the chord keys strum them all
            if ((key >= '1' && key <= '8') || key == ' ') {
                for (int k = 0; k < 6; ++k) s.push_back({k * 0.03, k, 12, 0.6, 1, true, 0, 0, Way::Harmonic});
                label = "Harmonics, fret 12";
            }
            for (const Touched& t : TOUCHED) if ((i = keyIn(t.row, key)) >= 0 && i < 6) {
                s.push_back({0, i, t.fret, 0.7, 1, true, 0, 0, Way::Harmonic});
                label = noteName(OPEN[i] + t.above) + ", harmonic over fret " + std::to_string(t.fret);
            }
            return s;
        }
        if ((key >= '1' && key <= '8') || key == ' ') {               // space strums the last chord again, down and up in turn
            down = key == ' ' ? !down : true;
            if (key != ' ') chord = key - '1';
            const NamedChord& c = CHORDS[chord];
            strike(s, c.frets, down ? 0.6 : 0.45, down, mute, 0.009);
            label = std::string(c.name) + (down ? " down" : " up");
        } else if (key == '[' || key == ']') {                        // slides what was played last
            s.push_back({0, -1, key == ']' ? 2 : -2, 0, 1, false, 0, 0, Way::Slide});
            label = key == ']' ? "slide up" : "slide down";
        } else if ((i = keyIn(ROW_POWER, key)) >= 0) {
            const int root = POWER[i];
            strike(s, {root, root + 2, root + 2, -1, -1, -1}, 0.8, true, mute, 0.004);
            label = noteName(root) + "5";
            if (repeat == Repeat::Tremolo) { for (Event& e : s) if (e.pluck) { e.way = Way::Tremolo; e.strength *= 1.7; } held = key; label += ", tremolo"; }
        } else if ((i = keyIn(ROW_LOW, key)) >= 0 || (i = keyIn(ROW_HIGH, key)) >= 0) {
            const int note = keyIn(ROW_LOW, key) >= 0 ? LOW[i] : HIGH[i];
            int str = 5; while (OPEN[str] > note) --str;
            if (legato && lastString >= 0) {                          // stay on the string if the fingers reach
                const int there = note - OPEN[lastString];
                if (there >= 0 && there <= 22 && std::abs(there - lastFret) <= 4) str = lastString;
            }
            lastString = str; lastFret = note - OPEN[str];
            if (bells == Bells::Artificial) {                         // they are much quieter, so the pick works harder
                s.push_back({0, str, note - OPEN[str], 1, 1, true, 0, 0, Way::Octave});
                label = noteName(note) + ", an octave up";
                return s;
            }
            if (bells == Bells::Pinch) {
                s.push_back({0, str, note - OPEN[str], 0.6, 1, true, 0, 0, Way::Pinch});
                label = noteName(note) + ", pinched";
                return s;
            }
            if (repeat != Repeat::Off) {                              // a trill goes to the next note of E minor; the soft strokes of a tremolo get a harder hand
                held = key;
                const int step = trillStep(note, note - OPEN[str]);
                if (repeat == Repeat::Tremolo) s.push_back({0, str, note - OPEN[str], 1.2, mute, true, 0, 0, Way::Tremolo});
                else s.push_back({0, str, note - OPEN[str], 0.6, mute, true, 0, 0, Way::Trill, step});
                label = noteName(note) + (repeat == Repeat::Tremolo ? ", tremolo" : " and " + noteName(note + step) + ", trill");
                return s;
            }
            s.push_back({0, str, note - OPEN[str], 0.6, mute, true, 0, 0, legato ? Way::Legato : Way::Plain});
            label = noteName(note);
        }
        return s;
    }
    // To the next note of E minor: B to C and F# to G are one fret, the others two. On the last fret it goes to the note below.
    static int trillStep(int note, int fret) { const int above = (note + 1) % 12, step = above == 0 || above == 7 ? 1 : 2; return fret + step > 22 ? -2 : step; }
private:
    int lastString = -1, lastFret = 0;
    static void strike(Score& s, const Frets& f, double strength, bool down, double mute, double spread) {
        for (int i = 0; i < 6; ++i) if (f[i] < 0) s.push_back({0, i, 0, 0, 0, false});   // silence the strings it leaves out
        strum(s, 0, f, strength, down, mute, spread);
    }
};

// The rig being played. The audio thread owns it.
class Stage {
public:
    explicit Stage(std::unique_ptr<Rig> first) : rig(std::move(first)) {}
    void add(const Score& s) { rig->add(s); }
    void clear() { rig->clear(); if (leaving) leaving->clear(); }     // forgets the notes still to come
    StringView view(int i) const { return rig->view(i); }
    void finger(bool bend, bool vibrato) {
        for (Rig* r : {rig.get(), leaving.get()}) if (r) r->finger(bend ? BEND : 0, vibrato ? VIBRATO : 0);
    }
    void hold(bool on) { for (Rig* r : {rig.get(), leaving.get()}) if (r) r->hold(on); }      // the key of a tremolo or a trill is down
    // A new pickup or amp keeps the strings ringing; a new guitar starts silent and plays on. Wait for done() first.
    void change(std::unique_ptr<Rig> next) {
        next->takeOver(*rig);
        leaving = std::move(rig); rig = std::move(next); fade = 0;
    }
    // The rig that has faded out, or nothing.
    std::unique_ptr<Rig> done() { return fade >= 1 ? std::move(leaving) : nullptr; }
    bool changing() const { return leaving != nullptr; }
    void render(float* out, int frames, double volume) {
        for (int n = 0; n < frames; ++n) {
            double l, r; rig->step(l, r);
            level += (volume - level) * 0.002;
            l *= rig->gain; r *= rig->gain;
            if (leaving && fade < 1) {
                fade = std::min(1.0, fade + 1 / (0.02 * RATE));
                double a, b; leaving->step(a, b);
                l = l * fade + a * leaving->gain * (1 - fade); r = r * fade + b * leaving->gain * (1 - fade);
            }
            out[2 * n] = static_cast<float>(limit(l * level)); out[2 * n + 1] = static_cast<float>(limit(r * level));
        }
    }
private:
    std::unique_ptr<Rig> rig, leaving;
    double level = 0, fade = 1;
    static double limit(double x) {                                  // clean to 0.6, then rounds off
        const double a = std::fabs(x);
        if (a <= 0.6) return x;
        const double y = 0.6 + 0.38 * std::tanh((a - 0.6) / 0.38);
        return x < 0 ? -y : y;
    }
};

// Everything the screen shows.
struct View {
    Bells bells = Bells::Off;
    Repeat repeat = Repeat::Off;
    bool list = false;                                               // the list of guitars is open
    Setup setup; bool damped = false, legato = false, bend = false, vibrato = false, solo = false, tune = false;
    double volume = 0, out = 0, cpu = 0;
    std::string label;
    StringView strings[6];
    bool lit[128]{};                                                 // keys pressed a moment ago
};

// 256-colour codes.
enum Colour { Dim = 242, Faint = 238, Text = 252, Gold = 220, Blue = 75, Green = 114, Orange = 215, Purple = 176, Red = 203 };
static std::string ink(int colour) { return "\x1b[38;5;" + std::to_string(colour) + "m"; }
static std::string paper(int colour) { return "\x1b[48;5;" + std::to_string(colour) + "m"; }
static const std::string PLAIN = "\x1b[0m", BOLD = "\x1b[1m";

static std::string padded(std::string s, size_t width) { if (s.size() < width) s.append(width - s.size(), ' '); return s; }
static std::string chosen(const std::string& s, bool on, int colour) {
    return on ? BOLD + ink(16) + paper(colour) + " " + s + " " + PLAIN : ink(Dim) + " " + s + " " + PLAIN;
}
static std::string meter(double x, int width, int colour) {
    const int full = static_cast<int>(std::lround(clampd(x, 0, 1) * width));
    std::string s = ink(colour);
    for (int i = 0; i < width; ++i) { if (i == full) s += ink(Faint); s += "\u2501"; }
    return s + PLAIN;
}

// One key: its letter and what it plays.
static std::string keyCap(const View& v, char key, const std::string& what, int colour, bool on = false) {
    const char low = static_cast<char>(key >= 'A' && key <= 'Z' ? key + 32 : key);
    const std::string face = std::string(1, key) + " " + padded(what, 4);
    if (on || v.lit[static_cast<int>(low)]) return BOLD + ink(16) + paper(colour) + face + PLAIN + " ";
    return paper(236) + BOLD + ink(Text) + face.substr(0, 2) + "\x1b[22m" + ink(colour) + face.substr(2) + PLAIN + " ";
}

// The neck, 1st string on top as in tablature. A ringing string glows and fades with its sound.
static std::string neckLine(const View& v, int str) {
    static const int GLOW[7] = {Faint, 94, 136, 178, 214, 220, 228};
    const StringView& s = v.strings[str];
    const double loud = s.level > 1e-6 ? clampd(1 + std::log10(s.level / 0.8) / 1.8, 0, 1) : 0;
    const std::string glow = ink(GLOW[static_cast<int>(std::lround(loud * 6))]);
    const bool ringing = loud > 0.12;
    const std::string finger = BOLD + ink(231) + (s.bent ? "\u25B2" : s.shaking ? "\u2248" : "\u25CF") + "\x1b[22m" + glow;
    std::string o = "  " + ink(ringing ? Text : Dim) + "EADGBe"[str] + " " + (ringing && s.fret == 0 ? finger : " ") + ink(Text) + "\u2551" + glow;
    for (int f = 1; f <= 22; ++f) {
        o += "\u2500"; o += ringing && s.fret == f ? finger : "\u2500";
        o += ink(240) + "\u253C" + glow;
    }
    return o + PLAIN;
}

// The list of guitars, as many rows as there is room for; it scrolls to keep the chosen one in sight.
constexpr int LIST_ROWS = 12, LIST_TEXT = 54;
static std::vector<std::string> guitarList(int chosenOne, int room = LIST_ROWS) {
    const auto& all = guitars(); const int count = static_cast<int>(all.size()), rows = std::min(count, room);
    const int first = std::max(0, std::min(chosenOne - rows / 2, count - rows));
    std::vector<std::string> list;
    for (int i = first; i < first + rows; ++i) {
        std::string about = all[i].about;
        if (about.rfind("In the style of ", 0) == 0) about.replace(0, 15, "like");
        if (about.rfind("Fitted to recordings of ", 0) == 0) about.erase(0, 24);
        const char* edge = i == first && first > 0 ? "\u25B2" : i == first + rows - 1 && first + rows < count ? "\u25BC" : " ";     // there is more that way
        const std::string name = " " + padded(all[i].name, 19), what = padded(about.substr(0, LIST_TEXT), LIST_TEXT);
        list.push_back("  " + (i == chosenOne ? BOLD + ink(16) + paper(Gold) + name + what : paper(236) + ink(Text) + name + ink(Dim + 4) + what) + " " + edge + " " + PLAIN);
    }
    return list;
}

static std::string screen(const View& v) {
    const bool natural = v.bells == Bells::Natural;
    std::string o = "\x1b[H";
    const std::vector<std::string> list = v.list ? guitarList(v.setup.guitar) : std::vector<std::string>();
    size_t line = 0; constexpr size_t LIST_TOP = 3;                  // the open list lies over the rows below the guitar's name
    auto put = [&](const std::string& s) { o += (line >= LIST_TOP && line - LIST_TOP < list.size() ? list[line - LIST_TOP] : s) + "\x1b[K\r\n"; ++line; };
    const auto& all = guitars(); const Guitar& g = all[v.setup.guitar];

    put(BOLD + ink(Gold) + "  STRINGS" + PLAIN + ink(Dim) + "  simulated live       " + PLAIN + "volume " + meter(v.volume / 1.5, 12, Text)
        + "   sound " + meter(v.out > 1e-4 ? 1 + std::log10(v.out) / 2 : 0, 16, v.out > 0.9 ? Red : Green));
    put("");
    std::string row = "  guitar " + chosen(padded(g.name, 18) + (v.list ? "\u25B4" : "\u25BE"), true, Gold) + ink(Dim) + "  " + padded(std::to_string(v.setup.guitar + 1) + " of " + std::to_string(all.size()), 10);
    put(row + (v.list ? "play to hear each one" : "Backspace opens the list") + PLAIN);
    put("          " + ink(Dim) + g.about + PLAIN);
    put("");
    row = "  pickup ";
    if (g.acoustic) row += ink(Dim) + " none" + PLAIN;
    else for (size_t i = 0; i < g.positions.size(); ++i) row += chosen(g.positions[i].name, static_cast<int>(i) == v.setup.position, Blue);
    put(row);
    row = "  amp    ";
    if (g.acoustic) row += ink(Dim) + " none" + PLAIN;
    else for (int i = 0; i < AMP_COUNT; ++i) row += chosen(AMPS[i].name, i == v.setup.amp, Orange);
    put(row + (v.damped ? "    " + chosen("palm damping", true, Purple) : ""));
    put("");
    for (int i = 5; i >= 0; --i) put(neckLine(v, i));
    row = "      " + ink(Dim);
    for (int f = 1; f <= 22; ++f) row += f == 3 || f == 5 || f == 7 || f == 9 || f == 12 || f == 15 || f == 17 || f == 19 || f == 21 ? (f < 10 ? " " : "") + std::to_string(f) + " " : "   ";
    put(row + PLAIN);
    put("  " + BOLD + padded(v.label, 53) + PLAIN + (natural ? ink(Green) + "over frets 7, 12, 5" : v.bells == Bells::Artificial ? ink(Green) + "notes an octave up" : v.bells == Bells::Pinch ? ink(Green) + "notes pinched"
        : v.repeat != Repeat::Off ? ink(Green) + "hold a note for it" : ink(Blue) + "chords " + ink(Green) + "notes " + ink(Orange) + "power") + PLAIN);

    auto bell = [&](int fretRow, int i) { return i < 6 ? noteName(OPEN[i] + TOUCHED[fretRow].above) : std::string(); };
    row = "  ";
    for (int i = 0; i < 8; ++i) row += keyCap(v, static_cast<char>('1' + i), natural ? "all" : CHORDS[i].name, Blue);
    put(row + keyCap(v, '9', "bend", Purple, v.bend) + keyCap(v, '0', "vibr", Purple, v.vibrato) + keyCap(v, ';', "leg", Purple, v.legato));
    row = "   ";
    for (int i = 0; ROW_HIGH[i]; ++i) row += keyCap(v, static_cast<char>(ROW_HIGH[i] - 32), natural ? bell(0, i) : noteName(HIGH[i]), Green);
    row += keyCap(v, REPEAT_KEY, v.repeat == Repeat::Trill ? "tr" : "trem", Purple, v.repeat != Repeat::Off);
    row.pop_back();                                                  // no room for its last space
    put(row);
    row = "     ";
    for (int i = 0; ROW_LOW[i]; ++i) row += keyCap(v, static_cast<char>(ROW_LOW[i] - 32), natural ? bell(1, i) : noteName(LOW[i]), Green);
    put(row + keyCap(v, '.', v.bells == Bells::Artificial ? "art" : v.bells == Bells::Pinch ? "pinch" : "harm", Purple, v.bells != Bells::Off));
    row = "       ";
    for (int i = 0; ROW_POWER[i]; ++i) row += keyCap(v, static_cast<char>(ROW_POWER[i] - 32), natural ? bell(2, i) : noteName(POWER[i]) + "5", natural ? Green : Orange);
    put(row + keyCap(v, SOLO_KEY, "solo", Gold, v.solo) + keyCap(v, '[', "] sl", Purple, v.lit[']']) + keyCap(v, TUNE_KEY, "tune", Gold, v.tune));

    auto help = [](const char* key, const char* what) {
        size_t wide = 0; for (const char* p = key; *p; ++p) wide += (*p & 0xC0) != 0x80;
        return "  " + BOLD + key + PLAIN + ink(Dim) + " " + padded(what, 16 - wide) + PLAIN;      // columns of 19
    };
    if (v.list) {
        put(help("\u2191\u2193", "another guitar") + help("Enter", "keep it") + help("Esc", "go back"));
        return o + "\x1b[K\x1b[J";
    }
    put(help("\u2190\u2192", "guitar") + help("-", "pickup") + help("=", "amp") + help("\u2191\u2193", "volume"));
    if (v.cpu > 0.9) o += ink(Red) + "  This computer cannot keep up; build with optimisation" + PLAIN;
    else o += help("Space", "strum again") + help("Tab", "palm damping") + help("Enter", "silence") + help("Esc", "quit");
    return o + "\x1b[K\x1b[J";
}

// How a note of a tune begins: with the pick, by the fretting hand alone, by sliding there from the note before, or pinched into a squeal.
enum class By { Pick, Finger, Slide, Pinch };
// len in beats. shake: when the vibrato starts, as a part of the note; 1 = never.
struct Tune { double len; int string, fret; By by = By::Pick; double bend = 0, shake = 1; };

// A rock solo in E minor, 126 beats a minute: a palm-damped riff with harmonics, a tune with bends, the riff again, a run
// that climbs the neck without the pick, bends in unison, a high wail, a fall and a last chord. Two long notes are pinched, where
// the squeal lands two octaves above the note, so it stays in key.
static Score solo() {
    Score s; const double beat = 60 / 126.0;
    const By P = By::Pick, F = By::Finger, S = By::Slide, X = By::Pinch;
    auto at = [&](double b) { return 0.1 + b * beat; };
    auto quiet = [&](double b) { stop(s, at(b) - 0.012); };
    // The riff: low E with the palm, and power chords. A slide moves the chord that rings.
    auto chug = [&](double b) { quiet(b); strum(s, at(b), {0, 2, -1, -1, -1, -1}, 0.75, true, PALM, 0.003); };
    auto power = [&](double b, int root, double strength = 0.85) { quiet(b); strum(s, at(b), {root, root + 2, root + 2, -1, -1, -1}, strength, true, 1, 0.004); };
    auto shift = [&](double b, int root) { for (int i = 0; i < 3; ++i) s.push_back({at(b), i, root + (i ? 2 : 0), 0, 1, false, 0, 0, Way::Slide}); };
    auto chime = [&](double b, int fret, int first, int last) { for (int i = first; i <= last; ++i) s.push_back({at(b) + (i - first) * 0.018, i, fret, 1.2, 1, true, 0, 0, Way::Harmonic}); };
    auto riff = [&](double b, bool up) {
        power(b, 0); for (double c : {0.5, 0.75, 1.0}) chug(b + c);
        power(b + 1.5, 3); for (double c : {2.0, 2.25, 2.5}) chug(b + c);
        power(b + 3, up ? 5 : 7); shift(b + 3.5, up ? 7 : 5);
    };
    // A tune on one string at a time. A string rings on only while the next note needs it.
    auto tune = [&](double b, const std::vector<Tune>& notes) {
        for (size_t i = 0; i < notes.size(); ++i) {
            const Tune& n = notes[i]; const double t = at(b), end = at(b + n.len);
            const double strength = n.fret > 15 ? 1.8 : n.bend > 0 || n.len >= 1 ? 1.1 : 0.85;
            if (n.by == P || n.by == X) s.push_back({t, n.string, n.fret, strength, 1, true, n.bend, 0, n.by == X ? Way::Pinch : Way::Plain});
            else {
                s.push_back({t, n.string, n.fret, 0, 1, false, n.bend});       // lets go of the bend before
                s.push_back({t, n.string, n.fret, strength, 1, n.by == F, 0, 0, n.by == F ? Way::Legato : Way::Slide});
            }
            if (n.shake < 1) s.push_back({t + (end - t) * n.shake, n.string, n.fret, 0, 1, false, n.bend, VIBRATO});
            if (i + 1 == notes.size() || notes[i + 1].by == P || notes[i + 1].by == X || notes[i + 1].string != n.string) s.push_back({end - 0.012, n.string, n.fret, 0, 0, false});
            b += n.len;
        }
    };

    riff(0, true); riff(4, false); riff(8, true);
    power(12, 0); quiet(13); chime(13, 12, 2, 4); chime(14, 7, 2, 4); chime(15, 5, 2, 4); quiet(16);

    tune(16, {{1.5, 3, 14, P, BEND, 0.45}, {0.5, 4, 12}, {0.5, 4, 15}, {0.5, 4, 12, F}, {0.5, 3, 14}, {0.5, 3, 12, F},
              {1.5, 2, 14, X, 0, 0.4}, {0.25, 3, 7}, {0.75, 3, 14, S}, {1.5, 4, 15, P, BEND, 0.4},
              {0.5, 5, 12}, {0.25, 5, 15}, {0.25, 5, 12, F}, {0.5, 4, 15}, {0.5, 4, 15, P, BEND}, {0.5, 4, 12}, {1.5, 3, 14, P, 0, 0.35},
              {0.5, 4, 12}, {2, 5, 15, P, BEND, 0.4}, {0.5, 5, 15, F}, {0.5, 5, 12, F}, {0.5, 4, 15}});

    riff(32, true);
    power(36, 0); for (double c : {36.5, 36.75, 37.0}) chug(c);
    quiet(37.5); chime(37.5, 12, 3, 5); quiet(38.5); chime(38.5, 7, 3, 5); quiet(40);

    // The run: threes against fours, then up the 1st string, sliding to each new place.
    std::vector<Tune> run;
    for (int i = 0; i < 5; ++i) for (const Tune& n : {Tune{0.25, 5, 15}, Tune{0.25, 5, 12, F}, Tune{0.25, 4, 15}}) run.push_back(n);
    run.push_back({0.25, 4, 12, F});
    for (int low : {12, 15, 17, 19}) {
        const int high = low == 12 ? 15 : low == 15 ? 17 : low == 17 ? 19 : 22;
        run.push_back({0.25, 5, low, low == 12 ? P : S}); for (int fret : {high, low, high}) run.push_back({0.25, 5, fret, F});
    }
    tune(40, run);

    // Two strings, one note: the lower one is bent until they agree.
    double b = 48;
    for (int fret : {12, 15, 17}) for (double len : {1.0, 0.5, 0.5}) {
        const int low = fret + 2;
        s.push_back({at(b), 3, low, 1.2, 1, true, BEND}); s.push_back({at(b) + 0.006, 4, fret, 0.9, 1, true});
        for (int i : {3, 4}) s.push_back({at(b + len) - 0.012, i, 0, 0, 0, false});
        b += len;
    }
    // The wail, then all the way down. Much higher, a neck pickup would lie under the end of the string and hardly hear it.
    tune(54, {{4, 5, 17, P, BEND, 0.3}});
    std::vector<Tune> fall;
    const int box[5][3] = {{5, 15, 12}, {4, 15, 12}, {3, 14, 12}, {2, 14, 12}, {1, 14, 12}};
    for (const auto& x : box) for (int k = 0; k < 2; ++k) { fall.push_back({0.25, x[0], x[1], k ? F : P}); fall.push_back({0.25, x[0], x[2], F}); }
    tune(58, fall);
    tune(63, {{1, 0, 12, X, 0, 0.3}});

    for (double c : {64.0, 64.25, 64.5, 65.0, 65.25, 65.5}) chug(c);
    power(66, 3); power(67, 5); shift(67.5, 7);
    power(68, 0, 1); chime(69, 12, 3, 5); chime(71, 7, 3, 5);
    stop(s, at(76));
    std::stable_sort(s.begin(), s.end(), [](const Event& a, const Event& b) { return a.t < b.t; });
    return s;
}

// Greensleeves, an English tune from the 16th century, in the public domain. Arranged for this program in A minor, for the fingers:
// the tune on top, and under it a bass and broken chords. 16 bars of 6/8, counted in eighths.
struct Sung { double at; int string, fret; };
static const std::vector<std::vector<Sung>> GREEN_TUNE = {
    {{0, 4, 1}, {2, 4, 3}, {3, 5, 0}, {4.5, 5, 2}, {5, 5, 0}}, {{0, 4, 3}, {2, 4, 0}, {3, 3, 0}, {4.5, 3, 2}, {5, 4, 0}},
    {{0, 4, 1}, {2, 3, 2}, {3, 3, 2}, {4.5, 3, 1}, {5, 3, 2}}, {{0, 4, 0}, {2, 3, 1}, {3, 2, 2}, {5, 3, 2}},
    {{0, 4, 1}, {2, 4, 3}, {3, 5, 0}, {4.5, 5, 2}, {5, 5, 0}}, {{0, 4, 3}, {2, 4, 0}, {3, 3, 0}, {4.5, 3, 2}, {5, 4, 0}},
    {{0, 4, 1}, {1.5, 4, 0}, {2, 3, 2}, {3, 3, 1}, {4.5, 2, 4}, {5, 3, 1}}, {{0, 3, 2}},
    {{0, 5, 3}, {3, 5, 3}, {4.5, 5, 2}, {5, 5, 0}}, {{0, 4, 3}, {2, 4, 0}, {3, 3, 0}, {4.5, 3, 2}, {5, 4, 0}},
    {{0, 4, 1}, {2, 3, 2}, {3, 3, 2}, {4.5, 3, 1}, {5, 3, 2}}, {{0, 4, 0}, {2, 3, 1}, {3, 2, 2}},
    {{0, 5, 3}, {3, 5, 3}, {4.5, 5, 2}, {5, 5, 0}}, {{0, 4, 3}, {2, 4, 0}, {3, 3, 0}, {4.5, 3, 2}, {5, 4, 0}},
    {{0, 4, 1}, {1.5, 4, 0}, {2, 3, 2}, {3, 3, 1}, {4.5, 2, 4}, {5, 3, 1}}, {}};
static Score greensleeves() {
    static const std::vector<Sung> onA{{0, 1, 0}, {1, 2, 2}, {2, 3, 2}, {3, 1, 0}, {4, 2, 2}, {5, 3, 2}}, onG{{0, 0, 3}, {1, 2, 0}, {3, 1, 2}, {4, 2, 0}},
        low{{0, 1, 0}, {1, 2, 2}, {3, 1, 0}, {4, 2, 2}}, onE{{0, 0, 0}, {1, 2, 2}, {4, 1, 2}}, onC{{0, 1, 3}, {1, 2, 2}, {2, 3, 0}, {3, 4, 1}, {4, 3, 0}},
        turn{{0, 1, 0}, {1, 2, 2}, {3, 0, 0}}, rest{{0, 1, 0}, {1, 2, 2}, {2, 4, 1}, {3, 5, 0}, {4, 4, 1}, {5, 3, 2}};
    const std::vector<Sung>* under[15] = {&onA, &onG, &low, &onE, &onA, &onG, &turn, &rest, &onC, &onG, &low, &onE, &onC, &onG, &turn};
    Score s; const double eighth = 0.38; double t = 0.1, slow = 1;
    auto pluck = [&](double when, const Sung& n, double strength) { s.push_back({when, n.string, n.fret, strength, 1, true}); };
    int sung = -1;                                                   // the string that has the tune
    for (int bar = 0; bar < 15; ++bar) {
        if (bar == 14) slow = 1.18;                                  // the last bars take their time
        const std::vector<Sung>& below = *under[bar];
        for (int i : {0, 1}) if (i != below[0].string) s.push_back({t, i, 0, 0, 0, false});     // the old bass stops
        for (const Sung& n : below) pluck(t + n.at * eighth * slow, n, (n.at == 0 ? 0.42 : n.string < 2 ? 0.36 : 0.27) * (n.string == 0 && n.fret == 3 ? 0.7 : 1));   // the air in the body booms at that low G
        for (const Sung& n : GREEN_TUNE[bar]) {
            const double when = t + n.at * eighth * slow + 0.012;    // the thumb lands first
            if (sung >= 0 && sung != n.string) {
                bool busy = false; for (const Sung& b : below) if (b.string == sung && std::fabs(b.at - n.at) < 1) busy = true;
                if (!busy) s.push_back({when + 0.03, sung, 0, 0, 0, false});
            }
            pluck(when, n, (n.at == 0 ? 0.66 : n.at == 3 ? 0.6 : 0.5) * (n.string == 5 && n.fret == 3 ? 1.35 : 1)); sung = n.string;
        }
        t += 6 * eighth * slow;
    }
    // The last chord, one string after the other, and a harmonic on top.
    s.push_back({t, 0, 0, 0, 0, false});
    const Sung last[5] = {{0, 1, 0}, {0, 2, 2}, {0, 3, 2}, {0, 4, 1}, {0, 5, 0}};
    for (int i = 0; i < 5; ++i) pluck(t + i * 0.07, last[i], i == 2 ? 0.6 : 0.42);
    s.push_back({t + 6 * eighth, 5, 12, 0.6, 1, true, 0, 0, Way::Harmonic});
    stop(s, t + 5);
    std::stable_sort(s.begin(), s.end(), [](const Event& a, const Event& b) { return a.t < b.t; });
    return s;
}

// Matteo Carcassi (1792-1853), study in A major, opus 60 number 3, without the repeats. The notes come from the Mutopia Project,
// public domain, typeset by Jeff Covey from the edition of B. Schott's Soehne; the strings and frets were chosen here.
// One line for each bar of 4/4, three notes to the beat: string (0 = lowest) and fret. Bar 16 ends in four even notes.
static const char* const STUDY[24] = {
    "10 32 42 52 32 42 50 32 42 10 32 42",     "04 34 43 52 34 43 50 34 43 04 34 43",
    "00 34 43 55 34 43 54 34 43 00 34 43",     "10 36 45 57 36 45 55 36 45 10 36 45",
    "10 32 42 54 32 42 52 32 42 10 32 42",     "11 30 42 52 30 42 50 30 42 11 30 42",
    "12 24 32 50 24 32 12 24 32 44 24 32",     "00 31 40 50 31 40 22 -- -- -- -- --",
    "00 31 40 52 31 40 50 31 40 22 31 40",     "00 32 42 54 32 42 52 32 42 22 32 42",
    "00 33 42 53 33 42 52 33 42 22 33 42",     "00 34 43 55 34 43 54 34 43 22 34 43",
    "23 34 43 55 34 43 54 34 43 23 34 43",     "24 32 42 55 32 42 24 32 42 55 32 42",
    "20 37 47 57 37 47 20 37 47 58 37 47",     "09 3a 49 59 3a 49 36 37 40 50",
    "10 32 42 52 32 42 50 32 42 10 32 42",     "10 34 43 55 34 43 54 34 43 10 34 43",
    "10 31 40 52 31 40 50 31 40 10 31 40",     "10 36 45 57 36 45 55 36 45 27 36 45",
    "24 36 45 57 36 45 56 36 45 24 36 45",     "20 37 47 59 37 47 57 37 47 5a 37 47",
    "21 32 40 51 32 40 22 31 43 50 31 43",     "10 36 45 55 36 45 32 -- -- -- -- --"};
static Score study() {
    Score s; const double third = 60 / 72.0 / 3; double t = 0.1; int bass = -1;
    for (int bar = 0; bar < 24; ++bar) {
        const std::string line = STUDY[bar]; const int count = static_cast<int>(line.size() + 1) / 3;
        auto at = [&](int i) { return count == 12 || i < 6 ? i : 6 + (i - 6) * 1.5; };
        for (int i = 0; i < count; ++i) {
            const char a = line[i * 3], b = line[i * 3 + 1]; if (a == '-') continue;
            const int str = a - '0', fret = b == 'a' ? 10 : b - '0'; const bool first = i % 3 == 0, low = first && str < 3;
            const double slow = bar == 23 ? 1.25 : bar == 7 || bar == 15 ? 1.08 : 1, when = t + at(i) * third * slow;
            if (low && str != bass) { if (bass >= 0) s.push_back({when, bass, 0, 0, 0, false}); bass = str; }   // the old bass stops
            const bool tune = !low && (first || (count < 12 && i > 5));
            s.push_back({when, str, fret, tune ? 0.62 : low ? (i == 0 ? 0.45 : 0.36) : 0.27, 1, true});
        }
        t += 12 * third * (bar == 23 ? 1.25 : bar == 7 || bar == 15 ? 1.08 : 1);
    }
    stop(s, t + 2);
    std::stable_sort(s.begin(), s.end(), [](const Event& a, const Event& b) { return a.t < b.t; });
    return s;
}

// Isaac Albeniz (1860-1909), Rumores de la Caleta, malaguena, opus 71 number 6, written for the piano. The notes come from the Mutopia Project,
// public domain, typeset by David Surtees from the edition of Union Musical Espanola. This arrangement for guitar was made here: the sung bars
// and the call that opens the middle part are an octave lower, and what does not fit under the tune or in the hand was left out.
// One text for each different bar. First the time in 1/24 of a beat (base 36), then for each note a mark, the string (0 = lowest) and the fret.
// Marks: ! tune, ~ tune with a turn, . leading voice of the dance, - under. The two slow bars count in 1/6 of a beat.
static const char* const CALETA[] = {
    "0.10 4.0c 7.1c a.1g e.50 h.3e l.4e o.5h", "0.05 c.22.42 g.50 k.55 o.32", "0.23 6.33-43 c.30 i.33-43-50 o.22 u.33-43",
    "0.10 c.22.42 g.50 k.55 o.32", "0.20 4.22 8.23 c.25-33-43 g.32 k.33 o.35-43-50 s.33 w.32", "0.20 4.22 8.23 c.25-33-43 g.32 k.33 o.41 s.33 w.32",
    "0.20 6.23 c.25-33-43 o.33-43-50", "0.20 6.22 c.23-33-43-50 i.30 o.32-43-50 u.33", "0.30 6.32 c.23-43-50 i.30 o.22-43-50 u.23",
    "0.20 6.22 c.13-43-50 i.20 o.11-43-50 u.13", "0.23 c.33-43-50 o.30 u.22", "0-10 c-22!50 g-32 k-42 o-45!53", "0-10 c-33-43!51 o-22 u!53 x!51",
    "0-10!50 c-22 g-32 k-42 o!43 u!50", "0-10!51 c-33-43 o-22!53", "0-10!51 4!53 8!51 c-22!50 g-32 k-42 o", "0-10!43 4!50 8!43 c-15-23!35 o!33",
    "0.20 6.23 c.25-33-43-50 o.33-43-50", "0-10!53 c-33!51 o-22 u!53 x!51", "0-10 6!42 c-22!43 i!50 o-33!53 u!51",
    "0-10!50 4!51 8!50 c-22!43 g-32 k o", "0-10!42 6!43 c-22!50 i!51 o-33!55 u!53", "0-10!41 4!43 8!41 c-20!33 i!23 o!13 u!11",
    "0.10 6.22 c.42.55 i.55", "0.10.22.32.42.55", "0!55 o!53", "0~55 o!53", "0~55 f!53 i!55 l!53 o!51 r!43 u!33 x!30",
    "0-01!51 6-32-41 c-13 i-32-41 o-32 u-32-41", "0-01 6-32-41 c-13 i-32-41 o-32 u-32-41", "0-18!58 6-3a-4a c-08!5a i!5c o-1c!5d u-3a-4a",
    "0-0d 6-3a-4a c-2a f-4a!5b i!5d l!5b o-3a!5a r!5b u!5d x!5b", "0-28!5a 6-3a-4b c-18 i-3a-4b o-2c u-3a-4b",
    "0-28 6-3a-4b c-18 i-3a-4b o-2c u-3a-4b", "0-28!4b 6-2c-3a c-18!58 i!5a o-2c-3a-4b!5d", "0-08 6-39-4b c-30 f-4b!5c i!5d l!5c o-2a!5a u!4d",
    "0-0d!5d 6-3a-4a c-08 f!5a i!5c l!5a o-27!58", "0-18!58 6-3a-4a c-08!5d i-3a-4a o-1c u-3a-4a",
    "0-18 6-3a-4a c-08 i-3a-4a!5c l!5d o-1c!5c r!5a u!58 x!5a", "0-08!5c 6-39-4b c-30 i-39-4b o-2a!5a s!5c w!5a",
    "0-08!58 6-39-4b c-30 i-39-4b o-2a u-39-4b", "0-08!4b 6-50 c-30!58 i!5a o-2a!5c u-39-4b", "0-08 6-39-4b c-30 i-39-4b!5a l!5c o-2a!5a u!58",
    "0-18!5a 6-3a-4a c-08 i-3a-4a!58 l!5a o-27!58 u!4a", "0-28!56 6-37-46 c-18!58 i!5a o-2c!5d u-3a-4b", "0-30 6-2e-3f c-30!5c o-0c-1d-2c!3c",
    "i!5d l!5c o!4f r!5c u!5d x!5f", "0~5d 6!5c 9!4f c!5c f!5d i!5f l!5d o!5c r!5d u!4f x!5c",
    "0~4d 6!56 9!4a c!56 f!58 i!56 l!46 o!37 r!2a u!28 x!18"};
static const int CALETA_BARS[97] = {
    0, 1, 2, 3, 2, 3, 4, 3, 2, 3, 5, 5, 5, 3, 6, 3, 6, 3, 7, 8, 9, 3, 10, 3, 10, 11, 12, 13, 14, 15, 16, 3, 17, 3, 5, 3, 7, 8, 9, 3, 5, 5, 5, 11, 18,
    13, 14, 15, 16, 3, 19, 20, 16, 3, 21, 20, 22, 3, 2, 3, 2, 3, 4, 3, 2, 3, 5, 5, 5, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 28, 37,
    38, 39, 40, 41, 42, 43, 28, 44, 45, 46, 47, 48};
static Score rumores() {
    std::vector<int> bars; for (int b = 1; b <= 97; ++b) bars.push_back(b);
    for (int b = 2; b <= 71; ++b) bars.push_back(b);                 // the dance comes back whole
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    Score s; double t = 0.1; int sung = -1, led = -1, ledPitch = 0; bool sounds[6] = {};
    for (size_t n = 0; n < bars.size(); ++n) {
        const int b = bars[n]; const bool chord = b == 70 || b == 71, last = n + 1 == bars.size();
        const bool song = (b >= 26 && b <= 31) || (b >= 44 && b <= 57), middle = b >= 72, free = b >= 95 || (b >= 72 && b <= 74);
        double bar = chord ? 4.4 : b == 1 ? 1.8 : b >= 95 ? 2.5 : free ? 2.0 : middle ? 1.6 : song ? 1.42 : 1.1;     // seconds; bar 1 counts 36 of its 72 parts here
        for (int slow : {78, 80, 82, 86, 88, 93}) if (b == slow) bar *= 1.13;
        if (b == 31 || b == 49 || b == 57 || b == 69) bar *= 1.12;
        if (b == 94) bar *= 1.6;
        if (b == 97) bar *= 1.25;
        const double part = bar / (chord ? 24 : 36);
        const double level = b == 1 ? 1.25 : b <= 10 || (b >= 58 && b <= 66) ? 0.95 : b >= 19 && b <= 21 ? 1.2 : b >= 37 && b <= 39 ? 1.2 : b == 12 || b == 42 || b == 68 ? 0.9
            : b == 13 || b == 43 || b == 69 ? 0.8 : b >= 72 && b <= 74 ? 1.4 : b >= 95 ? 1.3 : b >= 85 && b <= 91 ? 1.1 : 1;
        std::istringstream in(CALETA[CALETA_BARS[b - 1]]); std::string word; bool first = true;
        while (in >> word) {
            const int at = digit(word[0]); const double when = t + at * part; int k = 0;
            if (first && word[1] == '.') sung = -1;                  // the dance has no tune to hold
            if (first) for (int i = 0; i < 6; ++i) {                 // a new bar: the hand lets go of the old one, but not of the tune
                if (!sounds[i] || i == sung || b == 71) continue;
                bool again = false; for (size_t j = 1; j < word.size(); j += 3) again = again || word[j + 1] - '0' == i;
                if (!again) s.push_back({when, i, 0, 0, 0, false});
                sounds[i] = false;
            }
            first = false;
            for (size_t j = 1; j + 2 < word.size(); j += 3) {
                const char mark = word[j]; const int str = word[j + 1] - '0', fret = digit(word[j + 2]); const bool tune = mark == '!' || mark == '~';
                const double late = when + k++ * (b == 71 ? 0.09 : 0.008), hard = tune ? 0.62 : mark == '.' ? 0.44 : at == 0 ? 0.38 : 0.26;
                if (tune && sung >= 0 && sung != str && sounds[sung]) { s.push_back({late + 0.03, sung, 0, 0, 0, false}); sounds[sung] = false; }
                if (mark == '.') {                                   // the dance goes by step to another string: the last note stops
                    if (led >= 0 && led != str && sounds[led] && std::abs(OPEN[str] + fret - ledPitch) <= 2) { s.push_back({late + 0.02, led, 0, 0, 0, false}); sounds[led] = false; }
                    led = str; ledPitch = OPEN[str] + fret;
                }
                s.push_back({late, str, fret, std::min(0.9, hard * level), 1, true}); sounds[str] = true;
                if (mark == '~') {                                   // the turn: up to the next note of the scale and back
                    const int up = b < 95 ? fret + 1 : fret + 2;
                    s.push_back({late + 0.09, str, up, 0.6, 1, true, 0, 0, Way::Legato}); s.push_back({late + 0.18, str, fret, 0.6, 1, true, 0, 0, Way::Legato});
                }
                if (tune) sung = str;
            }
        }
        t += b == 1 ? bar * 1.6 : last ? 0 : bar;
    }
    stop(s, t + 5);
    std::stable_sort(s.begin(), s.end(), [](const Event& a, const Event& b) { return a.t < b.t; });
    return s;
}

// The list of guitars. Moving in it changes the guitar at once, so the keys can try each one; Esc goes back to the one before.
struct List {
    bool open = false; Setup before;
    // True if the key was for the list.
    bool key(int k, Setup& now) {
        const int count = static_cast<int>(guitars().size());
        const bool toggles = k == 8 || k == 127;                      // Backspace, as Windows and the others send it
        if (!open) { if (toggles) { open = true; before = now; } return toggles; }
        if (k == KDown || k == KUp) now = setup((now.guitar + (k == KDown ? 1 : count - 1)) % count, now.amp);
        else if (k == 27) { now = before; open = false; }
        else if (toggles || k == '\r' || k == '\n') open = false;
        else return false;
        return true;
    }
};

static int runLive() {
    if (!Console::available()) { std::fprintf(stderr, "Live playing needs a terminal. To write WAV files: strings wav\n"); return 1; }
    Setup now; Stage stage(liveRig(now)); Hand hand; List list;
    std::mutex mx; Score incoming; std::unique_ptr<Rig> next, old; bool fresh = false;   // mx protects these four
    std::atomic<double> volume{0.8}, cpu{0};
    std::atomic<bool> bend{false}, vibrato{false}, holding{false};
    StringView strings[6]; double loudest = 0;                       // for the screen, also under mx
    AudioOut audio; std::string err;
    const bool ok = audio.start([&](float* out, int frames) {
        const auto t0 = std::chrono::steady_clock::now();
        Score notes; std::unique_ptr<Rig> to; bool forget = false;
        { std::lock_guard<std::mutex> l(mx); notes.swap(incoming); std::swap(forget, fresh); if (next && !old && !stage.changing()) to = std::move(next); }
        if (to) stage.change(std::move(to));
        if (forget) stage.clear();
        if (!notes.empty()) stage.add(notes);
        stage.finger(bend, vibrato); stage.hold(holding);
        stage.render(out, frames, volume);
        if (auto gone = stage.done()) { std::lock_guard<std::mutex> l(mx); old = std::move(gone); }     // freed by the screen thread
        {
            std::lock_guard<std::mutex> l(mx);
            for (int i = 0; i < 6; ++i) strings[i] = stage.view(i);
            for (int i = 0; i < 2 * frames; ++i) loudest = std::max(loudest, std::fabs(static_cast<double>(out[i])));
        }
        const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        cpu = cpu * 0.98 + 0.02 * used * RATE / frames;
    }, err);
    if (!ok) { std::fprintf(stderr, "Live sound is not available: %s.\nTo write WAV files: strings wav\n", err.c_str()); return 1; }

    using Clock = std::chrono::steady_clock;
    Console con; std::string label, shown;
    Clock::time_point pressed[128]{}, drawn{}, soloEnds{}; double out = 0;
    enum { SOLO, GREEN, STUDY_3, CALETA_6 }; int piece = SOLO;                 // the music that plays by itself
    static const char* const PIECES[4] = {"Solo", "Greensleeves (/ again: Carcassi)", "Carcassi, op. 60 no. 3 (/ again: Albeniz)", "Albeniz, Rumores de la Caleta"};
    WindowSize size;
    while (!g_quit) {
        const Setup before = now; const int count = static_cast<int>(guitars().size());
        for (int k : con.poll()) {
            if (k >= 'A' && k <= 'Z') k += 32;
            if (k > 0 && k < 128) pressed[k] = Clock::now();
            Score s; const bool soloing = Clock::now() < soloEnds, music = k == SOLO_KEY || k == TUNE_KEY; bool starts = false;
            if (list.key(k, now)) {}
            else if (k == 27 || k == 3) g_quit = true;
            else if (k == KRight) now = setup((now.guitar + 1) % count, now.amp);
            else if (k == KLeft)  now = setup((now.guitar + count - 1) % count, now.amp);
            else if (k == '-')    now.position = (now.position + 1) % static_cast<int>(guitars()[now.guitar].positions.size());
            else if (k == '=')    now.amp = (now.amp + 1) % AMP_COUNT;
            else if (k == KUp)    volume = std::min(1.5, volume + 0.1);
            else if (k == KDown)  volume = std::max(0.0, volume - 0.1);
            else if (k == '\t')   hand.damped = !hand.damped;
            else if (k == ';')    hand.legato = !hand.legato;
            else if (k == REPEAT_KEY) { hand.repeat = hand.repeat == Repeat::Off ? Repeat::Tremolo : hand.repeat == Repeat::Tremolo ? Repeat::Trill : Repeat::Off; hand.bells = Bells::Off; }
            else if (k == '.')    hand.repeat = Repeat::Off, hand.bells = hand.bells == Bells::Off ? Bells::Natural : hand.bells == Bells::Natural ? Bells::Artificial : hand.bells == Bells::Artificial ? Bells::Pinch : Bells::Off;
            else if (k == '\r' || k == '\n') { stop(s, 0); label.clear(); }
            else if (music) {                                         // again: stop
                stop(s, 0); label.clear();
                const bool second = soloing && k == TUNE_KEY && (piece == GREEN || piece == STUDY_3);       // the tune key goes on to the next piece
                if (!soloing || second || (k == SOLO_KEY) != (piece == SOLO)) {
                    piece = k == SOLO_KEY ? SOLO : second ? piece + 1 : GREEN; starts = true;
                    const Score all = piece == SOLO ? solo() : piece == GREEN ? greensleeves() : piece == STUDY_3 ? study() : rumores(); s.insert(s.end(), all.begin(), all.end());
                    label = PIECES[piece];
                }
            }
            else s = hand.play(k, label);
            if (s.empty()) continue;
            if (soloing && !music) { Score quiet; stop(quiet, 0); s.insert(s.begin(), quiet.begin(), quiet.end()); }   // you take over
            soloEnds = starts ? Clock::now() + std::chrono::milliseconds(static_cast<int>(s.back().t * 1000)) : Clock::time_point{};
            { std::lock_guard<std::mutex> l(mx); if (soloing || music) { fresh = true; incoming.clear(); } incoming.insert(incoming.end(), s.begin(), s.end()); }
        }
        if (now.guitar != before.guitar || now.position != before.position || now.amp != before.amp) {
            auto rig = liveRig(now);
            std::lock_guard<std::mutex> l(mx); next = std::move(rig);
        }
        { std::unique_ptr<Rig> dead; std::lock_guard<std::mutex> l(mx); dead = std::move(old); }
        bend = con.held('9'); vibrato = con.held('0'); holding = hand.repeat != Repeat::Off && con.held(hand.held);
        if (Clock::now() - drawn > std::chrono::milliseconds(30)) {
            drawn = Clock::now();
            View v; v.setup = now; v.list = list.open; v.damped = hand.damped; v.legato = hand.legato; v.bells = hand.bells; v.repeat = hand.repeat; v.bend = bend; v.vibrato = vibrato; v.volume = volume; v.cpu = cpu; v.label = label;
            { std::lock_guard<std::mutex> l(mx); std::copy(strings, strings + 6, v.strings); out = std::max(out * 0.85, loudest); loudest = 0; }
            v.out = out; const bool playing = drawn < soloEnds; v.solo = playing && piece == SOLO; v.tune = playing && piece != SOLO;
            if (!playing && label == PIECES[piece]) label.clear();
            for (int k = 0; k < 128; ++k) v.lit[k] = drawn - pressed[k] < std::chrono::milliseconds(180);
            const WindowSize was = size; size = terminalSize();
            std::string text = size.columns < 80 || size.rows < 24 ? "\x1b[H\x1b[J  Please make the window at least 80 x 24." : screen(v);
            if (size.columns != was.columns || size.rows != was.rows) text = "\x1b[2J" + text;
            if (text != shown) { screenWrite(text); shown = text; }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    audio.stop();
    return 0;
}

// =============================================================================
//  9. DEMO AND TEST
// =============================================================================

static Score oneChord() { Score s; strum(s, 0.1, Em, 0.6); stop(s, 4.5); return s; }

// Picked Em, C, G, D, then strummed.
static Score song() {
    Score s;
    const Frets* chords[4] = {&Em, &C, &G, &D};
    const int bass[4] = {0, 1, 0, 2}, order[8] = {-1, 3, 4, 5, 4, 3, 4, 3};
    double t = 0.1; const double q = 0.23;
    for (int c = 0; c < 4; ++c) for (int i = 0; i < 8; ++i, t += q) {
        const int str = order[i] < 0 ? bass[c] : order[i];
        s.push_back({t, str, (*chords[c])[str], i ? 0.35 : 0.5, 1, true});
    }
    for (int c = 0; c < 4; ++c, t += 8 * q)
        for (int i : {0, 2, 3, 5, 6, 7}) {
            const bool down = i % 2 == 0;
            strum(s, t + i * q, *chords[c], i ? 0.42 : 0.65, down);
        }
    strum(s, t, Em, 0.65, true, 1, 0.03);
    stop(s, t + 3.5);
    return s;
}

// Power chords, with the hand damping the short notes.
static Score riff() {
    Score s;
    const double q = 0.2; double t = 0.1;
    auto power = [](int root) { return Frets{root, root + 2, root + 2, -1, -1, -1}; };
    const int accents[4][2] = {{3, 5}, {3, 7}, {3, 5}, {2, 1}};
    for (const auto& a : accents) {
        for (int i = 0; i < 8; ++i, t += q) {
            if (i == 3 || i == 6) strum(s, t, power(a[i == 6]), 0.8, true, 1, 0.004);
            else if (i != 4 && i != 7) {
                strum(s, t, {0, 2, -1, -1, -1, -1}, 0.75, true, PALM, 0.003);
                s.push_back({t, 2, 0, 0, 0, false});                  // the hand also silences the last chord
            }
        }
    }
    strum(s, t, power(0), 0.9, true, 1, 0.006);
    stop(s, t + 3.5);
    return s;
}

// The same two phrases on every electric guitar, to compare them.
static Score comparePicked() {
    Score s; double t = 0.1; const double q = 0.21;
    const int str[8] = {0, 2, 3, 4, 5, 4, 3, 4};
    for (const Frets* c : {&Em, &G}) for (int i : str) { s.push_back({t, i, (*c)[i], i ? 0.4 : 0.55, 1, true}); t += q; }
    strum(s, t, C, 0.55); strum(s, t + 4 * q, D, 0.55); strum(s, t + 8 * q, Em, 0.6, true, 1, 0.025);
    stop(s, t + 8 * q + 2);
    return s;
}
static Score compareLead() {
    Score s; double t = 0.1;
    for (int root : {0, 3, 5}) { strum(s, t, {root, root + 2, root + 2, -1, -1, -1}, 0.7, true, 1, 0.004); t += 0.7; }
    stop(s, t); t += 0.05;
    struct Note { double len; int str, fret; double bend, vibrato; };
    for (const Note& n : {Note{0.35, 3, 12, 0, 0}, {0.8, 3, 14, BEND, 0}, {0.3, 4, 12, 0, 0}, {0.3, 4, 15, 0, 0}, {0.3, 5, 12, 0, 0}, {2.2, 4, 15, BEND, VIBRATO}}) {
        s.push_back({t, n.str, n.fret, 0.6, 1, true, n.bend, n.vibrato});
        s.push_back({t += n.len, n.str, n.fret, 0, 0, false});
    }
    return s;
}

// Runs jobs 0 to count - 1 on all cores.
static void inParallel(int count, const std::function<void(int)>& job) {
    std::atomic<int> next{0}; std::vector<std::thread> crew;
    const int n = std::min(count, std::max(1, static_cast<int>(std::thread::hardware_concurrency())));
    for (int i = 0; i < n; ++i) crew.emplace_back([&] { for (int k; (k = next++) < count;) job(k); });
    for (auto& t : crew) t.join();
}

static int demo(const std::string& dir) {
    std::error_code ec; std::filesystem::create_directories(dir, ec);
    struct Track { std::string name; Setup setup; Score score; double seconds; Stereo sound; };
    std::vector<Track> tracks;
    auto add = [&](const std::string& name, const Setup& s, const Score& score, double seconds) { tracks.push_back({name, s, score, seconds, {}}); };
    add("1_chord_acoustic", setup(0, 0), oneChord(), 5.5);
    add("2_chord_electric_clean", setup(1, 0), oneChord(), 5.5);
    add("3_chord_electric_distorted", setup(1, 2), oneChord(), 5.5);
    add("4_song_acoustic", setup(0, 0), song(), 20);
    add("5_song_electric_clean", setup(1, 0), song(), 20);
    add("6_riff_distorted", setup(1, 2), riff(), 11);
    const Score picked = comparePicked(), lead = compareLead();
    for (int g = 2; g < static_cast<int>(guitars().size()); ++g) {
        std::string name = "guitar_" + std::to_string(g + 1) + "_";
        for (const char* p = guitars()[g].name; *p; ++p) if (*p != '\'') name += *p == ' ' || *p == '-' ? '_' : static_cast<char>(std::tolower(*p));
        add(name + "_clean", setup(g, 0), picked, 8);
        if (!guitars()[g].acoustic) add(name + "_crunch", setup(g, 1), lead, 7);
    }
    add("7_solo_distorted", setup(1, 2), solo(), 40);
    add("8_greensleeves_nylon", setup(9, 0), greensleeves(), 44);
    add("9_carcassi_nylon", setup(9, 0), study(), 88);
    add("11_song_measured_amp", setup(10, MEASURED_AMP), song(), 20);
    add("10_rumores_nylon", setup(9, 0), rumores(), static_cast<int>(rumores().back().t) + 1);
    inParallel(static_cast<int>(tracks.size()), [&](int i) {
        Track& t = tracks[i];
        Rig rig(t.setup); rig.add(t.score);
        for (long n = 0; n < static_cast<long>(t.seconds * RATE); ++n) {
            double l, r; rig.step(l, r); t.sound.l.push_back(static_cast<float>(l)); t.sound.r.push_back(static_cast<float>(r));
        }
    });
    for (const Track& t : tracks) if (!save(dir + "/" + t.name + ".wav", t.sound)) return 1;
    return 0;
}

// Strength of frequency f in one stretch, with a Hann window.
static double strengthAt(const std::vector<float>& x, size_t from, size_t len, double f) {
    double re = 0, im = 0;
    for (size_t i = 0; i < len; ++i) {
        const double w = (0.5 - 0.5 * std::cos(2 * PI * i / len)) * x[from + i], p = 2 * PI * f * i / RATE;
        re += w * std::cos(p); im += w * std::sin(p);
    }
    return std::hypot(re, im) / len;
}

struct Result { bool ok; std::string text; };

static std::vector<float> record(const Guitar& g, int position, const Score& score, int samples) {
    Player p(g, position); p.add(score);
    Decimator down; std::vector<float> x;
    for (int n = 0; n < samples; ++n) for (int i = 0; i < OVER; ++i) { down.push(p.step(!g.acoustic)); if (i == 0) x.push_back(static_cast<float>(down.read())); }
    return x;
}

// Every string, open and at fret 12.
static Result testTuning(int index) {
    const Guitar& g = guitars()[index];
    double worst = 0, least = 1e9, most = 0; bool finite = true;
    for (int s = 0; s < 6; ++s) for (int fret : {0, 12}) {
        const std::vector<float> x = record(g, g.start, {{0.0, s, fret, 0.5, 1, true}}, RATE * 5 / 2);
        const double f0 = g.strings[s].freq * std::pow(2, fret / 12.0);
        double lo = -30, hi = 30;                                     // find the peak, in cents
        const auto at = [&](double c) { return strengthAt(x, RATE / 5, RATE, f0 * std::pow(2, c / 1200)); };
        for (int i = 0; i < 18; ++i) { const double a = lo + (hi - lo) / 3, b = hi - (hi - lo) / 3; if (at(a) < at(b)) lo = a; else hi = b; }
        const double drop = 20 * std::log10(strengthAt(x, RATE / 5, RATE / 4, f0) / strengthAt(x, RATE * 2, RATE / 4, f0));
        worst = std::max(worst, std::fabs(0.5 * (lo + hi))); least = std::min(least, drop); most = std::max(most, drop);
        for (float v : x) if (!std::isfinite(v)) finite = false;
    }
    const bool ok = finite && worst < 3 && least > 1 && most < 60;
    char line[160];
    std::snprintf(line, sizeof line, "%-4s %-18s worst tuning error %.2f cents   loses %.0f to %.0f dB in 1.8 s", ok ? "ok" : "FAIL", g.name, worst, least, most);
    return {ok, line};
}

// Follows the pitch of one note in short steps and compares it with what the finger should do.
static Result testFinger(double bend, double vibrato) {
    const std::vector<float> x = record(guitars()[1], 0, {{0.0, 4, 12, 0.5, 1, true, bend, vibrato}}, RATE * 2);
    const double f0 = guitars()[1].strings[4].freq * 2;
    double low = 1e9, high = -1e9;
    for (int at = RATE; at < RATE * 9 / 5; at += RATE / 100) {
        double best = 0, cents = 0;
        for (double c = -50; c <= 300; c += 2) { const double v = strengthAt(x, at, RATE / 25, f0 * std::pow(2, c / 1200)); if (v > best) { best = v; cents = c; } }
        low = std::min(low, cents); high = std::max(high, cents);
    }
    const bool ok = std::fabs(low - bend * 100) < 10 && std::fabs(high - (bend + vibrato) * 100) < 10;
    char line[160];
    std::snprintf(line, sizeof line, "%-4s bend %3.0f  vibrato %2.0f cents   measured from %+4.0f to %+4.0f", ok ? "ok" : "FAIL", bend * 100, vibrato * 100, low, high);
    return {ok, line};
}

// Presses every key, the way the live program does.
static Result testLive(const Setup& s, bool damped, double* cpu = nullptr, Bells bells = Bells::Off) {
    Stage stage(liveRig(s)); Hand hand; hand.damped = damped; hand.bells = bells; hand.legato = damped;
    std::string label; std::vector<float> out(BLOCK * 2);
    const std::string keys = bells == Bells::Natural ? "18 asdfghqwertyzxcvbn" : std::string("12345678 ") + ROW_LOW + ROW_HIGH + ROW_POWER;
    bool ok = true; double peak = 0, quietest = 1; long blocks = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (char k : keys) {
        const Score notes = hand.play(k, label);
        if (notes.empty()) ok = false;
        for (const Event& e : notes) if (e.fret < 0 || e.fret > 22) ok = false;
        stage.add(notes);
        double loud = 0;
        for (int b = 0; b < 20; ++b, ++blocks) {
            stage.finger(b >= 5 && b < 15, b >= 10);
            stage.render(out.data(), BLOCK, 0.8);
            for (float v : out) { if (!std::isfinite(v)) ok = false; loud = std::max(loud, std::fabs(static_cast<double>(v))); }
        }
        peak = std::max(peak, loud); quietest = std::min(quietest, loud);
    }
    if (cpu) *cpu = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() * RATE / (static_cast<double>(blocks) * BLOCK);
    stage.change(liveRig(setup(s.guitar == 0 ? 1 : 0, 0)));            // change guitar while it rings
    for (int b = 0; b < 8; ++b) stage.render(out.data(), BLOCK, 0.8);
    if (!stage.done()) ok = false;
    if (std::fabs(out[2 * BLOCK - 1]) > 1e-6) ok = false;
    ok = ok && peak <= 1 && quietest > 0.01;
    const Guitar& g = guitars()[s.guitar]; char line[160];
    std::snprintf(line, sizeof line, "%-4s live: %-18s %-18s %-9s peak %.2f  quietest key %.2f", ok ? "ok" : "FAIL", g.name,
                  g.positions[s.position].name, g.acoustic ? "-" : AMPS[s.amp].name, peak, quietest);
    return {ok, line};
}

// The bend keys must reach the sound of the live program.
static Result testLiveBend() {
    Stage stage(liveRig(setup(0, 0))); Hand hand; std::string label; std::vector<float> out(BLOCK * 2), x;
    stage.add(hand.play('r', label));
    for (int b = 0; b < RATE * 3 / 2 / BLOCK; ++b) {
        stage.finger(b > 20, false); stage.render(out.data(), BLOCK, 0.8);
        for (int i = 0; i < BLOCK; ++i) x.push_back(out[2 * i]);
    }
    const double f0 = 82.41 * std::pow(2, HIGH[3] / 12.0);
    const double plain = strengthAt(x, RATE / 2, RATE / 2, f0), bent = strengthAt(x, RATE / 2, RATE / 2, f0 * std::pow(2, BEND / 12));
    const bool ok = bent > 10 * plain;
    return {ok, std::string(ok ? "ok  " : "FAIL") + " live: key 9 bends the note"};
}

// Out of phase, two pickups cancel each other's lows.
static Result testPhase() {
    const auto lows = [](int guitar) {
        const std::vector<float> x = record(guitars()[guitar], 1, {{0.0, 0, 0, 0.5, 1, true}}, RATE * 3 / 2);
        double all = 0; for (float v : x) all += static_cast<double>(v) * v;
        return strengthAt(x, RATE / 5, RATE, 82.41) / std::sqrt(all / x.size());
    };
    const double dB = 20 * std::log10(lows(6) / lows(4));
    char line[120]; const bool ok = dB < -4;
    std::snprintf(line, sizeof line, "%-4s both pickups out of phase: low E is %.0f dB weaker than in phase", ok ? "ok" : "FAIL", -dB);
    return {ok, line};
}

// A note slides up two frets and back, as the live keys do it, and must land in tune both times. Off the neck, nothing moves.
static Result testSlide() {
    Player p(guitars()[1], 0); Hand hand; std::string label; Decimator down; std::vector<float> x;
    Score all{{0, 1, 5, 0.6, 1, true}};
    for (const auto& k : {std::pair<double, char>{1, ']'}, {2, '['}, {3, '['}, {3.1, '['}, {3.2, '['}}) for (Event e : hand.play(k.second, label)) { e.t = k.first; all.push_back(e); }
    p.add(all);
    for (int n = 0; n < RATE * 4; ++n) for (int i = 0; i < OVER; ++i) { down.push(p.step(true)); if (i == 0) x.push_back(static_cast<float>(down.read())); }
    bool ok = true; std::string line;
    const double want[4] = {5, 7, 5, 1};                             // the third step down would leave the neck
    for (int i = 0; i < 4; ++i) {
        const double f = guitars()[1].strings[1].freq * std::pow(2, want[i] / 12); const size_t from = static_cast<size_t>((i + 0.4) * RATE);
        const double on = strengthAt(x, from, RATE / 2, f);
        for (double off : {-2.0, -1.0, 1.0, 2.0}) if (strengthAt(x, from, RATE / 2, f * std::pow(2, off / 12)) > 0.3 * on) ok = false;
        line += " " + std::to_string(static_cast<int>(want[i]));
    }
    return {ok, std::string(ok ? "ok  " : "FAIL") + " slide: frets" + line};
}

// Artificial harmonics must sound an octave above the fret, whatever the guitar, and leave almost nothing of the fret's own note.
static Result testOctaves() {
    bool ok = true; double worst = -99;
    for (int g : {1, 9, 10}) for (int i = 0; i < 6; ++i) for (int fret : {1, 5, 9, 12}) {
        const std::vector<float> x = record(guitars()[g], 0, {{0.0, i, fret, 0.7, 1, true, 0, 0, Way::Octave}}, RATE);
        const double f = guitars()[g].strings[i].freq * std::pow(2, fret / 12.0);
        const double dB = 20 * std::log10(strengthAt(x, RATE / 4, RATE / 2, f) / strengthAt(x, RATE / 4, RATE / 2, 2 * f));
        worst = std::max(worst, dB); if (!(dB < -30)) ok = false;
    }
    char line[120]; std::snprintf(line, sizeof line, "%-4s artificial harmonics: the note of the fret stays %.0f dB below or more", ok ? "ok" : "FAIL", -worst);
    return {ok, line};
}

// Against the plain note, a pinch must raise the harmonic under the thumb over the ones below it. How loud each one is by itself depends on the pickup too.
static Result testPinch() {
    bool ok = true; double worst = 99;
    for (int g : {5, 10}) for (int i = 0; i < 6; ++i) for (int fret : {1, 5, 9, 12}) {   // at the bridge pickup, as in the recordings
        const StringSpec& q = guitars()[g].strings[i]; const int n = String::squeal(fret);
        const double f = q.freq * std::pow(2, fret / 12.0), B = q.stiffness * std::pow(2, fret / 6.0);
        double stands[2];                                             // the squeal against all the ones below it but its neighbour, in dB
        for (int pinched : {0, 1}) {
            const std::vector<float> x = record(guitars()[g], static_cast<int>(guitars()[g].positions.size()) - 1, {{0.0, i, fret, 0.6, 1, true, 0, 0, pinched ? Way::Pinch : Way::Plain}}, RATE / 2);
            auto level = [&](int k) { return strengthAt(x, RATE / 10, RATE / 5, k * f * std::sqrt((1 + B * k * k) / (1 + B))); };
            double rest = 0; for (int k = 1; k < n - 1; ++k) rest += level(k) * level(k);
            stands[pinched] = 20 * std::log10(level(n) / std::sqrt(rest));
        }
        worst = std::min(worst, stands[1] - stands[0]);
    }
    if (!(worst > 10)) ok = false;
    char line[120]; std::snprintf(line, sizeof line, "%-4s pinch harmonics: the squeal gains %.0f dB or more over the rest of the note", ok ? "ok" : "FAIL", worst);
    return {ok, line};
}

// Harmonics must sound at twice, three and four times the open string, and leave almost nothing of the string itself.
static Result testHarmonics() {
    bool ok = true; double worst = -99;
    for (const Touched& t : TOUCHED) for (int i = 0; i < 6; ++i) {
        const std::vector<float> x = record(guitars()[1], 0, {{0.0, i, t.fret, 0.7, 1, true, 0, 0, Way::Harmonic}}, RATE);
        const double f = guitars()[1].strings[i].freq, n = std::round(std::pow(2, t.above / 12.0));
        const double open = strengthAt(x, RATE / 4, RATE / 2, f), high = strengthAt(x, RATE / 4, RATE / 2, f * n);
        const double dB = 20 * std::log10(open / high); worst = std::max(worst, dB); if (!(dB < -30)) ok = false;
    }
    char line[120]; std::snprintf(line, sizeof line, "%-4s harmonics: the open string stays %.0f dB below or more", ok ? "ok" : "FAIL", -worst);
    return {ok, line};
}

// Legato: the first note is picked, the next two on the same string are not, and all must be in tune.
static Result testLegato() {
    Hand hand; hand.legato = true; std::string label; Score all; const char keys[4] = {'a', 's', 'a', 'd'};     // E G E on the D string; A is out of reach there
    for (int i = 0; i < 4; ++i) for (Event e : hand.play(keys[i], label)) { e.t = i * 0.6; all.push_back(e); }
    const std::vector<float> x = record(guitars()[1], 0, all, RATE * 5 / 2);
    bool ok = all.size() == 4 && all[0].string == all[1].string && all[3].string != all[2].string; const double base = guitars()[1].strings[0].freq;
    for (int i = 0; i < 4; ++i) {
        const double f = base * std::pow(2, LOW[i == 1 ? 1 : i == 3 ? 2 : 0] / 12.0); const size_t from = static_cast<size_t>((i * 0.6 + 0.2) * RATE);
        for (double off : {-3.0, -1.0, 1.0, 3.0}) if (strengthAt(x, from, RATE * 3 / 10, f * std::pow(2, off / 12)) > 0.3 * strengthAt(x, from, RATE * 3 / 10, f)) ok = false;
    }
    return {ok, std::string(ok ? "ok  " : "FAIL") + " legato: picked, hammered on, pulled off, picked"};
}

// The pickup switch and the amp must not stop a ringing chord, or click.
static Result testSwitch(const Setup& from, const Setup& to) {
    Stage stage(liveRig(from)); Hand hand; std::string label; std::vector<float> out(BLOCK * 2), x;
    stage.add(hand.play('1', label));
    const int half = RATE / 2 / BLOCK;
    for (int b = 0; b < 2 * half; ++b) {
        if (b == half) stage.change(liveRig(to));
        stage.render(out.data(), BLOCK, 0.8);
        for (int i = 0; i < BLOCK; ++i) x.push_back(out[2 * i]);
    }
    const auto loud = [&](int at) { double e = 0; for (int i = at; i < at + RATE / 10; ++i) e += x[i] * x[i]; return std::sqrt(e / (RATE / 10)); };
    const auto jump = [&](int at, int len) { double j = 0; for (int i = at; i < at + len; ++i) j = std::max(j, std::fabs(static_cast<double>(x[i] - x[i - 1]))); return j; };
    const int at = half * BLOCK, len = RATE / 20;
    const double before = loud(at - RATE / 10), after = loud(at + RATE / 20);
    const double rough = jump(at, len) / std::max(jump(at - len, len), jump(at + 2 * len, len));
    const bool ok = after > 0.3 * before && rough < 1.5; char line[200];
    std::snprintf(line, sizeof line, "%-4s switch while ringing: %s, %s to %s, %s   level x%.2f   roughest step x%.2f", ok ? "ok" : "FAIL",
                  guitars()[from.guitar].positions[from.position].name, AMPS[from.amp].name, guitars()[to.guitar].positions[to.position].name, AMPS[to.amp].name, after / before, rough);
    return {ok, line};
}

// The solo as the live program plays it: the bends must sound, and it can be cut short.
static Result testSolo(const Setup& s) {
    Stage stage(liveRig(s)); const Score all = solo(); stage.add(all);
    std::vector<float> out(BLOCK * 2), x; bool ok = true; double peak = 0, high = 0, f = 0;
    for (const Event& e : all) { if (e.fret < 0 || e.fret > 22) ok = false; const double plain = guitars()[s.guitar].strings[e.string].freq * std::pow(2, e.fret / 12.0); if (e.pluck && e.bend > 0 && plain > f) { f = plain; high = e.t; } }
    auto play = [&](double seconds) {
        for (double t = 0; t < seconds; t += static_cast<double>(BLOCK) / RATE) {
            stage.finger(false, false); stage.render(out.data(), BLOCK, 0.8);
            for (int i = 0; i < BLOCK; ++i) {
                if (!std::isfinite(out[2 * i])) ok = false;
                peak = std::max(peak, std::fabs(static_cast<double>(out[2 * i]))); x.push_back(out[2 * i]);
            }
        }
    };
    play(high + 1);
    const size_t from = static_cast<size_t>((high + 0.3) * RATE);
    const double bent = strengthAt(x, from, RATE / 4, f * std::pow(2, BEND / 12)), plain = strengthAt(x, from, RATE / 4, f);
    stage.change(liveRig(setup(s.guitar ? 0 : 1, 0))); play(3);       // another guitar carries on
    const double after = std::fabs(*std::max_element(x.end() - RATE, x.end()));
    Score quiet; stop(quiet, 0); stage.clear(); stage.add(quiet); play(3);
    const double left = std::fabs(*std::max_element(x.end() - RATE, x.end()));
    ok = ok && peak <= 1 && bent > 5 * plain && after > 0.02 && left < 0.001;
    char line[160];
    std::snprintf(line, sizeof line, "%-4s solo: %-18s %.0f s  peak %.2f  highest bend x%.0f stronger than the plain note  %.4f left after stopping", ok ? "ok" : "FAIL",
                  guitars()[s.guitar].name, all.back().t, peak, bent / plain, left);
    return {ok, line};
}

// A piece on the nylon guitar: every note of the tune must stand out from its neighbours, one and two semitones away.
static Result testTune(const char* name, const Score& all, int notes, int seconds) {
    const Guitar& g = guitars()[9]; const std::vector<float> x = record(g, 0, all, RATE * seconds); int count = 0, wrong = 0;
    for (const Event& e : all) {
        if (!e.pluck || e.strength < 0.5 || e.way != Way::Plain) continue;
        bool quick = false;                                          // too short to tell two neighbours apart
        for (const Event& o : all) if (o.pluck && o.t > e.t && o.t < e.t + 0.18 && (o.string == e.string || o.strength >= 0.5)) quick = true;
        if (quick) continue;
        const size_t from = static_cast<size_t>((e.t + 0.03) * RATE); const double f = g.strings[e.string].freq * std::pow(2, e.fret / 12.0);
        const double own = strengthAt(x, from, RATE * 3 / 20, f); ++count;
        for (double off : {-2.0, -1.0, 1.0, 2.0}) if (strengthAt(x, from, RATE * 3 / 20, f * std::pow(2, off / 12)) > own) { ++wrong; break; }
    }
    const bool ok = wrong == 0 && count == notes;
    return {ok, std::string(ok ? "ok  " : "FAIL") + " " + name + ": " + std::to_string(count - wrong) + " of " + std::to_string(notes) + " notes of the tune in place"};
}

// The screen must fit in 80 x 24 whatever is selected.
static Result testScreen() {
    int widest = 0, tallest = 0;
    for (Repeat repeat : {Repeat::Off, Repeat::Tremolo, Repeat::Trill}) for (bool list : {false, true}) for (Bells h : {Bells::Off, Bells::Natural, Bells::Artificial, Bells::Pinch}) for (int g = 0; g < static_cast<int>(guitars().size()); ++g) for (int p = 0; p < static_cast<int>(guitars()[g].positions.size()); ++p) for (int a = 0; a < AMP_COUNT; ++a) {
        View v; v.repeat = repeat; v.list = list; v.bells = h; v.setup = {g, p, a}; v.damped = v.bend = v.solo = v.tune = true; v.volume = 1.5; v.out = 1; v.label = h != Bells::Off ? "G#, harmonic over fret 12" : "Am down";
        for (int i = 0; i < 6; ++i) v.strings[i] = {i * 4, 1, true, true};
        int x = 0, y = 1; const std::string s = screen(v);
        for (size_t i = 0; i < s.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == 27) { ++i; do ++i; while (s[i] < '@'); }
            else if (c == '\r') x = 0;
            else if (c == '\n') ++y;
            else if ((c & 0xC0) != 0x80) widest = std::max(widest, ++x);
        }
        tallest = std::max(tallest, y);
    }
    const bool ok = widest <= 80 && tallest <= 24;
    return {ok, std::string(ok ? "ok  " : "FAIL") + " screen: " + std::to_string(widest) + " x " + std::to_string(tallest)};
}

// While the key is held a tremolo picks again and a trill goes up and down; then it stops, and a trill ends on the note it began with.
static Result testRepeat() {
    bool ok = true; double rate[2] = {0, 0}; std::string wrong;
    for (Repeat kind : {Repeat::Tremolo, Repeat::Trill}) for (const char* row : {ROW_LOW, ROW_HIGH}) for (const char* key = row; *key; ++key) {
        Hand hand; hand.repeat = kind; std::string label; const Score s = hand.play(*key, label); const Event e = s.at(0);
        if (e.fret + e.step > 22 || e.fret + e.step < 0 || hand.held != *key) ok = false;
        if (key != row && key[1] && key != row + 4) continue;         // listen to a few
        Player p(guitars()[10], 2); p.hold(true); p.add(s); int moves = 0, strokes = 0, late = 0; double loud = 0, top = 0; bool low = true; int was = e.fret;
        for (int n = 0; n < static_cast<int>(SR * 2.5); ++n) {
            const double t = n / SR; if (t == 1.5) p.hold(false);
            loud += (std::fabs(p.step(true)) - loud) * 150 / SR; top = std::max(top * (1 - 3 / SR), loud);
            if (t < 0.03) continue;
            if (const int fret = p.view(e.string).fret; fret != was) { ++moves; late += t > 1.7; was = fret; }
            if (low && loud > top * 0.7) { low = false; ++strokes; late += kind == Repeat::Tremolo && t > 1.7; } else if (loud < top * 0.45) low = true;
        }
        const bool trilled = kind == Repeat::Trill, fine = !late && was == e.fret && (trilled ? moves >= 13 && moves <= 16 && moves % 2 == 0 : strokes >= 13 && strokes <= 16 && moves == 0);
        if (!fine) { ok = false; wrong += std::string(", ") + *key + ": " + std::to_string(moves) + " moves, " + std::to_string(strokes) + " strokes, " + std::to_string(late) + " late"; }
        rate[trilled] = trilled ? moves / 2 / 1.3 : strokes / 1.5;
    }
    char text[120]; std::snprintf(text, sizeof text, " repeat: about %.0f strokes and %.0f trills a second while the key is held", rate[0], rate[1]);
    return {ok, std::string(ok ? "ok  " : "FAIL") + text + wrong};
}

// The list must open, move both ways and around the ends, show the guitar it is on, keep it on Enter and go back on Esc. Closed, it must leave the keys alone.
static Result testList() {
    const int count = static_cast<int>(guitars().size()); List list; Setup now = setup(1, 2); const Setup start = now; bool ok = true;
    for (int k : std::vector<int>{27, 13, 'a', KUp, KDown}) if (list.key(k, now)) ok = false;
    ok = ok && list.key(8, now) && list.open && !list.key('a', now) && !list.key(' ', now);
    for (int i = 0; i < count; ++i) {
        View v; v.setup = now; v.list = true; const std::string s = screen(v);
        if (now.guitar != (1 + i) % count || now.amp != 2 || s.find(paper(Gold) + " " + guitars()[now.guitar].name) == std::string::npos) ok = false;
        list.key(KDown, now);
    }
    ok = ok && now.guitar == 1; list.key(KUp, now); list.key(KUp, now); ok = ok && now.guitar == count - 1;
    ok = ok && list.key(27, now) && !list.open && now.guitar == start.guitar && now.position == start.position && now.amp == start.amp;
    list.key(127, now); list.key(KDown, now); ok = ok && list.key('\r', now) && !list.open && now.guitar == 2;
    for (int i = 0; i < count; ++i) {                                 // with less room than guitars it scrolls: the chosen one in sight, an arrow where there is more. The m ends a colour: Measured Acoustic is not Acoustic
        const std::vector<std::string> few = guitarList(i, 5); int gold = 0;
        for (const std::string& s : few) gold += s.find(paper(Gold) + " " + guitars()[i].name) != std::string::npos;
        const bool above = few.front().find(std::string("m ") + guitars()[0].name) == std::string::npos, below = few.back().find(guitars()[count - 1].name) == std::string::npos;
        if (few.size() != 5 || gold != 1 || above != (few.front().find("\u25B2") != std::string::npos) || below != (few.back().find("\u25BC") != std::string::npos)) ok = false;
    }
    for (const Guitar& g : guitars()) if (std::strlen(g.name) > 18 || guitarList(static_cast<int>(&g - &guitars()[0]), 1)[0].find(std::strrchr(g.about, ' ')) == std::string::npos) ok = false;     // the name and the end of the text must fit
    return {ok, std::string(ok ? "ok  " : "FAIL") + " list: " + std::to_string(count) + " guitars, opens, moves, scrolls, keeps and goes back"};
}

static int selfTest() {
    std::vector<std::function<Result()>> jobs;
    for (int g = 0; g < static_cast<int>(guitars().size()); ++g) jobs.push_back([g] { return testTuning(g); });
    jobs.push_back(testSlide); jobs.push_back(testHarmonics); jobs.push_back(testOctaves); jobs.push_back(testPinch); jobs.push_back(testLegato);
    for (int g : {0, 7, 9, 10}) for (Bells b : {Bells::Natural, Bells::Artificial, Bells::Pinch}) jobs.push_back([g, b] { return testLive(setup(g, 0), false, nullptr, b); });
    for (double b : {0.0, BEND}) for (double v : {0.0, VIBRATO}) jobs.push_back([b, v] { return testFinger(b, v); });
    jobs.push_back(testLiveBend); jobs.push_back(testPhase); jobs.push_back(testScreen); jobs.push_back(testList); jobs.push_back(testRepeat);
    jobs.push_back([] { return testTune("Greensleeves", greensleeves(), 69, 44); }); jobs.push_back([] { return testTune("Carcassi", study(), 51, 88); });
    jobs.push_back([] { const Score all = rumores(); return testTune("Albeniz", all, 231, static_cast<int>(all.back().t) + 1); });
    for (const Setup& s : {Setup{0, 0, 0}, Setup{7, 0, 0}, Setup{1, 0, 2}}) jobs.push_back([s] { return testSolo(s); });
    for (int g : {2, 6}) for (int a = 0; a < AMP_COUNT; ++a) {
        const int count = static_cast<int>(guitars()[g].positions.size());
        for (int p = 0; p < count; ++p) jobs.push_back([=] { return testSwitch({g, p, a}, {g, (p + 1) % count, a}); });
        jobs.push_back([=] { return testSwitch({g, 1, a}, {g, 1, (a + 1) % AMP_COUNT}); });
    }
    for (int g = 0; g < static_cast<int>(guitars().size()); ++g)
        for (int p = 0; p < static_cast<int>(guitars()[g].positions.size()); ++p)
            for (int a = 0; a < (guitars()[g].acoustic ? 1 : 3); ++a) jobs.push_back([g, p, a] { return testLive({g, p, a}, a == 1); });
    std::vector<Result> results(jobs.size());
    inParallel(static_cast<int>(jobs.size()), [&](int i) { strumHand = {}; results[i] = jobs[i](); });   // the same strums whichever core runs the job
    int failed = 0;
    for (const Result& r : results) { failed += !r.ok; std::puts(r.text.c_str()); }
    double cpu = 0; testLive(setup(4, 2), false, &cpu);               // alone, so the timing is fair
    std::printf("Live playing uses %.0f%% of one core.\n", cpu * 100);
    std::puts(failed ? "Some checks failed." : "All checks passed.");
    return failed ? 1 : 0;
}

int main(int argc, char** argv) {
#if !defined(_WIN32)
    signal(SIGINT, [](int) { g_quit = true; }); signal(SIGTERM, [](int) { g_quit = true; });
#endif
    if (argc < 2) return runLive();
    const std::string arg = argv[1];
    if (arg == "--test") return selfTest();
    if (arg == "--version") { std::puts("strings 1.17.0"); return 0; }
    if (arg == "--list") { int n = 0; for (const Guitar& g : guitars()) std::printf("%2d  %-18s %s\n", ++n, g.name, g.about); return 0; }
    if (arg.empty() || arg[0] == '-') {
        std::puts("strings            play live with the keyboard\n"
                  "strings <folder>   write the demo WAV files\n"
                  "strings --list     list the guitars\n"
                  "strings --test     check every string and key\n"
                  "strings --version");
        return arg == "--help" ? 0 : 1;
    }
    return demo(arg);
}
