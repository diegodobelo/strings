// The browser version: the engine of strings.cpp, unchanged, behind a few functions that JavaScript can call.
// Build with web/build.sh. One instance plays (in the audio thread); another one, in the page, answers questions and measures gains.

#define main unused_main
#include "../strings.cpp"
#undef main

#include <emscripten.h>
#define API extern "C" EMSCRIPTEN_KEEPALIVE

static constexpr int QUANTUM = 128;
static float out[2 * QUANTUM];
static std::unique_ptr<Stage> stage;
static Setup wanted; static double wantedGain = 1; static bool change = false;
static double now = 0, busyUntil = 0, quiet = 0;                     // seconds

static std::unique_ptr<Rig> rigWith(const Setup& s, double gain) { auto r = std::make_unique<Rig>(s); r->gain = gain; return r; }
static void add(const Score& s) {
    if (!stage || s.empty()) return;
    for (const Event& e : s) busyUntil = std::max(busyUntil, now + e.t + 0.1);
    quiet = 0; stage->add(s);
}

// --- Questions ---------------------------------------------------------------
API int guitarCount() { return static_cast<int>(guitars().size()); }
API const char* guitarName(int g) { return guitars()[g].name; }
API int guitarAcoustic(int g) { return guitars()[g].acoustic; }
API int guitarStart(int g) { return guitars()[g].start; }
API int positionCount(int g) { return static_cast<int>(guitars()[g].positions.size()); }
API const char* positionName(int g, int p) { return guitars()[g].positions[p].name; }
// liveRig() plays half a second to find the level: too slow for the audio thread, so the page does it.
API double gainOf(int g, int p, int a) { return liveRig({g, p, a})->gain; }

// --- Playing -----------------------------------------------------------------
API void setRig(int g, int p, int a, double gain) {
    wanted = {g, p, a}; wantedGain = gain;
    if (!stage) { stage = std::make_unique<Stage>(rigWith(wanted, gain)); }
    else change = true;
}
// way: as in Way. 0 plain, 1 slide, 2 legato, 3 natural harmonic, 4 artificial, 5 pinch.
API void note(int string, int fret, double strength, int way, int palm) {
    const Way w = static_cast<Way>(way);
    add({{0, string, fret, strength, palm && (w == Way::Plain || w == Way::Legato) ? PALM : 1, w != Way::Slide, 0, 0, w}});
}
// Frets from the 6th string to the 1st; -1 = not played. As strong and as fast as Hand plays them.
API void chord(int a, int b, int c, int d, int e, int f, int down, int palm) {
    const Frets frets{a, b, c, d, e, f}; Score s;
    for (int i = 0; i < 6; ++i) if (frets[i] < 0) s.push_back({0, i, 0, 0, 0, false});
    strum(s, 0, frets, down ? 0.6 : 0.45, down, palm ? PALM : 1, 0.009);
    add(s);
}
API void hush(int string) { add({{0, string, 0, 0, 0, false}}); }
API void silence() {
    if (!stage) return;
    stage->clear(); busyUntil = now;
    Score s; stop(s, 0); add(s);
}
// The music that plays by itself. Returns its length in seconds.
API double music(int which) {
    silence();
    const Score s = which == 0 ? solo() : which == 1 ? greensleeves() : which == 2 ? study() : rumores();
    add(s);
    return s.back().t;
}
API void finger(double bend, double vibrato) { if (stage) stage->finger(bend, vibrato); }
API int fretOf(int i) { return stage ? stage->view(i).fret : 0; }
API double levelOf(int i) { return stage ? stage->view(i).level : 0; }
API float* render(double volume) {
    if (!stage) { std::fill(out, out + 2 * QUANTUM, 0.0f); return out; }
    stage->done();
    if (change && !stage->changing()) { change = false; stage->change(rigWith(wanted, wantedGain)); quiet = 0; }
    now += static_cast<double>(QUANTUM) / RATE;
    // WebAssembly cannot round tiny numbers to zero, and they are slow on some processors. So rest once nothing can be heard.
    if (quiet > 1 && now > busyUntil) { std::fill(out, out + 2 * QUANTUM, 0.0f); return out; }
    stage->render(out, QUANTUM, volume);
    float peak = 0; for (float x : out) peak = std::max(peak, std::fabs(x));
    quiet = peak < 1e-6f ? quiet + static_cast<double>(QUANTUM) / RATE : 0;
    return out;
}
