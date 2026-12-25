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
#include <future>
#include <mutex>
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
// slightly sharp. A row of all-pass filters does the same.
struct Stiffness {
    static constexpr int N = 6;
    double c = 0, d = 1, z[N]{};
    void set(double B, double period) {
        const double want = 12.0 / N * B * period * period * period / (8 * PI * PI);   // d^3 - d
        double lo = 1, hi = 200;
        for (int i = 0; i < 60; ++i) { d = 0.5 * (lo + hi); (d * d * d - d < want ? lo : hi) = d; }
        c = (1 - d) / (1 + d);
    }
    double phaseDelay(double f) const { const double w = 2 * PI * f / SR; return N * 2 * std::atan(d * std::tan(w / 2)) / w; }
    double run(double x) {
        for (double& s : z) { const double y = c * x + s; s = x - c * y; x = y; }
        return x;
    }
};

// One full round trip between the bridge and the fret.
struct Loop {
    Delay line; OnePole loss; Stiffness stiff;
    double len = 100, gain = 0, whole = 100, lossDelay = 0, stiffDelay = 0;
    // t60: seconds to fade by 60 dB in the lows; t60hi: the same at 5 kHz.
    void tune(double f, double B, double t60, double t60hi) {
        const double period = SR / f;
        gain = std::pow(10, -3 / (f * t60));
        const double dB = std::max(1e-4, 60 / f * (1 / t60hi - 1 / t60));
        loss.set(std::min(5000 / std::sqrt(std::pow(10, dB / 10) - 1), SR * 0.45));
        stiff.set(B, period);
whole = period; lossDelay = loss.phaseDelay(f); stiffDelay = stiff.phaseDelay(f);
        bend(1);
    }
    // shrink: 1 = the plain note, less = higher. The filters add delay too.
    void bend(double shrink) { len = std::max(1.0, whole * shrink - lossDelay - stiffDelay); }
    double step(double in) {
        const double v = in + gain * loss.lp(stiff.run(line.read(len)));
        line.write(v);
        return v;
    }
};

struct StringSpec { double freq, stiffness, t60, t60hi; };

struct String {
    StringSpec spec{};
    Loop vert, horiz;             // it swings in two directions: one dies early, the other sustains
    Delay pick, tap;
    OnePole tip1, tip2, scrapeHp;
    Rng rng;
    double period = 1000, force = 0, scrape = 0;
    double bendTo = 0, vibratoTo = 0;                                // where the finger is going, in semitones
    double push = 0, bent = 0, vibrato = 0, wave = 0;                // where it is now

    void init(const StringSpec& s, uint32_t seed) {
        spec = s; rng.s = seed;
        const double longest = SR / s.freq * 1.2;
        for (Delay* d : {&vert.line, &horiz.line, &pick, &tap}) d->init(longest);
        scrapeHp.set(2500);
        note(0, 1);
    }
    // mute: 1 = open string, 0 = damped by the hand.
    void note(int fret, double mute) {
        const double f = spec.freq * std::pow(2, fret / 12.0), B = spec.stiffness * std::pow(2, fret / 6.0);
        const double t = 0.08 * std::pow(spec.t60 / 0.08, mute), hi = 0.035 * std::pow(spec.t60hi / 0.035, mute);
        period = SR / f;
        vert.tune(f * 1.0001, B, t, hi);
        horiz.tune(f * 0.9998, B, t * 1.8, hi * 1.3);
    }
    // The finger pushes the string sideways. That tightens it, so vibrato only goes up too.
    void finger() {
        if (bendTo == 0 && vibratoTo == 0 && bent == 0 && vibrato == 0) return;
        push += (bendTo - push) * 32 / SR; bent += (push - bent) * 32 / SR;
        vibrato += (vibratoTo - vibrato) * 12 / SR;
        wave += 5.5 / SR; wave -= std::floor(wave);
        if (bendTo == 0 && vibratoTo == 0 && bent < 1e-4 && vibrato < 1e-4) push = bent = vibrato = wave = 0;
        const double shrink = std::exp2(-(bent + vibrato * 0.5 * (1 - std::cos(2 * PI * wave))) / 12);
        vert.bend(shrink); horiz.bend(shrink);
    }
    // The pick holds the string and lets go at once. Letting go is a step in force.
    void pluck(double strength) {
        force += force > 50 ? -strength : strength;                  // pick the other way before it grows too big to be exact
        scrape = strength; push = bent = vibrato = wave = 0;
        const double bright = 2500 + 9000 * strength;                // harder is brighter
        tip1.set(bright); tip2.set(bright * 1.6);
    }
    // Returns the force on the bridge; pickup gets what the pickup hears.
    double step(double pickPos, double pickupPos, double& pickup) {
        finger();
        scrape -= scrape * 350 / SR;
        const double f = tip2.lp(tip1.lp(force)) + scrapeHp.hp(rng.bi()) * scrape * 0.03;
        pick.write(f);
        // One wave goes straight to the bridge; the other visits the fret first and comes back inverted.
        const double in = f - pick.read(std::max(1.0, period * (1 - pickPos)));
        const double v = 0.75 * vert.step(in) + 0.25 * horiz.step(in);
        tap.write(v);
        pickup += v - tap.read(std::max(1.0, period0() * pickupPos));    // the arriving wave and the one the bridge sent back
        return v;
    }
    double period0() const { return SR / spec.freq; }                // the pickup does not move with the fret
};

// =============================================================================
//  3. THE GUITAR AND THE PLAYER
// =============================================================================

struct Event { double t; int string, fret; double strength, mute; bool pluck; double bend = 0, vibrato = 0; };   // the last two in semitones
using Score = std::vector<Event>;

// Frets from the 6th (lowest) string to the 1st; -1 = not played.
using Frets = std::vector<int>;

static void strum(Score& s, double t, const Frets& c, double strength, bool down = true, double mute = 1, double spread = 0.011) {
    static Rng hand;
    int k = 0;
    for (int i = 0; i < 6; ++i) {
        const int str = down ? i : 5 - i;
        if (c[str] < 0) continue;
        s.push_back({t + k++ * spread * (0.8 + 0.4 * hand.uni()), str, c[str], strength * (0.85 + 0.3 * hand.uni()), mute, true});
    }
}
static void stop(Score& s, double t) { for (int i = 0; i < 6; ++i) s.push_back({t, i, 0, 0, 0, false}); }

static const Frets Em{0, 2, 2, 0, 0, 0}, C{-1, 3, 2, 0, 1, 0}, G{3, 2, 0, 0, 0, 3}, D{-1, -1, 0, 2, 3, 2};

struct Guitar {
    StringSpec strings[6];
    double pickPos, pickupPos;     // distance from the bridge: 0 = bridge, 1 = nut
};

static Guitar acousticGuitar() {
    return {{{ 82.41, 1.2e-4, 6.0, 0.70}, {110.00, 9e-5, 5.5, 0.70}, {146.83, 6e-5, 5.0, 0.65},
             {196.00, 5e-5, 4.2, 0.60}, {246.94, 6e-5, 3.4, 0.55}, {329.63, 2e-5, 2.8, 0.50}}, 0.22, 0.2};
}
static Guitar electricGuitar() {                                     // thinner strings and a solid body: more sustain
    return {{{ 82.41, 8e-5, 12, 1.3}, {110.00, 5e-5, 11, 1.3}, {146.83, 3e-5, 10, 1.2},
             {196.00, 6e-5, 9, 1.1}, {246.94, 3e-5, 8, 1.0}, {329.63, 1e-5, 7, 0.9}}, 0.13, 0.09};
}

// Plays notes one sample at a time.
class Player {
public:
    explicit Player(const Guitar& guitar) : g(guitar) {
        for (int i = 0; i < 6; ++i) str[i].init(g.strings[i], 0x1234567u * (i + 1));
    }
    // Event times count from now.
    void add(const Score& s) {
        if (std::any_of(s.begin(), s.end(), [](const Event& e) { return e.pluck; })) std::fill(latest, latest + 6, false);
        for (Event e : s) { if (e.pluck) latest[e.string] = true; e.t += n / SR; score.push_back(e); }
        std::stable_sort(score.begin(), score.end(), [](const Event& a, const Event& b) { return a.t < b.t; });
    }
    // Bends the strings that were played last and lets the others go back.
    void finger(double bend, double vibrato) {
        for (int i = 0; i < 6; ++i) { str[i].bendTo = latest[i] ? bend : 0; str[i].vibratoTo = latest[i] ? vibrato : 0; }
    }
    // Returns the bridge or the pickup signal.
    double step(bool usePickup) {
        const double t = n++ / SR;
        size_t k = 0;
        for (; k < score.size() && score[k].t <= t; ++k) {
            const Event& e = score[k];
            if (e.pluck) { str[e.string].note(e.fret, 0); next[e.string] = {t + TOUCH, e}; }
            else         { str[e.string].note(e.fret, 0.25); next[e.string].t = -1; }
        }
        if (k) score.erase(score.begin(), score.begin() + static_cast<std::ptrdiff_t>(k));
        double bridge = 0, pickup = 0;
        for (int i = 0; i < 6; ++i) {
            if (next[i].t >= 0 && t >= next[i].t) {
                str[i].note(next[i].e.fret, next[i].e.mute);
                str[i].pluck(next[i].e.strength);
                str[i].bendTo = next[i].e.bend; str[i].vibratoTo = next[i].e.vibrato;
                next[i].t = -1;
            }
            bridge += str[i].step(g.pickPos, g.pickupPos, pickup);
        }
        return usePickup ? pickup : bridge;
    }
private:
    static constexpr double TOUCH = 0.012;                           // the hand touches the string before the next note
    struct Pending { double t = -1; Event e{}; };
    Guitar g; String str[6]; Pending next[6]; Score score;
    bool latest[6]{};
    uint64_t n = 0;
};

constexpr double BEND = 2, VIBRATO = 0.45;                           // semitones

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
    Body() {
        add(102, 9, 0.6, 0); add(196, 12, 0.55, 0.05); add(285, 14, 0.4, -0.1); add(390, 16, 0.5, 0.1); add(480, 16, 0.4, -0.15);
        Rng rng;
        for (double f = 570; f < 9000; f *= 1.07 + 0.05 * rng.uni()) {
            const double pan = 0.5 * rng.bi(), sign = rng.uni() < 0.5 ? -1 : 1, size = 0.35 + 0.4 * rng.uni(), q = 10 + 8 * rng.uni();
            add(f, q, sign * size * std::pow(f / 570, 0.35), pan);
        }
        direct.set(1500, RATE);
    }
    void run(double x, double& l, double& r) {
        l = r = 0.25 * direct.hp(x);
        for (Mode& m : modes) { const double y = m.f.run(x); l += y * m.l; r += y * m.r; }
    }
private:
    struct Mode { Biquad f; double l, r; };
    std::vector<Mode> modes;
    OnePole direct;
    void add(double f, double q, double gain, double pan) {
        Mode m; m.f.bandpass(f, q, RATE); m.l = gain * (1 - pan); m.r = gain * (1 + pan); modes.push_back(m);
    }
};

struct AmpSpec { double lowCut, drive1, drive2; };

// Pickup, two tube stages and a guitar speaker, which has hardly any treble.
class Amp {
public:
    explicit Amp(const AmpSpec& spec) : a(spec) {
        coil.lowpass(3800, 1.8, SR); lowCut.set(a.lowCut); between.set(60); dull.set(7000); dc.set(20); spkLow.set(75);
        spk1.lowpass(4600, 0.9, SR); spk2.lowpass(5200, 0.7, SR); thump.bandpass(115, 1.2, SR); bite.bandpass(2600, 1.1, SR);
    }
    double run(double x) {
        double y = lowCut.hp(coil.run(x));
        y = std::tanh(a.drive1 * y + 0.25) - std::tanh(0.25);         // lopsided on purpose: even harmonics
        y = std::tanh(a.drive2 * between.hp(dull.lp(y)));
        y = spkLow.hp(dc.hp(y));
        y = y + 0.5 * thump.run(y) + 0.8 * bite.run(y);
        return spk2.run(spk1.run(y));
    }
private:
    AmpSpec a;
    Biquad coil, spk1, spk2, thump, bite;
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

// A guitar with everything it is plugged into.
enum class Sound { Acoustic, Clean, Distorted };
static const char* soundName(Sound s) { return s == Sound::Acoustic ? "Acoustic" : s == Sound::Clean ? "Electric, clean" : "Electric, distorted"; }

class Rig {
public:
    explicit Rig(Sound s)
        : acoustic(s == Sound::Acoustic), player(acoustic ? acousticGuitar() : electricGuitar()),
          amp(s == Sound::Distorted ? AmpSpec{140, 9, 5} : AmpSpec{70, 0.35, 0.8}), room(acoustic ? 0.20 : 0.15) {}
    void add(const Score& s) { player.add(s); }
    void finger(double bend, double vibrato) { player.finger(bend, vibrato); }
    void step(double& l, double& r) {
        for (int i = 0; i < OVER; ++i) {
            const double x = static_cast<float>(player.step(!acoustic));
            down.push(acoustic ? x : amp.run(x));
            if (i == 0) l = r = down.read();
        }
        if (acoustic) { const double x = l; body.run(x, l, r); }
        room.run(l, r);
    }
private:
    bool acoustic;
    Player player; Amp amp; Decimator down; Body body; Room room;
};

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

// Send text to the terminal in one go.
static void screenWrite(const std::string& s) { std::fwrite(s.data(), 1, s.size(), stdout); std::fflush(stdout); }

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
            if (r.EventType == FOCUS_EVENT && !r.Event.FocusEvent.bSetFocus) { std::fill(isDown, isDown + 256, false); holds[0] = holds[1] = Hold(); }
            if (r.EventType != KEY_EVENT) continue;
            const auto& k = r.Event.KeyEvent; const bool down = k.bKeyDown != 0; WORD vk = k.wVirtualKeyCode;
            if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) vk = static_cast<WORD>('0' + vk - VK_NUMPAD0);
            if (vk >= 256) continue;
            if (vk == '9' || vk == '0') holds[vk == '9'].key(down);
            const bool volume = vk == VK_UP || vk == VK_DOWN, repeat = down && isDown[vk] && !volume;
            isDown[vk] = down;
            if (!down || repeat) continue;                           // one press is one note
            if (vk == VK_UP) keys.push_back(KUp); else if (vk == VK_DOWN) keys.push_back(KDown);
            else if (vk == VK_LEFT) keys.push_back(KLeft); else if (vk == VK_RIGHT) keys.push_back(KRight);
            else if (k.uChar.UnicodeChar) keys.push_back(k.uChar.UnicodeChar);
        }
        return keys;
    }
    bool held(char digit) const { return holds[digit == '9'].on(); }
private:
    Hold holds[2];
    bool isDown[256]{};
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
                if (b[i] == '9' || b[i] == '0') { holds[b[i] == '9'].key(true); holds[b[i] == '9'].key(false); }
            }
        }
        return keys;
    }
    bool held(char digit) const { return holds[digit == '9'].on(); }
private:
    Hold holds[2];
    termios old{};
#endif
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

static int keyIn(const char* row, int key) {
    const char* p = key > 0 && key < 128 ? std::strchr(row, key) : nullptr;
    return p ? static_cast<int>(p - row) : -1;
}

struct Hand {
    bool damped = false, down = true;
    int chord = 0;
    // The notes for a key; empty if the key plays nothing.
    Score play(int key, std::string& label) {
        Score s; int i;
        const double mute = damped ? 0.12 : 1;
        if ((key >= '1' && key <= '8') || key == ' ') {               // space strums the last chord again, down and up in turn
            down = key == ' ' ? !down : true;
            if (key != ' ') chord = key - '1';
            const NamedChord& c = CHORDS[chord];
            strike(s, c.frets, down ? 0.6 : 0.45, down, mute, 0.009);
            label = std::string(c.name) + (down ? " down" : " up");
        } else if ((i = keyIn(ROW_POWER, key)) >= 0) {
            const int root = POWER[i];
            strike(s, {root, root + 2, root + 2, -1, -1, -1}, 0.8, true, mute, 0.004);
            label = noteName(root) + "5";
        } else if ((i = keyIn(ROW_LOW, key)) >= 0 || (i = keyIn(ROW_HIGH, key)) >= 0) {
            const int note = keyIn(ROW_LOW, key) >= 0 ? LOW[i] : HIGH[i];
            static const int open[6] = {0, 5, 10, 15, 19, 24};
            int str = 5; while (open[str] > note) --str;
            s.push_back({0, str, note - open[str], 0.6, mute, true});
            label = noteName(note);
        }
        return s;
    }
private:
    static std::string noteName(int semitones) {
        static const char* names[12] = {"E", "F", "F#", "G", "G#", "A", "A#", "B", "C", "C#", "D", "D#"};
        return names[semitones % 12];
    }
    static void strike(Score& s, const Frets& f, double strength, bool down, double mute, double spread) {
        for (int i = 0; i < 6; ++i) if (f[i] < 0) s.push_back({0, i, 0, 0, 0, false});   // silence the strings it leaves out
        strum(s, 0, f, strength, down, mute, spread);
    }
};

// The three sounds, matched in loudness. The audio thread owns it.
class Stage {
public:
    Stage() {
        for (int i = 0; i < 3; ++i) {
            fresh.emplace_back(static_cast<Sound>(i));
            Rig r = fresh[i]; Score s; strum(s, 0, Em, 0.6); r.add(s);
            double peak = 1e-9, a, b;
            for (int n = 0; n < RATE / 2; ++n) { r.step(a, b); peak = std::max({peak, std::fabs(a), std::fabs(b)}); }
            gain[i] = (i == 2 ? 0.35 : 0.7) / peak;                  // distortion sounds louder at the same peak
        }
        rigs = fresh;
    }
    void add(const Score& s) { rigs[current].add(s); }
    void finger(bool bend, bool vibrato) { rigs[current].finger(bend ? BEND : 0, vibrato ? VIBRATO : 0); }
    void render(float* out, int frames, int want, double volume) {
        const bool leave = want != current;
        for (int n = 0; n < frames; ++n) {
            double l, r; rigs[current].step(l, r);
            level += (volume - level) * 0.002;
            const double g = gain[current] * level * (leave ? 1 - (n + 1.0) / frames : 1);
            out[2 * n] = static_cast<float>(limit(l * g)); out[2 * n + 1] = static_cast<float>(limit(r * g));
        }
        if (leave) { rigs[current] = fresh[current]; current = want; }
    }
private:
    std::vector<Rig> fresh, rigs;
    double gain[3]{}, level = 0;
    int current = 0;
    static double limit(double x) {                                  // clean to 0.6, then rounds off
        const double a = std::fabs(x);
        if (a <= 0.6) return x;
        const double y = 0.6 + 0.38 * std::tanh((a - 0.6) / 0.38);
        return x < 0 ? -y : y;
    }
};

static std::string screen(int sound, const Hand& hand, double volume, const std::string& label, double cpu, bool bend, bool vibrato) {
    std::string o = "\x1b[H"; char line[200];
    auto put = [&](const std::string& s) { o += s + "\x1b[K\r\n"; };
    put("\x1b[1m  STRINGS\x1b[0m   simulated live, no samples");
    put("");
    o += "  ";
    for (int i = 0; i < 3; ++i) o += std::string(i == sound ? "\x1b[7m" : "") + " " + soundName(static_cast<Sound>(i)) + " \x1b[0m  ";
    put(""); put("");
    std::snprintf(line, sizeof line, "  last  \x1b[1m%-10s\x1b[0m  damping %-3s   volume %3.0f%%   cpu %3.0f%%",
                  label.c_str(), hand.damped ? "on" : "off", volume * 100, cpu * 100);
    put(line);
    put("");
    put("  Chords         1    2    3    4    5    6    7    8");
    put("                 Em   G    C    D    Am   E    A    F      Space strums again");
    put("");
    put("  High notes     Q    W    E    R    T    Y    U    I    O    P");
    put("                 E    G    A    B    D    E    G    A    B    D");
    put("  Low notes       A    S    D    F    G    H    J    K    L");
    put("                  E    G    A    B    D    E    G    A    B");
    put("");
    put("  Power chords     Z    X    C    V    B    N    M");
    put("                   E5   G5   A5   B5   C5   D5   E5     best with distortion");
    put("");
    put(std::string("  Hold after a note: ") + (bend ? "\x1b[7m" : "") + " 9 bend \x1b[0m " + (vibrato ? "\x1b[7m" : "") + " 0 vibrato \x1b[0m");
    put("");
    put("  Left/Right change guitar   Up/Down volume   Tab palm damping");
    put("  Enter silence              Esc quit");
    if (cpu > 0.9) put("  This computer cannot keep up; build with optimisation");
    return o + "\x1b[J";
}

static int runLive() {
    if (!Console::available()) { std::fprintf(stderr, "Live playing needs a terminal. To write WAV files: strings wav\n"); return 1; }
    Stage stage; Hand hand;
    std::mutex mx; Score incoming;                                   // mx protects incoming
    std::atomic<int> sound{0}; std::atomic<double> volume{0.8}, cpu{0};
    std::atomic<bool> bend{false}, vibrato{false};
    AudioOut audio; std::string err;
    const bool ok = audio.start([&](float* out, int frames) {
        const auto t0 = std::chrono::steady_clock::now();
        Score now;
        { std::lock_guard<std::mutex> l(mx); now.swap(incoming); }
        if (!now.empty()) stage.add(now);
        stage.finger(bend, vibrato);
        stage.render(out, frames, sound, volume);
        const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        cpu = cpu * 0.98 + 0.02 * used * RATE / frames;
    }, err);
    if (!ok) { std::fprintf(stderr, "Live sound is not available: %s.\nTo write WAV files: strings wav\n", err.c_str()); return 1; }

    Console con; std::string label = "-";
    for (unsigned frame = 0; !g_quit; ++frame) {
        for (int k : con.poll()) {
            if (k >= 'A' && k <= 'Z') k += 32;
            Score s;
            if (k == 27 || k == 3) g_quit = true;
            else if (k == KRight) sound = (sound + 1) % 3;
            else if (k == KLeft)  sound = (sound + 2) % 3;
            else if (k == KUp)    volume = std::min(1.5, volume + 0.1);
            else if (k == KDown)  volume = std::max(0.0, volume - 0.1);
            else if (k == '\t')   hand.damped = !hand.damped;
            else if (k == '\r' || k == '\n') { stop(s, 0); label = "-"; }
            else s = hand.play(k, label);
            if (!s.empty()) { std::lock_guard<std::mutex> l(mx); incoming.insert(incoming.end(), s.begin(), s.end()); }
        }
        bend = con.held('9'); vibrato = con.held('0');
        if (frame % 10 == 0) screenWrite(screen(sound, hand, volume, label, cpu, bend, vibrato));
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
                strum(s, t, {0, 2, -1, -1, -1, -1}, 0.75, true, 0.12, 0.003);
                s.push_back({t, 2, 0, 0, 0, false});                  // the hand also silences the last chord
            }
        }
    }
    strum(s, t, power(0), 0.9, true, 1, 0.006);
    stop(s, t + 3.5);
    return s;
}

// A short lead with bends and vibrato.
static Score solo() {
    Score s; double t = 0.1; const double q = 0.17;
    auto note = [&](double beats, int str, int fret, double bend = 0, double vibrato = 0) {
        s.push_back({t, str, fret, 0.6, 1, true, bend, vibrato});
        s.push_back({t + beats * q - 0.01, str, fret, 0, 0, false});
        t += beats * q;
    };
    note(2, 3, 12); note(4, 3, 14, BEND); note(2, 4, 12); note(2, 4, 15); note(6, 4, 15, BEND, VIBRATO);
    note(2, 5, 12); note(2, 4, 15); note(2, 4, 12); note(2, 3, 14); note(8, 3, 12, 0, VIBRATO);
    note(1, 3, 12); note(1, 3, 14); note(1, 4, 12); note(1, 4, 15); note(4, 5, 12, 0, VIBRATO); note(2, 5, 15);
    note(5, 5, 15, BEND); note(1, 5, 12); note(2, 4, 15); note(12, 4, 17, 0, VIBRATO);
    return s;
}

static int demo(const std::string& dir) {
    std::error_code ec; std::filesystem::create_directories(dir, ec);
    auto write = [&](const char* name, Sound sound, const Score& score, double seconds) {
        Rig rig(sound); rig.add(score);
        Stereo o; double l, r;
        for (long n = 0; n < static_cast<long>(seconds * RATE); ++n) {
            rig.step(l, r); o.l.push_back(static_cast<float>(l)); o.r.push_back(static_cast<float>(r));
        }
        return save(dir + "/" + name, o);
    };
    const bool ok = write("1_chord_acoustic.wav", Sound::Acoustic, oneChord(), 5.5)
        && write("2_chord_electric_clean.wav", Sound::Clean, oneChord(), 5.5)
        && write("3_chord_electric_distorted.wav", Sound::Distorted, oneChord(), 5.5)
        && write("4_song_acoustic.wav", Sound::Acoustic, song(), 20)
        && write("5_song_electric_clean.wav", Sound::Clean, song(), 20)
        && write("6_riff_distorted.wav", Sound::Distorted, riff(), 11)
        && write("7_solo_distorted.wav", Sound::Distorted, solo(), 13);
    return ok ? 0 : 1;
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

static Result testString(int g, int s, int fret) {
    const Guitar guitar = g ? electricGuitar() : acousticGuitar();
    Player p(guitar); p.add({{0.0, s, fret, 0.5, 1, true}});
    Decimator down; std::vector<float> x;
    for (int n = 0; n < RATE * 5 / 2; ++n) for (int i = 0; i < OVER; ++i) { down.push(p.step(g == 1)); if (i == 0) x.push_back(static_cast<float>(down.read())); }
    const double f0 = guitar.strings[s].freq * std::pow(2, fret / 12.0);
    double lo = -30, hi = 30;                                         // find the peak, in cents
    const auto at = [&](double c) { return strengthAt(x, RATE / 5, RATE, f0 * std::pow(2, c / 1200)); };
    for (int i = 0; i < 18; ++i) { const double a = lo + (hi - lo) / 3, b = hi - (hi - lo) / 3; if (at(a) < at(b)) lo = a; else hi = b; }
    const double cents = 0.5 * (lo + hi);
    const double drop = 20 * std::log10(strengthAt(x, RATE / 5, RATE / 4, f0) / strengthAt(x, RATE * 2, RATE / 4, f0));
    const bool finite = std::all_of(x.begin(), x.end(), [](float v) { return std::isfinite(v); });
    const bool ok = finite && std::fabs(cents) < 3 && drop > 1 && drop < 60;
    char line[160];
    std::snprintf(line, sizeof line, "%-4s %s  string %d  fret %2d  %7.2f Hz  error %+5.2f cents  loses %4.1f dB in 1.8 s",
                  ok ? "ok" : "FAIL", g ? "electric" : "acoustic", 6 - s, fret, f0, cents, drop);
    return {ok, line};
}

// Follows the pitch of one note in short steps and compares it with what the finger should do.
static Result testFinger(double bend, double vibrato) {
    Player p(electricGuitar()); p.add({{0.0, 4, 12, 0.5, 1, true, bend, vibrato}});
    Decimator down; std::vector<float> x;
    for (int n = 0; n < RATE * 2; ++n) for (int i = 0; i < OVER; ++i) { down.push(p.step(true)); if (i == 0) x.push_back(static_cast<float>(down.read())); }
    const double f0 = electricGuitar().strings[4].freq * 2;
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

// Presses every key on every guitar, the way the live program does, and changes guitar while it rings.
static Result testLive() {
    Stage stage; Hand hand; std::string label;
    std::vector<float> out(BLOCK * 2);
    const std::string keys = std::string("12345678 ") + ROW_LOW + ROW_HIGH + ROW_POWER;
    bool ok = true; double peak = 0, used = 0, quietest = 1; long blocks = 0;
    for (int sound = 0; sound < 3; ++sound) for (int damped = 0; damped < 2; ++damped) for (char k : keys) {
        hand.damped = damped == 1;
        const Score s = hand.play(k, label);
        if (s.empty()) ok = false;
        for (const Event& e : s) if (e.fret < 0 || e.fret > 22) ok = false;
        stage.add(s);
        double loud = 0;
        for (int b = 0; b < 20; ++b, ++blocks) {
            const auto t0 = std::chrono::steady_clock::now();
            stage.finger(b >= 5 && b < 15, b >= 10);
            stage.render(out.data(), BLOCK, sound, 0.8);
            used += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            for (float v : out) { if (!std::isfinite(v)) ok = false; loud = std::max(loud, std::fabs(static_cast<double>(v))); }
        }
        peak = std::max(peak, loud);
        if (!(k == '1' && damped == 0)) quietest = std::min(quietest, loud);   // the first key after a change can fall in the fade
    }
    ok = ok && peak <= 1 && quietest > 0.01;
    char line[160];
    std::snprintf(line, sizeof line, "%-4s live: every key on 3 guitars  peak %.2f  quietest key %.2f  cpu %.0f%%",
                  ok ? "ok" : "FAIL", peak, quietest, 100 * used * RATE / (static_cast<double>(blocks) * BLOCK));
    return {ok, line};
}

// The bend keys must reach the sound of the live program.
static Result testLiveBend() {
    Stage stage; Hand hand; std::string label; std::vector<float> out(BLOCK * 2), x;
    stage.add(hand.play('r', label));
    for (int b = 0; b < RATE * 3 / 2 / BLOCK; ++b) {
        stage.finger(b > 20, false); stage.render(out.data(), BLOCK, 0, 0.8);
        for (int i = 0; i < BLOCK; ++i) x.push_back(out[2 * i]);
    }
    const double f0 = 82.41 * std::pow(2, HIGH[3] / 12.0);
    const double plain = strengthAt(x, RATE / 2, RATE / 2, f0), bent = strengthAt(x, RATE / 2, RATE / 2, f0 * std::pow(2, BEND / 12));
    const bool ok = bent > 10 * plain;
    return {ok, std::string(ok ? "ok  " : "FAIL") + " live: key 9 bends the note"};
}

static int selfTest() {
    std::vector<std::future<Result>> jobs;
    for (int g = 0; g < 2; ++g) for (int s = 0; s < 6; ++s) for (int fret : {0, 12}) jobs.push_back(std::async(std::launch::async, testString, g, s, fret));
    for (double b : {0.0, BEND}) for (double v : {0.0, VIBRATO}) jobs.push_back(std::async(std::launch::async, testFinger, b, v));
    int failed = 0;
    for (auto& j : jobs) { const Result r = j.get(); failed += !r.ok; std::puts(r.text.c_str()); }
    const Result live = testLive();                                   // alone, so its timing is fair
    failed += !live.ok; std::puts(live.text.c_str());
    const Result bend = testLiveBend();
    failed += !bend.ok; std::puts(bend.text.c_str());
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
    if (arg.empty() || arg[0] == '-') {
        std::puts("strings            play live with the keyboard\n"
                  "strings <folder>   write the demo WAV files\n"
                  "strings --test     check every string and key");
        return arg == "--help" ? 0 : 1;
    }
    return demo(arg);
}
