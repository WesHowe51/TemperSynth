// tempersynth_test.cpp - native verification + demo WAV renderer for TemperSynth v1.0.0
// Build: zig c++ -std=c++17 -O2 -I<sdk>/framework tempersynth_test.cpp -ldl -o tempersynth_test
#include "mpc_vst2_abi.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>
#include <chrono>
#include <atomic>
#include <thread>

static double gSR = 44100.0;
static std::atomic<int> gAutoCount[64];
static std::atomic<int> gAutoLastVal[64];
static VstIntPtr hostCallback(AEffect*, VstInt32 opcode, VstInt32 index, VstIntPtr, void*, float opt)
{
    if (opcode == audioMasterAutomate) { if (index >= 0 && index < 64) { gAutoCount[index].fetch_add(1); gAutoLastVal[index].store((int)std::lround(opt * 10000.0f)); } return 1; }
    if (opcode == audioMasterVersion) return 2400;
    if (opcode == audioMasterGetSampleRate) return (VstIntPtr)gSR;
    if (opcode == audioMasterGetBlockSize) return 128;
    return 0;
}
using EntryFn = AEffect* (*)(audioMasterCallback);
static EntryFn gEntry = nullptr;

struct Plug
{
    AEffect* fx;
    explicit Plug(double sr = 44100.0)
    {
        gSR = sr;
        fx = gEntry(hostCallback);
        fx->dispatcher(fx, effOpen, 0, 0, nullptr, 0.0f);
        fx->dispatcher(fx, effSetSampleRate, 0, 0, nullptr, (float)sr);
        fx->dispatcher(fx, effSetBlockSize, 0, 128, nullptr, 0.0f);
        fx->dispatcher(fx, effMainsChanged, 0, 1, nullptr, 0.0f);
    }
    ~Plug()
    {
        fx->dispatcher(fx, effMainsChanged, 0, 0, nullptr, 0.0f);
        fx->dispatcher(fx, effClose, 0, 0, nullptr, 0.0f);
    }
    void set(int i, float plain) { fx->setParameter(fx, i, fx->getParameter(fx, i)); /*noop*/ (void)plain; }
};

static void midi(AEffect* fx, uint8_t b0, uint8_t b1, uint8_t b2, int offset = 0)
{
    VstMidiEvent ev{};
    ev.type = kVstMidiType; ev.byteSize = sizeof(VstMidiEvent); ev.deltaFrames = offset;
    ev.midiData[0] = (char)b0; ev.midiData[1] = (char)b1; ev.midiData[2] = (char)b2;
    VstEvents list{}; list.numEvents = 1; list.events[0] = (VstEvent*)&ev;
    fx->dispatcher(fx, effProcessEvents, 0, 0, &list, 0.0f);
}

struct Ev { int frame; uint8_t b0, b1, b2; };

// Render with events (sorted by frame).
static void render(AEffect* fx, int frames, const std::vector<Ev>& evs, std::vector<float>& L, std::vector<float>& R)
{
    L.assign((size_t)frames, 0.0f); R.assign((size_t)frames, 0.0f);
    const int BS = 128;
    size_t e = 0;
    for (int pos = 0; pos < frames; pos += BS)
    {
        int n = std::min(BS, frames - pos);
        while (e < evs.size() && evs[e].frame < pos + n)
        {
            midi(fx, evs[e].b0, evs[e].b1, evs[e].b2, std::max(0, evs[e].frame - pos));
            ++e;
        }
        float* outs[2] = { L.data() + pos, R.data() + pos };
        fx->processReplacing(fx, nullptr, outs, n);
    }
}

enum {
    kRefPitch, kFineTune, kTemperament, kRootKey, kTemperBlend, kTranspose, kVibRate, kVibDepth,
    kH1, kH2, kH3, kH4, kH5, kSubWave, kCutoff, kResonance, kAttack, kDecay, kSustain, kRelease,
    kAddLevel, kSubLevel, kToneLayer, kToneMix, kFilterEnv, kKeytrack, kStereoSpread, kMaster,
    kTremRate, kTremDepth, kTremShape, kChorusMix, kEchoTime, kEchoFdbk, kEchoMix, kPolyMono, kGlide, kBendRange,
    kResetTune, kResetSynth, kResetMix, kResetFx,
    kLeslie, kExpression, kNumParams
};

// Set a plain value by searching the normalised range (works for any mapping incl. log / choice).
static void setPlain(AEffect* fx, int idx, float plain)
{
    // binary search on normalised value; parameter mapping is monotonic
    float lo = 0.0f, hi = 1.0f;
    auto plainAt = [&](float n) {
        fx->setParameter(fx, idx, n);
        char buf[64] = {};
        // use effGetParamDisplay is not numeric; use a stored mapping instead
        (void)buf;
        return 0.0f;
    };
    (void)plainAt; (void)lo; (void)hi;
}

// Parameter ranges (plain), needed to convert plain -> normalised exactly as the plugin does.
struct Range { float mn, mx; int kind; }; // kind 0 lin, 1 log, 2 choice/int steps (plain = index or value)
static Range ranges[44];
static void initRanges()
{
    for (int i = 0; i < 44; ++i) ranges[i] = {0, 100, 0};
    ranges[kFineTune] = {-50, 50, 0};
    ranges[kRefPitch] = {0, 2, 2}; ranges[kTemperament] = {0, 4, 2}; ranges[kRootKey] = {0, 11, 2};
    ranges[kTranspose] = {0, 24, 2}; ranges[kSubWave] = {0, 5, 2}; ranges[kToneLayer] = {0, 4, 2};
    ranges[kTremShape] = {0, 2, 2}; ranges[kPolyMono] = {0, 1, 2}; ranges[kResetTune] = {0, 1, 2}; ranges[kResetSynth] = {0, 1, 2}; ranges[kResetMix] = {0, 1, 2}; ranges[kResetFx] = {0, 1, 2}; ranges[kBendRange] = {0, 12, 2};
    ranges[kVibRate] = {0.1f, 30, 3};   // v0.7 log 0.1..30 Hz, plain <= 0 means Off (bottom) ranges[kVibDepth] = {0, 100, 0};
    ranges[kCutoff] = {80, 16000, 1}; ranges[kAttack] = {1, 2000, 1}; ranges[kDecay] = {10, 4000, 1};
    ranges[kRelease] = {10, 5000, 1}; ranges[kEchoTime] = {40, 800, 1};
    ranges[kTremRate] = {0.1f, 30, 3};   // v0.7 log 0.1..30 Hz, plain <= 0 means Off (bottom)
    ranges[kGlide] = {0, 1000, 0};
    ranges[kResonance] = {0, 90, 0}; ranges[kEchoFdbk] = {0, 85, 0};
}
static void P(AEffect* fx, int idx, float plain)
{
    const Range& r = ranges[idx];
    float n;
    if (r.kind == 3) n = plain <= 0.0f ? 0.0f : std::log(std::max(plain, r.mn) / r.mn) / std::log(r.mx / r.mn);
    else if (r.kind == 1) n = std::log(plain / r.mn) / std::log(r.mx / r.mn);
    else n = (plain - r.mn) / (r.mx - r.mn);
    if (n < 0) n = 0;
    if (n > 1) n = 1;
    fx->setParameter(fx, idx, n);
}
static std::string disp(AEffect* fx, int idx)
{
    char b[64] = {};
    fx->dispatcher(fx, effGetParamDisplay, idx, 0, b, 0.0f);
    return b;
}

// Pure analysis tone: H1 only, sub off, tone off, filter wide open, no FX, no spread.
static void pureTone(AEffect* fx)
{
    P(fx, kRefPitch, 0);   // v0.2 startup default is 432 Hz; pitch tests below assume 440 Hz
    P(fx, kH1, 100); P(fx, kH2, 0); P(fx, kH3, 0); P(fx, kH4, 0); P(fx, kH5, 0);
    P(fx, kSubWave, 0); P(fx, kToneLayer, 0);
    P(fx, kCutoff, 16000); P(fx, kResonance, 0); P(fx, kFilterEnv, 0); P(fx, kKeytrack, 0);
    P(fx, kAttack, 5); P(fx, kDecay, 4000); P(fx, kSustain, 100); P(fx, kRelease, 100);
    P(fx, kChorusMix, 0); P(fx, kEchoMix, 0); P(fx, kStereoSpread, 0); P(fx, kTremRate, 0);
    P(fx, kVibRate, 0); P(fx, kVibDepth, 0); P(fx, kLeslie, 0); P(fx, kExpression, 100);
}

// Frequency estimate by parabolic-interpolated FFT peak (Goertzel scan is too slow? no, fine) -> use
// autocorrelation with parabolic interpolation, refined by phase advance.
static double estimateF0(const std::vector<float>& x, int start, int len, double sr, double fmin = 15.0, double fmax = 5000.0)
{
    int lagMin = std::max(2, (int)(sr / fmax));
    int lagMax = std::min(len / 2, (int)(sr / fmin));
    std::vector<double> ac((size_t)lagMax + 2, 0.0);
    for (int lag = lagMin; lag <= lagMax; ++lag)
    {
        double s = 0.0;
        for (int i = 0; i < len - lag; ++i) s += (double)x[(size_t)(start + i)] * x[(size_t)(start + i + lag)];
        ac[(size_t)lag] = s / (len - lag);
    }
    // best lag: first peak reaching 90% of global max (avoid octave errors)
    double gmax = 0.0;
    for (int lag = lagMin; lag <= lagMax; ++lag) gmax = std::max(gmax, ac[(size_t)lag]);
    int best = -1;
    for (int lag = lagMin + 1; lag < lagMax; ++lag)
        if (ac[(size_t)lag] >= 0.9 * gmax && ac[(size_t)lag] >= ac[(size_t)lag - 1] && ac[(size_t)lag] >= ac[(size_t)lag + 1]) { best = lag; break; }
    if (best < 0) return 0.0;
    double y0 = ac[(size_t)best - 1], y1 = ac[(size_t)best], y2 = ac[(size_t)best + 1];
    double d = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2);
    double period = best + d;
    // refine: count positive zero crossings over many periods
    std::vector<double> zc;
    for (int i = start + 1; i < start + len; ++i)
        if (x[(size_t)i - 1] <= 0.0f && x[(size_t)i] > 0.0f)
        {
            double frac = -x[(size_t)i - 1] / (double)(x[(size_t)i] - x[(size_t)i - 1]);
            zc.push_back(i - 1 + frac);
        }
    if (zc.size() >= 3)
    {
        double span = zc.back() - zc.front();
        double f = (zc.size() - 1) * sr / span;
        if (std::fabs(f - sr / period) / f < 0.05) return f;
    }
    return sr / period;
}

static double spectralPeakNear(const std::vector<float>& x, int start, int N, double sr, double lo, double hi)
{
    double best = 0, bestF = 0;
    for (double f = lo; f <= hi; f += 0.25)
    {
        double re = 0, im = 0;
        for (int i = 0; i < N; ++i)
        {
            double w = 0.5 * (1 - std::cos(2 * M_PI * i / (N - 1)));
            double ph = 2 * M_PI * f * i / sr;
            re += x[(size_t)(start + i)] * w * std::cos(ph);
            im -= x[(size_t)(start + i)] * w * std::sin(ph);
        }
        double m = re * re + im * im;
        if (m > best) { best = m; bestF = f; }
    }
    return bestF;
}

static double cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }

static double temperRatio(int temper, int d)
{
    d = ((d % 12) + 12) % 12;
    const double pyth[12] = { 1.0, 256.0/243.0, 9.0/8.0, 32.0/27.0, 81.0/64.0, 4.0/3.0, 729.0/512.0, 3.0/2.0, 128.0/81.0, 27.0/16.0, 16.0/9.0, 243.0/128.0 };
    const double just[12] = { 1.0, 16.0/15.0, 9.0/8.0, 6.0/5.0, 5.0/4.0, 4.0/3.0, 45.0/32.0, 3.0/2.0, 8.0/5.0, 5.0/3.0, 9.0/5.0, 15.0/8.0 };
    const double neut[12] = { 1.0, 12.0/11.0, 9.0/8.0, 6.0/5.0, 27.0/22.0, 4.0/3.0, 11.0/8.0, 3.0/2.0, 18.0/11.0, 27.0/16.0, 16.0/9.0, 11.0/6.0 };
    const double f5 = std::pow(5.0, 0.25);
    const double mean[12] = { 1.0, std::pow(f5,7)/16, f5*f5/2, 4/(f5*f5*f5), 1.25, 2/f5, std::pow(f5,6)/8, f5, std::pow(f5,8)/16, f5*f5*f5/2, 4/(f5*f5), std::pow(f5,5)/4 };
    switch (temper) { case 1: return pyth[d]; case 2: return mean[d]; case 3: return just[d]; case 4: return neut[d]; }
    return std::pow(2.0, d / 12.0);
}
static double expectedHz(int note, double refA, int temper, int root, double blend, int transpose)
{
    int n = note + transpose;
    int rel = n - root;
    int d = ((rel % 12) + 12) % 12;
    double oct = std::floor(rel / 12.0);
    double logRoot = std::log2(refA) + (root - 69) / 12.0;
    double eq = d / 12.0, tp = std::log2(temperRatio(temper, d));
    return std::pow(2.0, logRoot + (1 - blend) * eq + blend * tp + oct);
}

static double rms(const std::vector<float>& x, int a, int b)
{
    double s = 0; for (int i = a; i < b; ++i) s += (double)x[(size_t)i] * x[(size_t)i];
    return std::sqrt(s / std::max(1, b - a));
}

static bool writeWav(const char* path, const std::vector<float>& L, const std::vector<float>& R, uint32_t sr)
{
    FILE* f = std::fopen(path, "wb"); if (!f) return false;
    uint32_t n = (uint32_t)L.size(), dataBytes = n * 4, riff = 36 + dataBytes, fmtSize = 16, byteRate = sr * 4;
    uint16_t fmt = 1, ch = 2, ba = 4, bits = 16;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f); std::fwrite(&fmtSize, 4, 1, f);
    std::fwrite(&fmt, 2, 1, f); std::fwrite(&ch, 2, 1, f); std::fwrite(&sr, 4, 1, f); std::fwrite(&byteRate, 4, 1, f);
    std::fwrite(&ba, 2, 1, f); std::fwrite(&bits, 2, 1, f); std::fwrite("data", 1, 4, f); std::fwrite(&dataBytes, 4, 1, f);
    for (uint32_t i = 0; i < n; ++i)
        for (int c = 0; c < 2; ++c)
        {
            float v = c ? R[i] : L[i]; v = std::max(-1.0f, std::min(1.0f, v));
            int16_t s = (int16_t)std::lround(v * 32767.0f); std::fwrite(&s, 2, 1, f);
        }
    std::fclose(f); return true;
}

int main(int argc, char** argv)
{
    if (argc < 3) { std::fprintf(stderr, "usage: %s <tempersynth.so> <demo.wav>\n", argv[0]); return 2; }
    void* lib = dlopen(argv[1], RTLD_NOW);
    if (!lib) { std::fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    gEntry = (EntryFn)dlsym(lib, "VSTPluginMain");
    if (!gEntry) { std::fprintf(stderr, "VSTPluginMain missing\n"); return 1; }
    initRanges();
    int failures = 0, passes = 0;
    auto check = [&](bool ok, const std::string& msg) {
        std::printf("%s  %s\n", ok ? "PASS" : "FAIL", msg.c_str());
        if (ok) ++passes; else ++failures;
    };
    char buf[1024];
    const double sr = 44100.0;
    const char* tnames[5] = {"Equal", "Pythagorean", "Meantone", "Just", "Neutral"};
    const char* rnames[12] = {"C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B"};

    // ---- 0. identity, params, defaults ----
    {
        Plug p;
        AEffect* fx = p.fx;
        char nm[64] = {}, vd[64] = {};
        fx->dispatcher(fx, effGetEffectName, 0, 0, nm, 0);
        fx->dispatcher(fx, effGetVendorString, 0, 0, vd, 0);
        std::snprintf(buf, sizeof buf, "identity: name '%s', vendor '%s', uid %c%c%c%c, version %d, %d params", nm, vd,
            (char)(fx->uniqueID >> 24), (char)(fx->uniqueID >> 16), (char)(fx->uniqueID >> 8), (char)fx->uniqueID, (int)fx->version, fx->numParams);
        check(std::string(nm) == "TemperSynth" && std::string(vd) == "Wes Howe" && fx->uniqueID == 0x54705379 && fx->version == 1000 && fx->numParams == 44, buf);
        check((fx->flags & effFlagsIsSynth) != 0 && fx->numInputs == 0 && fx->numOutputs == 2, "instrument flags: isSynth, 0 inputs, 2 outputs");
        const char* want[44] = {"Ref Pitch","Fine Tune","Temperament","Root Key","Temper Blend","Transpose","Vib Rate","Vib Depth",
            "H1 Fund","H2 Oct","H3 Fifth","H4 2Oct","H5 Third","Sub Wave","Cutoff","Resonance","Attack","Decay","Sustain","Release",
            "Add Level","Sub Level","Tone Layer","Tone Mix","Filter Env","Keytrack","Stereo Spread","Master Level",
            "Trem Rate","Trem Depth","Trem Shape","Chorus Mix","Echo Time","Echo Fdbk","Echo Mix","Poly / Mono","Glide","Bend Range",
            "Reset Tune","Reset Synth","Reset Mix","Reset FX","Leslie","Expression"};
        bool names = true; std::string defs;
        for (int i = 0; i < 44; ++i)
        {
            char pn[64] = {}; fx->dispatcher(fx, effGetParamName, i, 0, pn, 0);
            if (std::string(pn) != want[i]) { names = false; std::printf("   param %d '%s' expected '%s'\n", i, pn, want[i]); }
            defs += std::string(pn) + "=" + disp(fx, i) + "; ";
        }
        check(names, "all 44 parameter names and order match (0..41 unchanged from v0.3, Leslie=42, Expression=43)");
        std::printf("INFO  defaults: %s\n", defs.c_str());
        check(disp(fx, kRefPitch) == "432 Hz" && disp(fx, kTemperament) == "Pythagorean" && disp(fx, kRootKey) == "C" && disp(fx, kTemperBlend) == "100"
              && disp(fx, kSubWave) == "Tri" && disp(fx, kToneLayer) == "Pluck" && disp(fx, kPolyMono) == "Poly" && disp(fx, kBendRange) == "2",
              "v0.2 startup defaults: 432 Hz, Pythagorean, Root C, Blend 100, Sub Tri, Tone Pluck, Poly, Bend 2");
        // reachability: every parameter responds to setParameter and round-trips
        bool reach = true;
        for (int i = 0; i < 38; ++i)
        {
            for (float n : {0.0f, 0.37f, 1.0f})
            {
                fx->setParameter(fx, i, n);
                float g = fx->getParameter(fx, i);
                if (std::fabs(g - n) > 0.001f && !(ranges[i].kind == 2)) { reach = false; std::printf("   param %d set %.2f got %.4f\n", i, n, g); }
            }
        }
        check(reach, "all 38 parameters reachable (set/get round-trip at 0, 0.37, 1)");
        // verify plain mapping used by P(): compare displays for a few
        P(fx, kTranspose, 17); std::string d1 = disp(fx, kTranspose);
        P(fx, kCutoff, 4500); std::string d2 = disp(fx, kCutoff);
        P(fx, kFineTune, -25); std::string d3 = disp(fx, kFineTune);
        P(fx, kRootKey, 7); std::string d4 = disp(fx, kRootKey);
        std::snprintf(buf, sizeof buf, "plain-value mapping check: Transpose idx17 -> '%s', Cutoff 4500 -> '%s', Fine -25 -> '%s', Root 7 -> '%s'", d1.c_str(), d2.c_str(), d3.c_str(), d4.c_str());
        check(d1 == "+5" && d2 == "4500" && d3 == "-25" && d4 == "G", buf);
    }

    // helper: render one held note, return mono
    auto noteRender = [&](Plug& p, int note, double secs) {
        std::vector<float> L, R;
        int n = (int)(secs * sr);
        render(p.fx, n, {{0, 0x90, (uint8_t)note, 100}}, L, R);
        std::vector<float> m(L.size());
        for (size_t i = 0; i < L.size(); ++i) m[i] = 0.5f * (L[i] + R[i]);
        return m;
    };
    auto measure = [&](int note, double refSel, int temper, int root, double blend, int transpose, double fine, double secs = 1.5) {
        Plug p(sr);
        pureTone(p.fx);
        P(p.fx, kRefPitch, (float)refSel); P(p.fx, kTemperament, (float)temper); P(p.fx, kRootKey, (float)root);
        P(p.fx, kTemperBlend, (float)blend); P(p.fx, kTranspose, (float)(transpose + 12)); P(p.fx, kFineTune, (float)fine);
        auto m = noteRender(p, note, secs);
        return estimateF0(m, (int)(0.3 * sr), (int)(secs * sr) - (int)(0.3 * sr) - 100, sr);
    };

    // ---- 1. reference pitches ----
    std::printf("\n== Reference pitch (A4, Equal, Root C) ==\n");
    {
        const double refs[3] = {440.0, 432.0, 415.0};
        for (int r = 0; r < 3; ++r)
        {
            double f = measure(69, r, 0, 0, 100.0, 0, 0);
            std::snprintf(buf, sizeof buf, "A4 at Ref %d Hz: measured %.3f Hz (%.2f cents)", (int)refs[r], f, cents(f, refs[r]));
            check(std::fabs(cents(f, refs[r])) < 1.0, buf);
        }
        double f = measure(69, 0, 0, 0, 100.0, 0, 50);
        std::snprintf(buf, sizeof buf, "Fine Tune +50c: A4 = %.3f Hz (%.2f cents above 440)", f, cents(f, 440.0));
        check(std::fabs(cents(f, 440.0) - 50.0) < 1.0, buf);
        f = measure(69, 2, 0, 0, 100.0, 0, -50);
        std::snprintf(buf, sizeof buf, "Ref 415 Hz, Fine Tune -50c: A4 = %.3f Hz (%.2f cents vs 415)", f, cents(f, 415.0));
        check(std::fabs(cents(f, 415.0) + 50.0) < 1.0, buf);
        f = measure(60, 0, 0, 0, 100.0, 12, 0);
        std::snprintf(buf, sizeof buf, "Transpose +12 on C4: %.3f Hz (C5 = 523.251)", f, f);
        check(std::fabs(cents(f, 523.2511)) < 1.0, buf);
        f = measure(60, 0, 0, 0, 100.0, -1, 0);
        std::snprintf(buf, sizeof buf, "Transpose -1 on C4: %.3f Hz (B3 = 246.942)", f, f);
        check(std::fabs(cents(f, 246.9417)) < 1.0, buf);
    }

    // ---- 2. temperaments: all 12 degrees, several roots ----
    std::printf("\n== Temperament ratios (degree cents above the Root Key) ==\n");
    for (int t = 0; t < 5; ++t)
    {
        for (int root : {0, 7})
        {
            double worst = 0.0; std::string line;
            int rootNote = 60 + root;   // root key in octave 4
            double fRoot = measure(rootNote, 0, t, root, 1.0, 0, 0);
            double fRootExp = expectedHz(rootNote, 440.0, t, root, 1.0, 0);
            worst = std::max(worst, std::fabs(cents(fRoot, fRootExp)));
            for (int d = 0; d < 12; ++d)
            {
                double f = measure(rootNote + d, 0, t, root, 100.0, 0, 0, 1.2);
                double c = cents(f, fRoot);
                double ce = 1200.0 * std::log2(temperRatio(t, d));
                worst = std::max(worst, std::fabs(c - ce));
                char b2[32]; std::snprintf(b2, sizeof b2, "%.1f ", c); line += b2;
            }
            std::snprintf(buf, sizeof buf, "%s, Root %s: degrees %s| root %.3f Hz (expected %.3f), worst error %.2f cents",
                          tnames[t], rnames[root], line.c_str(), fRoot, fRootExp, worst);
            check(worst < 1.5, buf);
        }
    }
    // octave consistency: notes an octave apart are exactly 2:1 in every temperament
    {
        double worst = 0;
        for (int t = 0; t < 5; ++t)
            for (int root : {0, 4, 9})
            {
                double a = measure(45, 0, t, root, 100.0, 0, 0, 1.2);
                double b = measure(69, 0, t, root, 100.0, 0, 0, 1.2);
                worst = std::max(worst, std::fabs(cents(b, a) - 2400.0));
            }
        std::snprintf(buf, sizeof buf, "octaves exact (A2..A4, 2 octaves) across temperaments/roots: worst %.2f cents", worst);
        check(worst < 1.5, buf);
    }

    // ---- 3. Root Key does not transpose ----
    std::printf("\n== Root Key re-centres ratios without transposing ==\n");
    {
        // The Root Key note itself always sounds at its 12-TET pitch.
        double worst = 0; std::string line;
        for (int root = 0; root < 12; ++root)
            for (int t = 0; t < 5; ++t)
            {
                int rn = 60 + root;
                double f = measure(rn, 0, t, root, 100.0, 0, 0, 1.0);
                double eq = 440.0 * std::pow(2.0, (rn - 69) / 12.0);
                worst = std::max(worst, std::fabs(cents(f, eq)));
            }
        std::snprintf(buf, sizeof buf, "each Root Key note (C4..B4) stays at its 12-TET pitch in all 5 temperaments: worst %.2f cents", worst);
        check(worst < 1.5, buf);
        // E4 with Root C (Just) = 5/4 above C; with Root E, E4 is the root -> 12-TET E
        double eC = measure(64, 0, 3, 0, 100.0, 0, 0);
        double eE = measure(64, 0, 3, 4, 100.0, 0, 0);
        double c4 = 440.0 * std::pow(2.0, -9 / 12.0);
        std::snprintf(buf, sizeof buf, "Just E4: Root C -> %.2f cents above C4 (5/4 = 386.31); Root E -> %.2f cents vs 12-TET E4 (0)",
                      cents(eC, c4), cents(eE, 440.0 * std::pow(2.0, -5 / 12.0)));
        check(std::fabs(cents(eC, c4) - 386.3137) < 1.5 && std::fabs(cents(eE, 440.0 * std::pow(2.0, -5 / 12.0))) < 1.5, buf);
        // Neutral: major scale on Root Key hits neutral 3rd and 7th
        double n3 = measure(64, 0, 4, 0, 100.0, 0, 0), n7 = measure(71, 0, 4, 0, 100.0, 0, 0);
        std::snprintf(buf, sizeof buf, "Neutral, Root C, C major scale: E4 = %.1f cents (27/22 = 354.5), B4 = %.1f cents (11/6 = 1049.4)", cents(n3, c4), cents(n7, c4));
        check(std::fabs(cents(n3, c4) - 354.547) < 1.5 && std::fabs(cents(n7, c4) - 1049.36) < 1.5, buf);
    }

    // ---- 4. Temper Blend ----
    std::printf("\n== Temper Blend ==\n");
    {
        std::string line; bool ok = true; double prev = -1e9; bool mono = true;
        for (int b = 0; b <= 100; b += 10)
        {
            double f = measure(64, 0, 1, 0, b, 0, 0, 1.0);   // Pythagorean E: 407.82
            double c = cents(f, 440.0 * std::pow(2.0, -9 / 12.0));
            double ce = 400.0 + (407.8200 - 400.0) * b / 100.0;
            if (std::fabs(c - ce) > 1.0) ok = false;
            if (c < prev - 0.05) mono = false;
            prev = c;
            char b2[32]; std::snprintf(b2, sizeof b2, "%d%%:%.2f ", b, c); line += b2;
        }
        std::snprintf(buf, sizeof buf, "Pythagorean E4 blend sweep %s(expected 400.00 -> 407.82 linearly in cents)", line.c_str());
        check(ok && mono, buf);
        double f0 = measure(64, 0, 4, 0, 0, 0, 0, 1.0);
        std::snprintf(buf, sizeof buf, "Blend 0%% with Neutral selected = Equal: E4 %.2f cents (400)", cents(f0, 440.0 * std::pow(2.0, -9 / 12.0)));
        check(std::fabs(cents(f0, 440.0 * std::pow(2.0, -9 / 12.0)) - 400.0) < 1.0, buf);
    }

    // ---- 5. pitch bend ----
    std::printf("\n== Pitch bend ==\n");
    {
        for (int range : {0, 2, 12})
        {
            Plug p(sr); pureTone(p.fx); P(p.fx, kTemperament, 0); P(p.fx, kBendRange, (float)range);
            std::vector<float> L, R;
            int n = (int)(2.0 * sr);
            render(p.fx, n, {{0, 0x90, 69, 100}, {(int)(1.0 * sr), 0xE0, 0x7F, 0x7F}}, L, R);
            std::vector<float> m(L.size()); for (size_t i = 0; i < L.size(); ++i) m[i] = 0.5f * (L[i] + R[i]);
            double f = estimateF0(m, (int)(1.3 * sr), (int)(0.6 * sr), sr);
            double c = cents(f, 440.0);
            std::snprintf(buf, sizeof buf, "Bend Range %d, full bend up: %+.1f cents (expected %+d)", range, c, range * 100);
            check(std::fabs(c - range * 100.0) < 3.0, buf);
        }
    }

    // ---- 6. vibrato (FM) ----
    std::printf("\n== Vibrato (pitch) and Tremolo (amplitude) ==\n");
    {
        Plug p(sr); pureTone(p.fx); P(p.fx, kTemperament, 0);
        P(p.fx, kVibRate, 5.0f); P(p.fx, kVibDepth, 50);
        auto m = noteRender(p, 69, 3.0);
        // instantaneous frequency per ~half cycle via zero crossings
        std::vector<double> zc;
        for (size_t i = 1; i < m.size(); ++i)
            if (m[i - 1] <= 0 && m[i] > 0) zc.push_back((i - 1) + (-m[i - 1]) / (m[i] - m[i - 1]));
        std::vector<double> inst, tt;
        for (size_t k = 2; k < zc.size(); k += 2) { inst.push_back(2.0 * sr / (zc[k] - zc[k - 2])); tt.push_back(zc[k] / sr); }
        double fmin = 1e9, fmax = 0; std::vector<double> pk;
        for (size_t k = 0; k < inst.size(); ++k) if (tt[k] > 0.3) { fmin = std::min(fmin, inst[k]); fmax = std::max(fmax, inst[k]); }
        // vibrato rate from upward crossings of the mean
        double mean = 0.5 * (fmin + fmax); std::vector<double> cr;
        for (size_t k = 1; k < inst.size(); ++k) if (tt[k] > 0.3 && inst[k - 1] < mean && inst[k] >= mean) cr.push_back(tt[k]);
        double rate = cr.size() > 1 ? (cr.size() - 1) / (cr.back() - cr.front()) : 0;
        double depthC = 0.5 * cents(fmax, fmin);
        // amplitude steadiness
        double aMin = 1e9, aMax = 0;
        for (int w = 0; w < 50; ++w) { double a = rms(m, (int)((0.3 + w * 0.05) * sr), (int)((0.35 + w * 0.05) * sr)); aMin = std::min(aMin, a); aMax = std::max(aMax, a); }
        std::snprintf(buf, sizeof buf, "Vibrato 5 Hz / 50c: measured rate %.2f Hz, depth +/-%.1f cents, amplitude variation %.2f dB (pitch modulation, not AM)",
                      rate, depthC, 20 * std::log10(aMax / aMin));
        check(std::fabs(rate - 5.0) < 0.2 && std::fabs(depthC - 50.0) < 4.0 && 20 * std::log10(aMax / aMin) < 0.5, buf);
    }
    // ---- 7. tremolo (AM) ----
    {
        const char* sn[3] = {"Sine", "Tri", "Repeat Perc"};
        for (int shape = 0; shape < 3; ++shape)
        {
            Plug p(sr); pureTone(p.fx); P(p.fx, kTemperament, 0);
            P(p.fx, kTremRate, 4.0f); P(p.fx, kTremDepth, 100); P(p.fx, kTremShape, (float)shape);
            auto m = noteRender(p, 57, 3.0);
            int win = (int)(0.005 * sr);
            std::vector<double> env;
            for (int s = (int)(0.3 * sr); s + win < (int)m.size(); s += win) env.push_back(rms(m, s, s + win));
            double emax = 0, emin = 1e9;
            for (double e : env) { emax = std::max(emax, e); emin = std::min(emin, e); }
            // rate: upward crossings of half max
            std::vector<double> cr;
            for (size_t k = 1; k < env.size(); ++k) if (env[k - 1] < 0.5 * emax && env[k] >= 0.5 * emax) cr.push_back(k * 0.005);
            double rate = cr.size() > 1 ? (cr.size() - 1) / (cr.back() - cr.front()) : 0;
            int low = 0, high = 0, mid = 0;
            for (double e : env) { if (e < 0.1 * emax) ++low; else if (e > 0.9 * emax) ++high; else ++mid; }
            double midFrac = (double)mid / env.size();
            // pitch steadiness
            double f = estimateF0(m, (int)(0.3 * sr), (int)(2.5 * sr), sr);
            std::snprintf(buf, sizeof buf, "Tremolo %s 4 Hz / 100%%: rate %.2f Hz, min/max %.1f dB, mid-level windows %.0f%%, pitch %.2f Hz",
                          sn[shape], rate, 20 * std::log10(std::max(emin, 1e-9) / emax), 100 * midFrac, f);
            bool ok = std::fabs(rate - 4.0) < 0.15 && emin < 0.1 * emax;
            if (shape == 2) ok = ok && midFrac < 0.12;    // choppy gate: mostly fully on or fully off
            else ok = ok && midFrac > 0.3;                // smooth shapes spend time in between
            check(ok, buf);
        }
    }

    // ---- 8. waveforms / tone layers produce sound, finite ----
    std::printf("\n== Sources, polyphony, mono, glide, robustness ==\n");
    {
        const char* sw[6] = {"Off", "Saw", "Pulse", "Tri", "Bell", "Organ"};
        for (int s = 1; s < 6; ++s)
        {
            Plug p(sr); pureTone(p.fx); P(p.fx, kH1, 0); P(p.fx, kSubWave, (float)s); P(p.fx, kSubLevel, 100);
            auto m = noteRender(p, 60, 1.5);
            double f = s == 4 ? spectralPeakNear(m, (int)(0.4 * sr), (int)(1.0 * sr), sr, 200.0, 330.0)
                              : estimateF0(m, (int)(0.4 * sr), (int)(1.0 * sr), sr);
            double exp = 440.0 * std::pow(2.0, -9 / 12.0);
            std::snprintf(buf, sizeof buf, "Sub Wave %s alone: C4 measured %.2f Hz (%.2f cents), rms %.4f", sw[s], f, cents(f, exp), rms(m, (int)(0.4 * sr), (int)(1.4 * sr)));
            check(std::fabs(cents(f, exp)) < 3.0 && rms(m, (int)(0.4 * sr), (int)(1.4 * sr)) > 0.005, buf);
        }
        const char* tl[5] = {"Off", "Pluck", "Chime", "Reed", "Pipe"};
        for (int s = 1; s < 5; ++s)
        {
            Plug p(sr); pureTone(p.fx); P(p.fx, kH1, 0); P(p.fx, kToneLayer, (float)s); P(p.fx, kToneMix, 100);
            P(p.fx, kTemperament, 3);
            auto m = noteRender(p, 67, 1.5);   // G4
            double f = s == 2 ? spectralPeakNear(m, (int)(0.9 * sr), (int)(0.55 * sr), sr, 330.0, 460.0)
                              : estimateF0(m, (int)(0.05 * sr), (int)(1.2 * sr), sr, 100, 2000);
            double exp = expectedHz(67, 440, 3, 0, 1.0, 0);
            std::snprintf(buf, sizeof buf, "Tone Layer %s alone (Just): G4 measured %.2f Hz (expected %.2f, %.2f cents), rms %.4f", tl[s], f, exp, cents(f, exp), rms(m, (int)(0.05 * sr), (int)(1.0 * sr)));
            check(std::fabs(cents(f, exp)) < 12.0 && rms(m, (int)(0.05 * sr), (int)(1.0 * sr)) > 0.003, buf);
        }
    }

    // ---- 9. finite / denormals across extreme settings ----
    {
        long bad = 0, den = 0; double peak = 0;
        uint32_t rng = 12345;
        for (int trial = 0; trial < 12; ++trial)
        {
            Plug p(trial % 2 ? 48000.0 : 44100.0);
            for (int i = 0; i < 38; ++i) { rng = rng * 1664525u + 1013904223u; p.fx->setParameter(p.fx, i, (rng >> 8) / 16777216.0f); }
            if (trial == 0) for (int i = 0; i < 38; ++i) p.fx->setParameter(p.fx, i, 1.0f);
            if (trial == 1) for (int i = 0; i < 38; ++i) p.fx->setParameter(p.fx, i, 0.0f);
            std::vector<Ev> ev;
            for (int k = 0; k < 10; ++k) ev.push_back({k * 300, 0x90, (uint8_t)(24 + k * 10), 127});
            ev.push_back({(int)(1.0 * sr), 0xB0, 64, 127});
            for (int k = 0; k < 10; ++k) ev.push_back({(int)(1.2 * sr), 0x80, (uint8_t)(24 + k * 10), 0});
            ev.push_back({(int)(1.5 * sr), 0xB0, 64, 0});
            ev.push_back({(int)(1.6 * sr), 0xE0, 0, 0});
            std::vector<float> L, R;
            render(p.fx, (int)(4.0 * sr), ev, L, R);
            for (size_t i = 0; i < L.size(); ++i)
                for (float v : {L[i], R[i]})
                {
                    if (!std::isfinite(v)) ++bad;
                    if (v != 0.0f && std::fabs(v) < 1.17549435e-38f) ++den;
                    peak = std::max(peak, (double)std::fabs(v));
                }
        }
        std::snprintf(buf, sizeof buf, "12 extreme/random patches at 44.1 & 48 kHz, 10-note clusters: %ld non-finite, %ld denormal samples, peak %.3f", bad, den, peak);
        check(bad == 0 && den == 0 && peak <= 1.0, buf);
    }

    // ---- 10. polyphony and mono ----
    {
        Plug p(sr);
        std::vector<float> L, R;
        std::vector<Ev> ev;
        for (int k = 0; k < 8; ++k) ev.push_back({0, 0x90, (uint8_t)(48 + k * 3), 100});
        render(p.fx, (int)(1.0 * sr), ev, L, R);
        double a8 = std::sqrt(0.5 * (std::pow(rms(L, (int)(0.5 * sr), (int)(1.0 * sr)), 2) + std::pow(rms(R, (int)(0.5 * sr), (int)(1.0 * sr)), 2)));
        Plug q(sr);
        render(q.fx, (int)(1.0 * sr), {{0, 0x90, 48, 100}}, L, R);
        double a1 = std::sqrt(0.5 * (std::pow(rms(L, (int)(0.5 * sr), (int)(1.0 * sr)), 2) + std::pow(rms(R, (int)(0.5 * sr), (int)(1.0 * sr)), 2)));
        std::snprintf(buf, sizeof buf, "polyphony: 1 note rms %.4f, 8 notes rms %.4f (all 8 voices sound)", a1, a8);
        // v0.2 default is Pythagorean: stacked minor thirds beat differently, so compare levels loosely and
        // confirm all 8 fundamentals are present in the spectrum of the 8-note chord.
        {
            Plug pc(sr);
            std::vector<float> CL, CR;
            std::vector<Ev> cev;
            for (int k = 0; k < 8; ++k) cev.push_back({0, 0x90, (uint8_t)(48 + k * 3), 100});
            render(pc.fx, (int)(1.0 * sr), cev, CL, CR);
            int present = 0;
            for (int k = 0; k < 8; ++k)
            {
                int note = 48 + k * 3;
                double f = expectedHz(note, 432.0, 1, 0, 1.0, 0);
                double best = 0, ref = 0;
                int a0 = (int)(0.3 * sr), N = (int)(0.65 * sr);
                for (double ff = f * 0.985; ff <= f * 1.015; ff += 0.2)
                {
                    double re = 0, im = 0;
                    for (int i = 0; i < N; ++i) { double ph = 2 * M_PI * ff * i / sr; double v = CL[(size_t)(a0 + i)] + CR[(size_t)(a0 + i)]; re += v * std::cos(ph); im -= v * std::sin(ph); }
                    best = std::max(best, std::sqrt(re * re + im * im));
                }
                for (double ff = 100.0; ff <= 1000.0; ff += 0.5)
                {
                    double re = 0, im = 0;
                    for (int i = 0; i < N; ++i) { double ph = 2 * M_PI * ff * i / sr; double v = CL[(size_t)(a0 + i)] + CR[(size_t)(a0 + i)]; re += v * std::cos(ph); im -= v * std::sin(ph); }
                    ref = std::max(ref, std::sqrt(re * re + im * im));
                }
                if (best > ref * 0.1) ++present;
            }
            std::snprintf(buf, sizeof buf, "polyphony: 1 note rms %.4f, 8 notes rms %.4f; %d of 8 chord fundamentals present in the spectrum", a1, a8, present);
            check(present == 8 && a8 > 0.5 * a1, buf);
        }
        (void)0;

        // Mono mode: second note replaces first; releasing it returns to held first (legato)
        Plug m(sr); pureTone(m.fx); P(m.fx, kTemperament, 0); P(m.fx, kPolyMono, 1);
        render(m.fx, (int)(3.0 * sr), {{0, 0x90, 60, 100}, {(int)(1.0 * sr), 0x90, 67, 100}, {(int)(2.0 * sr), 0x80, 67, 0}}, L, R);
        std::vector<float> mm(L.size()); for (size_t i = 0; i < L.size(); ++i) mm[i] = 0.5f * (L[i] + R[i]);
        double f1 = estimateF0(mm, (int)(0.3 * sr), (int)(0.6 * sr), sr);
        double f2 = estimateF0(mm, (int)(1.3 * sr), (int)(0.6 * sr), sr);
        double f3 = estimateF0(mm, (int)(2.3 * sr), (int)(0.6 * sr), sr);
        double c4 = 261.6256;
        std::snprintf(buf, sizeof buf, "Mono legato: %.1f Hz -> %.1f Hz -> %.1f Hz (C4, G4, back to held C4)", f1, f2, f3);
        check(std::fabs(cents(f1, c4)) < 2 && std::fabs(cents(f2, c4) - 700) < 3 && std::fabs(cents(f3, c4)) < 2, buf);

        // Glide: mono, glide 500 ms, pitch midway partway through
        Plug g(sr); pureTone(g.fx); P(g.fx, kTemperament, 0); P(g.fx, kPolyMono, 1); P(g.fx, kGlide, 500);
        render(g.fx, (int)(3.0 * sr), {{0, 0x90, 48, 100}, {(int)(1.0 * sr), 0x90, 72, 100}}, L, R);
        for (size_t i = 0; i < L.size(); ++i) mm[i] = 0.5f * (L[i] + R[i]);
        double g0 = estimateF0(mm, (int)(0.5 * sr), (int)(0.45 * sr), sr);
        double gm = estimateF0(mm, (int)(1.20 * sr), (int)(0.06 * sr), sr, 60, 1200);
        double g1 = estimateF0(mm, (int)(1.8 * sr), (int)(1.0 * sr), sr);
        std::snprintf(buf, sizeof buf, "Mono Glide 500 ms, C3 -> C5: start %.1f Hz, ~0.23 s in %.1f Hz (in transit), after %.1f Hz", g0, gm, g1);
        check(std::fabs(cents(g0, 130.8128)) < 3 && cents(gm, g0) > 150 && cents(gm, g0) < 2250 && std::fabs(cents(g1, 523.2511)) < 3, buf);
    }

    // ---- 11. sustain pedal, all notes off ----
    {
        Plug p(sr);
        std::vector<float> L, R;
        render(p.fx, (int)(3.0 * sr), {{0, 0x90, 60, 100}, {(int)(0.2 * sr), 0xB0, 64, 127}, {(int)(0.4 * sr), 0x80, 60, 0}, {(int)(1.5 * sr), 0xB0, 64, 0}}, L, R);
        double held = rms(L, (int)(1.2 * sr), (int)(1.45 * sr));
        double after = rms(L, (int)(2.8 * sr), (int)(3.0 * sr));
        std::snprintf(buf, sizeof buf, "sustain pedal CC64 holds after Note Off (rms %.4f), releases on pedal up (rms %.6f)", held, after);
        check(held > 0.01 && after < held * 0.01, buf);
        Plug q(sr);
        render(q.fx, (int)(3.0 * sr), {{0, 0x90, 60, 100}, {100, 0x90, 64, 100}, {(int)(1.0 * sr), 0xB0, 120, 0}}, L, R);
        double aq = rms(L, (int)(1.1 * sr), (int)(1.3 * sr));
        std::snprintf(buf, sizeof buf, "CC120 All Sound Off silences immediately (rms %.6f)", aq);
        check(aq < 2e-3, buf);
    }

    // ---- 12. mono compatibility ----
    std::printf("\n== Mono compatibility ==\n");
    {
        for (int cfg = 0; cfg < 3; ++cfg)
        {
            Plug p(sr);
            P(p.fx, kStereoSpread, cfg == 2 ? 0 : 100);
            P(p.fx, kChorusMix, cfg == 0 ? 0 : 100);
            P(p.fx, kEchoMix, 30);
            std::vector<float> L, R;
            std::vector<Ev> ev = {{0, 0x90, 48, 100}, {10, 0x90, 52, 100}, {20, 0x90, 55, 100}, {30, 0x90, 59, 100}};
            render(p.fx, (int)(3.0 * sr), ev, L, R);
            std::vector<float> M(L.size()); for (size_t i = 0; i < L.size(); ++i) M[i] = 0.5f * (L[i] + R[i]);
            int a = (int)(0.5 * sr), b = (int)(2.9 * sr);
            double rl = rms(L, a, b), rr = rms(R, a, b), rm = rms(M, a, b);
            double ref = std::sqrt(0.5 * (rl * rl + rr * rr));
            // correlation L/R
            double slr = 0, sll = 0, srr = 0;
            for (int i = a; i < b; ++i) { slr += (double)L[(size_t)i] * R[(size_t)i]; sll += (double)L[(size_t)i] * L[(size_t)i]; srr += (double)R[(size_t)i] * R[(size_t)i]; }
            double corr = slr / std::sqrt(sll * srr);
            const char* cn[3] = {"Spread 100, Chorus 0", "Spread 100, Chorus 100", "Spread 0, Chorus 100"};
            std::snprintf(buf, sizeof buf, "%s: mono-sum rms vs stereo %.2f dB, L/R correlation %+.2f", cn[cfg], 20 * std::log10(rm / ref), corr);
            check(20 * std::log10(rm / ref) > -3.0 && corr > 0.0, buf);
        }
    }

    // ---- 13. CPU ----
    std::printf("\n== CPU (desktop x86-64 native build, 8 voices, default patch, 44.1 kHz, block 128) ==\n");
    {
        Plug p(sr);
        std::vector<Ev> ev;
        for (int k = 0; k < 8; ++k) ev.push_back({0, 0x90, (uint8_t)(48 + k * 2), 100});
        std::vector<float> L, R;
        render(p.fx, 4410, ev, L, R);   // warm up
        const int secs = 20;
        auto t0 = std::chrono::steady_clock::now();
        render(p.fx, (int)(secs * sr), {}, L, R);
        auto t1 = std::chrono::steady_clock::now();
        double el = std::chrono::duration<double>(t1 - t0).count();
        std::snprintf(buf, sizeof buf, "CPU 8 voices sustained: %.2f%% of real time (%.3f s audio in %.4f s)", 100.0 * el / secs, (double)secs, el);
        check(100.0 * el / secs < 5.0, buf);
        // worst case: all sources + all FX
        Plug q(sr);
        P(q.fx, kSubWave, 4); P(q.fx, kToneLayer, 1); P(q.fx, kChorusMix, 100); P(q.fx, kEchoMix, 50); P(q.fx, kTremRate, 6); P(q.fx, kVibRate, 5); P(q.fx, kVibDepth, 30); P(q.fx, kLeslie, 75);
        render(q.fx, 4410, ev, L, R);
        t0 = std::chrono::steady_clock::now();
        render(q.fx, (int)(secs * sr), {}, L, R);
        t1 = std::chrono::steady_clock::now();
        el = std::chrono::duration<double>(t1 - t0).count();
        std::snprintf(buf, sizeof buf, "CPU 8 voices, Bell + Pluck + chorus/leslie/echo/trem/vib all on: %.2f%% of real time", 100.0 * el / secs);
        check(100.0 * el / secs < 5.0, buf);
    }


    // ---- v0.2 per-tab Reset controls ----
    std::printf("\n== v0.3 per-tab Reset buttons (150 ms hold) ==\n");
    {
        // startup pitch: default patch A4 should be 432 Hz (Pythagorean keeps A at the reference)
        {
            Plug p(sr); pureTone(p.fx); P(p.fx, kRefPitch, 1);
            auto m = noteRender(p, 60, 1.5);   // Root Key C: the root itself sits at its 12-TET pitch from A=432
            double f = estimateF0(m, (int)(0.3 * sr), (int)(1.1 * sr), sr);
            const double c4_432 = 432.0 * std::pow(2.0, -9.0 / 12.0);
            std::snprintf(buf, sizeof buf, "startup default C4 (Root C) = %.3f Hz, expected %.3f Hz from the 432 Hz reference (%.2f cents)", f, c4_432, cents(f, c4_432));
            check(std::fabs(cents(f, c4_432)) < 1.0, buf);
            Plug q(sr); pureTone(q.fx); P(q.fx, kRefPitch, 1);
            auto m2 = noteRender(q, 64, 1.5);
            double f2 = estimateF0(m2, (int)(0.3 * sr), (int)(1.1 * sr), sr);
            double c4 = 432.0 * std::pow(2.0, -9 / 12.0);
            std::snprintf(buf, sizeof buf, "startup default E4 = %.2f cents above C4 (Pythagorean 81/64 = 407.82)", cents(f2, c4));
            check(std::fabs(cents(f2, c4) - 407.82) < 1.0, buf);
        }
        const char* rn[4] = {"Reset Tune", "Reset Synth", "Reset Mix", "Reset FX"};
        auto tabOf = [](int i) { return i < 6 ? 0 : (i == kVibRate || i == kVibDepth) ? 3 : i < 20 ? 1 : (i < 28 || i == kExpression) ? 2 : (i < 38 || i == kLeslie) ? 3 : 4; };
        auto isSound = [](int i) { return i < 38 || i == kLeslie || i == kExpression; };
        for (int b = 0; b < 4; ++b)
        {
            Plug p(sr);
            AEffect* fx = p.fx;
            std::vector<float> defs(44);
            for (int i = 0; i < 44; ++i) defs[(size_t)i] = fx->getParameter(fx, i);
            // move every sound parameter away from its default (0..37 plus Leslie and Expression)
            for (int i = 0; i < 44; ++i)
            {
                if (!isSound(i)) continue;
                float d = defs[(size_t)i];
                float v = d < 0.5f ? std::min(1.0f, d + 0.3f) : std::max(0.0f, d - 0.3f);
                fx->setParameter(fx, i, v);
            }
            std::vector<float> changed(44);
            for (int i = 0; i < 44; ++i) changed[(size_t)i] = fx->getParameter(fx, i);
            int moved = 0; for (int i = 0; i < 44; ++i) if (isSound(i) && std::fabs(changed[(size_t)i] - defs[(size_t)i]) > 1e-4f) ++moved;
            for (int i = 0; i < 64; ++i) gAutoCount[i] = 0;
            fx->setParameter(fx, kResetTune + b, 1.0f);       // Off -> Reset
            std::vector<float> L, R;
            render(fx, 128, {}, L, R);                        // one 128-sample block applies the pending reset
            std::this_thread::sleep_for(std::chrono::milliseconds(80));   // notifier thread
            int wrongTab = 0, notReset = 0, otherChanged = 0, notified = 0, missingNotify = 0;
            std::string detail;
            for (int i = 0; i < 44; ++i)
            {
                if (!isSound(i)) continue;
                float now = fx->getParameter(fx, i);
                if (tabOf(i) == b)
                {
                    if (std::fabs(now - defs[(size_t)i]) > 1e-4f) { ++notReset; detail += " notrestored:" + std::to_string(i); }
                    if (gAutoCount[i].load() > 0) ++notified; else { ++missingNotify; detail += " nonotify:" + std::to_string(i); }
                }
                else if (std::fabs(now - changed[(size_t)i]) > 1e-4f) { ++otherChanged; detail += " disturbed:" + std::to_string(i); }
                else if (gAutoCount[i].load() > 0) { ++wrongTab; detail += " extranotify:" + std::to_string(i); }
            }
            // v0.3: right after the first block the button must still be On (red), and not yet told to go Off
            bool btnStillOn = fx->getParameter(fx, kResetTune + b) >= 0.5f;
            int btnNotifyEarly = gAutoCount[kResetTune + b].load();
            // run audio until just under 150 ms after the press block: 128-sample blocks, 44100 Hz
            // press block is not counted; 51 blocks * 128 = 6528 samples = 148.0 ms -> still On
            for (int k = 0; k < 51; ++k) render(fx, 128, {}, L, R);
            bool btnOnBefore = fx->getParameter(fx, kResetTune + b) >= 0.5f;
            // one more block crosses 150 ms (52 * 128 = 6656 samples = 150.9 ms) -> Off
            render(fx, 128, {}, L, R);
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
            bool btnBack = fx->getParameter(fx, kResetTune + b) < 0.5f;
            int btnNotify = gAutoCount[kResetTune + b].load();
            bool othersOff = true;
            for (int k = 0; k < 4; ++k) if (k != b && fx->getParameter(fx, kResetTune + k) >= 0.5f) othersOff = false;
            std::snprintf(buf, sizeof buf, "%s: %d params moved away first; own tab restored %s, other tabs untouched %s, host notified for %d own-tab params (%d missing), button still On after press block %s (early Off notices %d), still On at 148 ms %s, Off after 150 ms %s ('%s', host notified %d), other Resets Off %s%s",
                          rn[b], moved, notReset ? "NO" : "yes", otherChanged ? "NO" : "yes", notified, missingNotify,
                          btnStillOn ? "yes" : "NO", btnNotifyEarly, btnOnBefore ? "yes" : "NO",
                          btnBack ? "yes" : "NO", disp(fx, kResetTune + b).c_str(), btnNotify, othersOff ? "yes" : "no", detail.c_str());
            check(moved >= 36 && notReset == 0 && otherChanged == 0 && missingNotify == 0 && wrongTab == 0 && btnStillOn && btnNotifyEarly == 0 && btnOnBefore && btnBack && btnNotify > 0 && othersOff, buf);
        }
        // Reset controls are not automatable
        {
            Plug p(sr);
            bool na = true;
            for (int k = 0; k < 4; ++k) if (p.fx->dispatcher(p.fx, effCanBeAutomated, kResetTune + k, 0, nullptr, 0)) na = false;
            check(na, "Reset Tune / Synth / Mix / FX are not automatable");
        }
    }


    // ---- v0.4 Leslie rotary speaker & MIDI CC1 / CC7 / CC11 / CC121 ----
    std::printf("\n== v0.4 Leslie rotary speaker & MIDI CC animation ==\n");
    {
        // 1. Leslie bypass at 0 matches dry output; Leslie > 0 modulates audio even when Vib Depth == 0
        {
            auto run = [&](float les, float vd, float vr, float sp, std::vector<float>& L, std::vector<float>& R) {
                Plug p(sr);
                P(p.fx, kChorusMix, 0); P(p.fx, kEchoMix, 0); P(p.fx, kTremRate, 0);
                P(p.fx, kSubWave, 1); P(p.fx, kSubLevel, 60); P(p.fx, kCutoff, 9000);
                P(p.fx, kStereoSpread, sp); P(p.fx, kVibRate, vr); P(p.fx, kVibDepth, vd);
                P(p.fx, kLeslie, les);
                render(p.fx, (int)(3.0 * sr), {{0, 0x90, 60, 100}}, L, R);
            };
            std::vector<float> dL, dR, wL, wR;
            run(0, 0, 0, 0, dL, dR);
            run(80, 0, 0, 100, wL, wR);
            // Measure RMS modulation depth over 50 ms windows in the second half (after spin-up)
            auto envSpread = [&](const std::vector<float>& x) {
                double mn = 1e9, mx = 0;
                int win = (int)(0.04 * sr);
                for (int a = (int)(1.5 * sr); a + win < (int)(2.9 * sr); a += win / 2)
                {
                    double r = rms(x, a, a + win);
                    if (r < mn) mn = r;
                    if (r > mx) mx = r;
                }
                return mx / std::max(mn, 1e-9);
            };
            double dryMod = envSpread(dL), wetMod = envSpread(wL);
            // Stereo difference with Spread 100
            double diff = 0, sig = 0;
            for (int i = (int)(1.5 * sr); i < (int)(2.9 * sr); ++i)
            {
                double d = (double)wL[(size_t)i] - wR[(size_t)i];
                diff += d * d; sig += (double)wL[(size_t)i] * wL[(size_t)i];
            }
            double sideRatio = std::sqrt(diff / std::max(sig, 1e-12));
            std::snprintf(buf, sizeof buf, "Leslie modulation (Vib Depth 0 baseline): dry env ratio %.2f, wet env ratio %.2f, stereo side/L %.2f", dryMod, wetMod, sideRatio);
            check(dryMod < 1.10 && wetMod > 1.18 && sideRatio > 0.10, buf);
        }

        // 2. Leslie mono compatibility: Spread 100, Leslie 100, Vib Depth 100
        {
            Plug p(sr);
            P(p.fx, kStereoSpread, 100); P(p.fx, kChorusMix, 40); P(p.fx, kEchoMix, 20);
            P(p.fx, kLeslie, 100); P(p.fx, kVibRate, 6.5f); P(p.fx, kVibDepth, 100);
            std::vector<float> L, R;
            std::vector<Ev> ev = {{0, 0x90, 48, 100}, {10, 0x90, 52, 100}, {20, 0x90, 55, 100}, {30, 0x90, 59, 100}};
            render(p.fx, (int)(3.5 * sr), ev, L, R);
            std::vector<float> M(L.size()); for (size_t i = 0; i < L.size(); ++i) M[i] = 0.5f * (L[i] + R[i]);
            int a = (int)(1.2 * sr), b = (int)(3.4 * sr);
            double rl = rms(L, a, b), rr = rms(R, a, b), rm = rms(M, a, b);
            double ref = std::sqrt(0.5 * (rl * rl + rr * rr));
            double slr = 0, sll = 0, srr = 0;
            for (int i = a; i < b; ++i) { slr += (double)L[(size_t)i] * R[(size_t)i]; sll += (double)L[(size_t)i] * L[(size_t)i]; srr += (double)R[(size_t)i] * R[(size_t)i]; }
            double corr = slr / std::sqrt(sll * srr);
            std::snprintf(buf, sizeof buf, "Leslie mono compatibility (Spread 100, Leslie 100, Vib Depth 100): mono-sum vs stereo %.2f dB, L/R correlation %+.2f", 20 * std::log10(rm / ref), corr);
            check(20 * std::log10(rm / ref) > -3.0 && corr > 0.0, buf);
        }

        // 3. Vibrato handoff: low-frequency pure tone (300 Hz, below 800 Hz crossover) with Vib Rate 6 Hz, Vib Depth 100 c.
        //    When Leslie == 0: oscillator vibrato swings pitch strongly (~100 cents).
        //    When Leslie > 0: oscillator vibrato is disabled, so the 300 Hz drum band has only subtle Doppler (< 15 cents).
        {
            auto pitchSwing = [&](float les) {
                Plug p(sr); pureTone(p.fx);
                P(p.fx, kVibRate, 6.0f); P(p.fx, kVibDepth, 100.0f); P(p.fx, kLeslie, les);
                auto m = noteRender(p, 62, 2.0); // D4 ~293.7 Hz
                double mn = 1e9, mx = 0;
                int win = (int)(0.04 * sr);
                for (int a = (int)(0.5 * sr); a + win < (int)(1.8 * sr); a += (int)(0.015 * sr))
                {
                    double f = estimateF0(m, a, win, sr, 200, 450);
                    if (f < mn) mn = f;
                    if (f > mx) mx = f;
                }
                return cents(mx, mn);
            };
            double swOff = pitchSwing(0.0f), swOn = pitchSwing(100.0f);
            std::snprintf(buf, sizeof buf, "Vibrato handoff (D4, Vib 6 Hz / 100 c): Leslie=0 pitch swing %.1f c, Leslie=100 pitch swing %.1f c (osc vibrato off)", swOff, swOn);
            check(swOff > 120.0 && swOn < 0.5 * swOff, buf);   // Leslie keeps only its own (smaller) Doppler swing
        }

        // 4. Motor inertia: switch Leslie from 1% (Chorale) to 100% (Tremolo 8 Hz); count AM peaks in early (0.1..0.7 s) vs late (2.4..3.0 s) window.
        {
            Plug p(sr);
            P(p.fx, kChorusMix, 0); P(p.fx, kEchoMix, 0); P(p.fx, kTremRate, 0); P(p.fx, kStereoSpread, 0);
            P(p.fx, kH1, 0); P(p.fx, kH2, 0); P(p.fx, kH3, 0); P(p.fx, kH4, 0); P(p.fx, kH5, 100);
            P(p.fx, kSubWave, 0); P(p.fx, kToneLayer, 0); P(p.fx, kCutoff, 16000); P(p.fx, kSustain, 100); P(p.fx, kDecay, 4000);
            P(p.fx, kVibRate, 8.0f); P(p.fx, kVibDepth, 100.0f); P(p.fx, kLeslie, 1.0f);
            std::vector<float> L, R;
            render(p.fx, (int)(0.4 * sr), {{0, 0x90, 69, 100}}, L, R); // A4 -> H5 at 2200 Hz (pure horn band)
            P(p.fx, kLeslie, 100.0f);
            render(p.fx, (int)(3.4 * sr), {}, L, R);
            // AM rate from the envelope spectrum: modulation frequency with the strongest line in 0.3..12 Hz
            auto amRate = [&](int a, int b) {
                int hop = (int)(0.004 * sr);
                int win = (int)(0.010 * sr);
                std::vector<double> env;
                for (int i = a; i + win < b; i += hop) env.push_back(rms(L, i, i + win));
                double mean = 0; for (double v : env) mean += v; mean /= std::max((size_t)1, env.size());
                for (double& v : env) v -= mean;
                double er = (double)sr / hop, best = 0, bestF = 0;
                for (double f = 0.3; f <= 12.0; f += 0.05)
                {
                    double re = 0, im = 0;
                    for (size_t k = 0; k < env.size(); ++k) { double w = 2 * M_PI * f * k / er; re += env[k] * std::cos(w); im += env[k] * std::sin(w); }
                    double m = re * re + im * im;
                    if (m > best) { best = m; bestF = f; }
                }
                return bestF;
            };
            double earlyHz = amRate((int)(0.05 * sr), (int)(0.85 * sr));
            double lateHz  = amRate((int)(2.40 * sr), (int)(3.30 * sr));
            std::snprintf(buf, sizeof buf, "Leslie motor inertia (1%% -> 100%% @ 8 Hz): AM rate early (0.05-0.85 s) %.2f Hz, late (2.4-3.3 s) %.2f Hz (ramps up toward 8 Hz)", earlyHz, lateHz);
            check(lateHz > earlyHz + 1.5 && lateHz > 6.5 && lateHz < 9.0 && earlyHz < 5.0, buf);
        }

        // 5. MIDI CC1 (Leslie), CC11 (Expression, pre-FX), CC7 (Master Level, post-FX), CC121 (Reset All Controllers)
        //    plus background audioMasterAutomate coalesced knob animation.
        {
            Plug p(sr);
            AEffect* fx = p.fx;
            for (int i = 0; i < 64; ++i) { gAutoCount[i] = 0; gAutoLastVal[i] = -1; }
            std::vector<float> L, R;
            // Rapid CC1 sweep in 10 steps in a single short render -> should coalesce and land on final value 127 (100%)
            std::vector<Ev> ev;
            for (int k = 1; k <= 10; ++k) ev.push_back({k * 16, 0xB0, 1, (uint8_t)(k * 12)});
            ev.push_back({200, 0xB0, 1, 127});
            ev.push_back({220, 0xB0, 11, 64});   // Expression ~50.4%
            ev.push_back({240, 0xB0, 7, 100});   // Master Level ~78.7%
            render(fx, 512, ev, L, R);
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            float les = fx->getParameter(fx, kLeslie);
            float exp = fx->getParameter(fx, kExpression);
            float mst = fx->getParameter(fx, kMaster);
            int cLes = gAutoCount[kLeslie].load(), cExp = gAutoCount[kExpression].load(), cMst = gAutoCount[kMaster].load();
            int vLes = gAutoLastVal[kLeslie].load();
            std::snprintf(buf, sizeof buf, "MIDI CC1/CC11/CC7 animation: Leslie=%.3f (auto %d, last %d), Expr=%.3f (auto %d), Master=%.3f (auto %d)",
                          les, cLes, vLes, exp, cExp, mst, cMst);
            check(std::fabs(les - 1.0f) < 1e-3f && std::fabs(exp - 64.0f / 127.0f) < 1e-3f && std::fabs(mst - 100.0f / 127.0f) < 1e-3f
                  && cLes >= 1 && cLes <= 3 && vLes == 10000 && cExp >= 1 && cMst >= 1, buf);

            // CC121 resets Leslie -> 0 and Expression -> 100%, leaves Master Level alone
            for (int i = 0; i < 64; ++i) gAutoCount[i] = 0;
            render(fx, 256, {{0, 0xB0, 121, 0}}, L, R);
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            bool ok121 = fx->getParameter(fx, kLeslie) < 1e-4f
                      && std::fabs(fx->getParameter(fx, kExpression) - 1.0f) < 1e-4f
                      && std::fabs(fx->getParameter(fx, kMaster) - 100.0f / 127.0f) < 1e-3f
                      && gAutoCount[kLeslie].load() >= 1 && gAutoCount[kExpression].load() >= 1 && gAutoCount[kMaster].load() == 0;
            std::snprintf(buf, sizeof buf, "MIDI CC121 Reset All Controllers: Leslie=%.2f, Expr=%.2f, Master=%.3f (unchanged)",
                          fx->getParameter(fx, kLeslie), fx->getParameter(fx, kExpression), fx->getParameter(fx, kMaster));
            check(ok121, buf);

            // ---- v0.5 Expression (FX-only multiplier: Chorus wet, Echo send, Tremolo depth) ----
            std::printf("\n== v0.5/v0.6 Expression (Chorus, Echo, Tremolo, vibrato) & Master Level 0-11 display ==\n");

            // 5a. Dry synth note is unchanged by Expression (all FX off)
            {
                Plug a(sr), b(sr);
                for (AEffect* f : {a.fx, b.fx}) {
                    P(f, kChorusMix, 0); P(f, kEchoMix, 0); P(f, kTremRate, 0); P(f, kLeslie, 0);
                }
                auto settle = [&](AEffect* f) { std::vector<float> sL, sR; render(f, (int)(0.25 * sr), {}, sL, sR); };
                P(a.fx, kExpression, 100);
                P(b.fx, kExpression, 0);
                settle(a.fx); settle(b.fx);
                std::vector<float> aL, aR, bL, bR;
                std::vector<Ev> ev = {{0, 0x90, 60, 100}, {(int)(0.35 * sr), 0x80, 60, 0}};
                render(a.fx, (int)(0.5 * sr), ev, aL, aR);
                render(b.fx, (int)(0.5 * sr), ev, bL, bR);
                double rA = rms(aL, (int)(0.05 * sr), (int)(0.30 * sr));
                double rB = rms(bL, (int)(0.05 * sr), (int)(0.30 * sr));
                double maxDiff = 0.0;
                for (size_t i = 0; i < aL.size(); ++i) maxDiff = std::max(maxDiff, (double)std::fabs(aL[i] - bL[i]));
                std::snprintf(buf, sizeof buf, "Expression=0 leaves dry note unchanged: rms100=%.4f rms0=%.4f maxDiff=%.6f", rA, rB, maxDiff);
                check(rA > 0.05 && std::fabs(rA - rB) < 1e-5 && maxDiff < 1e-5, buf);
            }

            // 5b. Echo send gated by Expression, and existing echo tail rings out after Expression drops to 0
            {
                // Case 1: note plays with Expression=100, releases at 0.15s, CC11 drops to 0 at 0.16s -> echo tail still rings out at 0.35..0.65s
                Plug q(sr);
                P(q.fx, kChorusMix, 0); P(q.fx, kTremRate, 0); P(q.fx, kLeslie, 0);
                P(q.fx, kRelease, 20); P(q.fx, kEchoTime, 180); P(q.fx, kEchoFdbk, 65); P(q.fx, kEchoMix, 80);
                std::vector<Ev> ev2 = {{0, 0x90, 60, 110}, {(int)(0.15 * sr), 0x80, 60, 0}, {(int)(0.16 * sr), 0xB0, 11, 0}};
                render(q.fx, (int)(0.8 * sr), ev2, L, R);
                double tailRms = rms(L, (int)(0.35 * sr), (int)(0.65 * sr));

                // Case 2: note plays while Expression=0 -> dry note is loud at 0.05..0.14s, but NO new echo enters delay line so 0.35..0.65s is silent
                Plug q0(sr);
                P(q0.fx, kChorusMix, 0); P(q0.fx, kTremRate, 0); P(q0.fx, kLeslie, 0);
                P(q0.fx, kRelease, 20); P(q0.fx, kEchoTime, 180); P(q0.fx, kEchoFdbk, 65); P(q0.fx, kEchoMix, 80);
                P(q0.fx, kExpression, 0);
                { std::vector<float> sL, sR; render(q0.fx, (int)(0.25 * sr), {}, sL, sR); }
                std::vector<Ev> ev0 = {{0, 0x90, 60, 110}, {(int)(0.15 * sr), 0x80, 60, 0}};
                render(q0.fx, (int)(0.8 * sr), ev0, L, R);
                double dryAtZero = rms(L, (int)(0.05 * sr), (int)(0.14 * sr));
                double noEchoTail = rms(L, (int)(0.35 * sr), (int)(0.65 * sr));

                // Case 3: Post-FX CC7 = 0 silences output completely (including echo tail)
                Plug q2(sr);
                P(q2.fx, kChorusMix, 0); P(q2.fx, kRelease, 20);
                P(q2.fx, kEchoTime, 180); P(q2.fx, kEchoFdbk, 65); P(q2.fx, kEchoMix, 80);
                std::vector<Ev> ev3 = {{0, 0x90, 60, 110}, {(int)(0.15 * sr), 0x80, 60, 0}, {(int)(0.16 * sr), 0xB0, 7, 0}};
                render(q2.fx, (int)(0.8 * sr), ev3, L, R);
                double postRms = rms(L, (int)(0.35 * sr), (int)(0.65 * sr));

                std::snprintf(buf, sizeof buf, "Echo send gated by Expression: existing tail=%.4f, Expr=0 dry=%.4f new-echo-tail=%.6f, CC7=0=%.6f",
                              tailRms, dryAtZero, noEchoTail, postRms);
                check(tailRms > 0.01 && dryAtZero > 0.05 && noEchoTail < 0.0005 && postRms < 0.0005, buf);
            }

            // 5c. Chorus wet gated by Expression, returning dry to full when Expression=0
            {
                Plug dryP(sr), ch0(sr), ch100(sr);
                for (AEffect* f : {dryP.fx, ch0.fx, ch100.fx}) {
                    P(f, kEchoMix, 0); P(f, kTremRate, 0); P(f, kLeslie, 0);
                }
                P(dryP.fx, kChorusMix, 0);   P(dryP.fx, kExpression, 100);
                P(ch0.fx,  kChorusMix, 100); P(ch0.fx,  kExpression, 0);
                P(ch100.fx,kChorusMix, 100); P(ch100.fx,kExpression, 100);
                { std::vector<float> sL, sR; render(dryP.fx, (int)(0.25 * sr), {}, sL, sR); render(ch0.fx, (int)(0.25 * sr), {}, sL, sR); render(ch100.fx, (int)(0.25 * sr), {}, sL, sR); }
                std::vector<float> dL, dR, zL, zR, fL, fR;
                std::vector<Ev> ev = {{0, 0x90, 60, 100}};
                render(dryP.fx,  (int)(0.5 * sr), ev, dL, dR);
                render(ch0.fx,   (int)(0.5 * sr), ev, zL, zR);
                render(ch100.fx, (int)(0.5 * sr), ev, fL, fR);
                double diffZero = 0.0, diffFull = 0.0;
                for (size_t i = (size_t)(0.1 * sr); i < dL.size(); ++i) {
                    diffZero = std::max(diffZero, (double)std::fabs(dL[i] - zL[i]));
                    diffFull = std::max(diffFull, (double)std::fabs(dL[i] - fL[i]));
                }
                std::snprintf(buf, sizeof buf, "Chorus gated by Expression: maxDiff(Chorus100+Expr0 vs Dry)=%.6f, maxDiff(Chorus100+Expr100 vs Dry)=%.4f",
                              diffZero, diffFull);
                check(diffZero < 1e-5 && diffFull > 0.02, buf);
            }

            // 5d. Tremolo depth gated by Expression (Expr=0 -> steady dry; Expr=100 -> deep AM)
            {
                Plug t0(sr), t100(sr);
                for (AEffect* f : {t0.fx, t100.fx}) {
                    P(f, kChorusMix, 0); P(f, kEchoMix, 0); P(f, kLeslie, 0);
                    P(f, kTremRate, 6.0f); P(f, kTremDepth, 100); P(f, kTremShape, 0);
                }
                P(t0.fx, kExpression, 0);
                P(t100.fx, kExpression, 100);
                std::vector<float> aL, aR, bL, bR;
                std::vector<Ev> ev = {{0, 0x90, 60, 100}};
                render(t0.fx,   (int)(0.8 * sr), ev, aL, aR);
                render(t100.fx, (int)(0.8 * sr), ev, bL, bR);
                auto envRatio = [&](const std::vector<float>& x) {
                    double mn = 1e9, mx = 0.0;
                    int win = (int)(0.02 * sr);
                    for (int s = (int)(0.15 * sr); s + win < (int)(0.75 * sr); s += win) {
                        double r = rms(x, s, s + win);
                        mn = std::min(mn, r); mx = std::max(mx, r);
                    }
                    return mx / std::max(mn, 1e-9);
                };
                double rat0 = envRatio(aL), rat100 = envRatio(bL);
                std::snprintf(buf, sizeof buf, "Tremolo gated by Expression: envRatio(Expr=0)=%.3f, envRatio(Expr=100)=%.2f", rat0, rat100);
                check(rat0 < 1.15 && rat100 > 3.0, buf);
            }

            // 5e. Leslie is unaffected by Expression
            {
                Plug l0(sr), l100(sr);
                for (AEffect* f : {l0.fx, l100.fx}) {
                    P(f, kChorusMix, 0); P(f, kEchoMix, 0); P(f, kTremRate, 0);
                    P(f, kLeslie, 100); P(f, kVibRate, 6.0f); P(f, kVibDepth, 80);
                }
                P(l0.fx, kExpression, 0);
                P(l100.fx, kExpression, 100);
                { std::vector<float> sL, sR; render(l0.fx, (int)(0.25 * sr), {}, sL, sR); render(l100.fx, (int)(0.25 * sr), {}, sL, sR); }
                std::vector<float> aL, aR, bL, bR;
                std::vector<Ev> ev = {{0, 0x90, 60, 100}};
                render(l0.fx,   (int)(0.6 * sr), ev, aL, aR);
                render(l100.fx, (int)(0.6 * sr), ev, bL, bR);
                double maxDiff = 0.0;
                for (size_t i = 0; i < aL.size(); ++i)
                    maxDiff = std::max(maxDiff, (double)std::max(std::fabs(aL[i] - bL[i]), std::fabs(aR[i] - bR[i])));
                std::snprintf(buf, sizeof buf, "Leslie unaffected by Expression: rms=%.4f maxDiff(Expr0 vs Expr100)=%.6f",
                              rms(aL, (int)(0.1 * sr), (int)(0.5 * sr)), maxDiff);
                check(rms(aL, (int)(0.1 * sr), (int)(0.5 * sr)) > 0.05 && maxDiff < 1e-5, buf);
            }

            // ---- v0.6 Expression also scales the oscillator vibrato depth (Leslie unchanged) ----
            {
                auto swing = [&](float expr, float les) {
                    Plug p(sr); pureTone(p.fx);
                    P(p.fx, kVibRate, 6.0f); P(p.fx, kVibDepth, 100.0f); P(p.fx, kLeslie, les); P(p.fx, kExpression, expr);
                    { std::vector<float> sL, sR; render(p.fx, (int)(0.25 * sr), {}, sL, sR); }
                    auto m = noteRender(p, 62, 2.0); // D4
                    double mn = 1e9, mx = 0;
                    int win = (int)(0.04 * sr);
                    for (int a = (int)(0.5 * sr); a + win < (int)(1.8 * sr); a += (int)(0.015 * sr))
                    {
                        double f = estimateF0(m, a, win, sr, 200, 450);
                        if (f < mn) mn = f;
                        if (f > mx) mx = f;
                    }
                    return cents(mx, mn);
                };
                double v0 = swing(0.0f, 0.0f), v50 = swing(50.0f, 0.0f), v100 = swing(100.0f, 0.0f);
                std::snprintf(buf, sizeof buf, "v0.6 Vibrato depth gated by Expression (Leslie off, Vib 6 Hz / 100 c): Expr 0 swing %.1f c, Expr 50 swing %.1f c, Expr 100 swing %.1f c", v0, v50, v100);
                check(v0 < 8.0 && v100 > 120.0 && v50 > 0.3 * v100 && v50 < 0.75 * v100, buf);

                // Leslie on: oscillator vibrato is off and the Leslie depth comes from p_.vibDepth, so Expression must not change it
                auto lesRender = [&](float expr, std::vector<float>& L, std::vector<float>& R) {
                    Plug p(sr); pureTone(p.fx);
                    P(p.fx, kStereoSpread, 60); P(p.fx, kVibRate, 6.0f); P(p.fx, kVibDepth, 100.0f); P(p.fx, kLeslie, 100); P(p.fx, kExpression, expr);
                    std::vector<float> sL, sR; render(p.fx, (int)(0.25 * sr), {}, sL, sR);
                    render(p.fx, (int)(2.5 * sr), {{0, 0x90, 62, 100}}, L, R);
                };
                std::vector<float> aL, aR, bL, bR;
                lesRender(0.0f, aL, aR); lesRender(100.0f, bL, bR);
                double maxDiff = 0.0;
                for (size_t i = 0; i < aL.size(); ++i)
                    maxDiff = std::max(maxDiff, (double)std::max(std::fabs(aL[i] - bL[i]), std::fabs(aR[i] - bR[i])));
                double l0 = swing(0.0f, 100.0f), l100 = swing(100.0f, 100.0f);
                std::snprintf(buf, sizeof buf, "v0.6 Leslie on, depth unaffected by Expression (Chorus/Echo/Tremolo off): maxDiff(Expr0 vs Expr100)=%.6f, pitch swing Expr0 %.1f c / Expr100 %.1f c", maxDiff, l0, l100);
                check(maxDiff < 1e-5 && std::fabs(l0 - l100) < 0.5 && rms(aL, (int)(1.0 * sr), (int)(2.4 * sr)) > 0.02, buf);
            }

            // 5f. Master Level whole-number 0-11 display steps, empty unit, and smooth audio underneath
            {
                Plug m(sr);
                char unit[32] = {};
                m.fx->dispatcher(m.fx, effGetParamLabel, kMaster, 0, unit, 0.0f);
                struct Case { float v; const char* exp; };
                const Case cases[] = {
                    {0.0f, "0"}, {9.0f, "0"}, {100.0f / 11.0f, "1"}, {18.0f, "1"}, {200.0f / 11.0f, "2"},
                    {50.0f, "5"}, {75.0f, "8"}, {99.0f, "10"}, {100.0f, "11"}
                };
                bool okDisp = (unit[0] == '\0');
                std::string bad;
                for (const auto& c : cases) {
                    P(m.fx, kMaster, c.v);
                    std::string got = disp(m.fx, kMaster);
                    if (got != c.exp) { okDisp = false; bad += " [" + std::to_string(c.v) + "->" + got + "!=" + c.exp + "]"; }
                }
                // Two values inside step "8" (74 and 78) must still produce smoothly different audio levels
                Plug m1(sr), m2(sr);
                P(m1.fx, kChorusMix, 0); P(m1.fx, kEchoMix, 0); P(m1.fx, kMaster, 74.0f);
                P(m2.fx, kChorusMix, 0); P(m2.fx, kEchoMix, 0); P(m2.fx, kMaster, 78.0f);
                std::vector<float> L1, R1, L2, R2;
                render(m1.fx, (int)(0.3 * sr), {{0, 0x90, 60, 100}}, L1, R1);
                render(m2.fx, (int)(0.3 * sr), {{0, 0x90, 60, 100}}, L2, R2);
                double r74 = rms(L1, (int)(0.05 * sr), (int)(0.25 * sr));
                double r78 = rms(L2, (int)(0.05 * sr), (int)(0.25 * sr));
                bool okSmooth = disp(m1.fx, kMaster) == "8" && disp(m2.fx, kMaster) == "8" && r78 > r74 * 1.03;
                std::snprintf(buf, sizeof buf, "Master Level 0-11 display (unit='%s', steps=%s%s) + smooth audio (74->%.4f vs 78->%.4f, both '8')",
                              unit, okDisp ? "ok" : "FAIL", bad.c_str(), r74, r78);
                check(okDisp && okSmooth, buf);
            }
        }
    }

    // ---- v0.7 Vib Rate / Trem Rate: identical logarithmic curve 0.1..30 Hz, bottom = Off ----
    std::printf("\n== v0.7 Vib Rate / Trem Rate logarithmic 0.1..30 Hz ==\n");
    {
        auto hzFromDisp = [](const std::string& d) { return d == "Off" ? 0.0 : std::atof(d.c_str()); };
        Plug p(sr);
        AEffect* fx = p.fx;
        // defaults are Off
        bool defOff = disp(fx, kVibRate) == "Off" && disp(fx, kTremRate) == "Off"
                   && fx->getParameter(fx, kVibRate) == 0.0f && fx->getParameter(fx, kTremRate) == 0.0f;
        std::snprintf(buf, sizeof buf, "v0.7 defaults: Vib Rate '%s' (norm %.4f), Trem Rate '%s' (norm %.4f)",
                      disp(fx, kVibRate).c_str(), fx->getParameter(fx, kVibRate), disp(fx, kTremRate).c_str(), fx->getParameter(fx, kTremRate));
        check(defOff, buf);

        // same normalized position -> same displayed Hz for both; bottom Off; top 30; midpoint logarithmic
        bool same = true, bottomOff = false, top30 = false, midLog = false, fmt = true;
        std::string row;
        for (int k = 0; k <= 20; ++k)
        {
            float n = k / 20.0f;
            fx->setParameter(fx, kVibRate, n); fx->setParameter(fx, kTremRate, n);
            std::string a = disp(fx, kVibRate), b = disp(fx, kTremRate);
            if (a != b) same = false;
            if (k == 0) bottomOff = a == "Off" && b == "Off";
            if (k == 20) top30 = std::fabs(hzFromDisp(a) - 30.0) < 0.05 && std::fabs(hzFromDisp(b) - 30.0) < 0.05;
            if (k == 10)
            {
                double expect = 0.1 * std::pow(300.0, 0.5);   // geometric mean = 1.732 Hz
                midLog = std::fabs(hzFromDisp(a) - expect) < 0.051 && std::fabs(hzFromDisp(b) - expect) < 0.051;   // display rounds to 1.7
            }
            if (k == 1 || k == 2) { /* below 1 Hz: two decimals */ }
        }
        // a hair above the bottom (float error) still reads Off; one knob step up (1/126) is on
        fx->setParameter(fx, kVibRate, 1e-5f); fx->setParameter(fx, kTremRate, 1e-5f);
        bool hairOff = disp(fx, kVibRate) == "Off" && disp(fx, kTremRate) == "Off";
        fx->setParameter(fx, kVibRate, 1.0f / 126.0f); fx->setParameter(fx, kTremRate, 1.0f / 126.0f);
        std::string stepV = disp(fx, kVibRate), stepT = disp(fx, kTremRate);
        bool stepOn = stepV != "Off" && stepV == stepT && stepV.size() == 4 && stepV[1] == '.';   // "0.10"
        std::snprintf(buf, sizeof buf, "v0.7 curve: identical displays at 21 positions %s, bottom Off %s, top 30 Hz %s, midpoint (norm 0.5) logarithmic %s, hair above bottom Off %s, one step up '%s'/'%s' (two decimals) %s",
                      same ? "yes" : "NO", bottomOff ? "yes" : "NO", top30 ? "yes" : "NO", midLog ? "yes" : "NO", hairOff ? "yes" : "NO",
                      stepV.c_str(), stepT.c_str(), stepOn ? "yes" : "NO");
        check(same && bottomOff && top30 && midLog && hairOff && stepOn, buf);

        // positions of 1, 5, 12, 30 Hz and display format above 1 Hz
        std::string pos;
        bool fmtOk = true;
        for (double f : {0.5, 1.0, 5.0, 12.0, 30.0})
        {
            P(fx, kVibRate, (float)f);
            std::string d = disp(fx, kVibRate);
            char t[96]; std::snprintf(t, sizeof t, " %.2f Hz -> norm %.3f '%s';", f, fx->getParameter(fx, kVibRate), d.c_str());
            pos += t;
            if (f < 1.0) fmtOk = fmtOk && d.size() == 4 && d[1] == '.';
            else fmtOk = fmtOk && d.find('.') != std::string::npos && d.size() - d.find('.') == 2;
        }
        std::snprintf(buf, sizeof buf, "v0.7 positions/display:%s format %s", pos.c_str(), fmtOk ? "ok" : "FAIL");
        check(fmtOk, buf);

        // DSP: bottom is Off for vibrato (no pitch swing) and tremolo (no AM); just above bottom is on
        auto vibSwing = [&](float norm) {
            Plug q(sr); pureTone(q.fx); P(q.fx, kVibDepth, 100);
            q.fx->setParameter(q.fx, kVibRate, norm);
            auto m = noteRender(q, 62, 2.0);
            double mn = 1e9, mx = 0; int win = (int)(0.012 * sr);
            for (int a = (int)(0.5 * sr); a + win < (int)(1.8 * sr); a += (int)(0.004 * sr))
            { double f = estimateF0(m, a, win, sr, 200, 450); mn = std::min(mn, f); mx = std::max(mx, f); }
            return cents(mx, mn);
        };
        double swBottom = vibSwing(0.0f), swHair = vibSwing(1e-5f), swTop = vibSwing(1.0f);
        std::snprintf(buf, sizeof buf, "v0.7 vibrato DSP: bottom swing %.2f c, hair above bottom %.2f c, top (30 Hz) swing %.1f c", swBottom, swHair, swTop);
        check(swBottom < 3.0 && swHair < 3.0 && swTop > 120.0, buf);

        auto tremRatio = [&](float norm) {
            Plug q(sr); pureTone(q.fx); P(q.fx, kTremDepth, 100); P(q.fx, kTremShape, 0);
            q.fx->setParameter(q.fx, kTremRate, norm);
            std::vector<float> L, R; render(q.fx, (int)(3.0 * sr), {{0, 0x90, 60, 100}}, L, R);
            double mn = 1e9, mx = 0; int win = (int)(0.004 * sr);
            for (int a = (int)(0.3 * sr); a + win < (int)(2.9 * sr); a += win) { double r = rms(L, a, a + win); mn = std::min(mn, r); mx = std::max(mx, r); }
            return mx / std::max(mn, 1e-9);
        };
        double trBottom = tremRatio(0.0f), trHair = tremRatio(1e-5f), trTop = tremRatio(1.0f);
        std::snprintf(buf, sizeof buf, "v0.7 tremolo DSP: bottom env ratio %.3f, hair above bottom %.3f, top (30 Hz) env ratio %.2f", trBottom, trHair, trTop);
        check(trBottom < 1.05 && trHair < 1.05 && trTop > 3.0, buf);

        // Reset FX returns both to Off, even from the top
        {
            Plug q(sr); std::vector<float> L, R;
            q.fx->setParameter(q.fx, kVibRate, 1.0f); q.fx->setParameter(q.fx, kTremRate, 1.0f);
            q.fx->setParameter(q.fx, kResetFx, 1.0f);
            render(q.fx, 128, {}, L, R);
            bool off = disp(q.fx, kVibRate) == "Off" && disp(q.fx, kTremRate) == "Off"
                    && q.fx->getParameter(q.fx, kVibRate) == 0.0f && q.fx->getParameter(q.fx, kTremRate) == 0.0f;
            std::snprintf(buf, sizeof buf, "v0.7 Reset FX: Vib Rate '%s', Trem Rate '%s'", disp(q.fx, kVibRate).c_str(), disp(q.fx, kTremRate).c_str());
            check(off, buf);
        }

        // Leslie fallback: Vib Rate Off -> fast horn speed 6.5 Hz, same as setting Vib Rate 6.5 Hz
        {
            auto lateRate = [&](bool off, std::vector<float>& L) {
                Plug q(sr);
                P(q.fx, kChorusMix, 0); P(q.fx, kEchoMix, 0); P(q.fx, kTremRate, 0); P(q.fx, kStereoSpread, 0);
                P(q.fx, kH1, 0); P(q.fx, kH2, 0); P(q.fx, kH3, 0); P(q.fx, kH4, 0); P(q.fx, kH5, 100);
                P(q.fx, kSubWave, 0); P(q.fx, kToneLayer, 0); P(q.fx, kCutoff, 16000); P(q.fx, kSustain, 100); P(q.fx, kDecay, 4000);
                if (off) q.fx->setParameter(q.fx, kVibRate, 0.0f); else P(q.fx, kVibRate, 6.5f);
                P(q.fx, kVibDepth, 100.0f); P(q.fx, kLeslie, 100.0f);
                std::vector<float> R; render(q.fx, (int)(3.8 * sr), {{0, 0x90, 69, 100}}, L, R);
                int hop = (int)(0.004 * sr), win = (int)(0.010 * sr);
                std::vector<double> env;
                for (int i = (int)(2.6 * sr); i + win < (int)(3.7 * sr); i += hop) env.push_back(rms(L, i, i + win));
                double mean = 0; for (double v : env) mean += v; mean /= env.size();
                for (double& v : env) v -= mean;
                double er = (double)sr / hop, best = 0, bestF = 0;
                for (double f = 0.3; f <= 30.0; f += 0.05)
                {
                    double re = 0, im = 0;
                    for (size_t k = 0; k < env.size(); ++k) { double w = 2 * M_PI * f * k / er; re += env[k] * std::cos(w); im += env[k] * std::sin(w); }
                    double m = re * re + im * im;
                    if (m > best) { best = m; bestF = f; }
                }
                return bestF;
            };
            std::vector<float> a, b;
            double rOff = lateRate(true, a), r65 = lateRate(false, b);
            std::snprintf(buf, sizeof buf, "v0.7 Leslie fallback: Vib Rate Off -> %.2f Hz, Vib Rate 6.5 Hz -> %.2f Hz", rOff, r65);
            check(std::fabs(rOff - r65) < 0.15 && rOff > 5.0, buf);   // Off must give the same Leslie speed as Vib Rate 6.5 Hz
        }

        // State: v0.6 saved plain Hz values are restored unchanged (plain wins when the stored normalized no longer matches)
        {
            Plug src(sr);
            P(src.fx, kVibRate, 5.0f); P(src.fx, kTremRate, 5.0f);
            void* chunk = nullptr;
            VstIntPtr len = src.fx->dispatcher(src.fx, effGetChunk, 0, 0, &chunk, 0.0f);
            std::vector<uint8_t> data((uint8_t*)chunk, (uint8_t*)chunk + len);
            // rewrite the chunk as v0.6 would have stored it: plain 5 Hz, normalized 5/12 (Vib) and 5/14 (Trem)
            auto fix = [&](const char* id, float oldNorm) {
                for (size_t i = 0; i + 1 < data.size(); ++i)
                {
                    size_t L = std::strlen(id);
                    if (data[i] == L && i + 1 + L + 8 <= data.size() && std::memcmp(&data[i + 1], id, L) == 0)
                    {
                        size_t np = i + 1 + L + 4;
                        uint32_t bits; std::memcpy(&bits, &oldNorm, 4);
                        for (int b = 0; b < 4; ++b) data[np + b] = (uint8_t)(bits >> (8 * b));
                        return true;
                    }
                }
                return false;
            };
            bool found = fix("vrate", 5.0f / 12.0f) && fix("trate", 5.0f / 14.0f);
            Plug dst(sr);
            VstIntPtr ok = dst.fx->dispatcher(dst.fx, effSetChunk, 0, (VstIntPtr)data.size(), data.data(), 0.0f);
            std::string dv = disp(dst.fx, kVibRate), dt = disp(dst.fx, kTremRate);
            std::snprintf(buf, sizeof buf, "v0.7 loads v0.6 state (5 Hz saved): Vib Rate '%s' (norm %.3f), Trem Rate '%s' (norm %.3f), found=%d ok=%d",
                          dv.c_str(), dst.fx->getParameter(dst.fx, kVibRate), dt.c_str(), dst.fx->getParameter(dst.fx, kTremRate), (int)found, (int)ok);
            check(found && dv == "5.0" && dt == "5.0", buf);
        }
    }

    // ---- v0.8: built-in factory programs ----
    {
        const char* names[20] = {
            "Temper Init", "Pure Equal", "Just Strings", "Meantone Harpsichord",
            "Neutral Pipe", "Pythagorean Reed", "Chime Bells", "Gospel Leslie",
            "Leslie Fast", "Sync Wobble", "Beat Drift", "Mono Glide Lead",
            "Sub Bass", "Wide Pad", "Echo Pluck", "Expression Swell",
            "Cut Me Babe", "Fast Eddie", "The Breath", "Cluckey Click"
        };
        struct Key { int idx; float value; };
        const std::vector<std::vector<Key>> keys = {
            {{kRefPitch,1},{kTemperament,1},{kRootKey,0},{kMaster,75}},
            {{kTemperament,0},{kRefPitch,1},{kMaster,75}},
            {{kTemperament,3},{kAttack,650},{kChorusMix,65}},
            {{kTemperament,2},{kToneLayer,1},{kCutoff,10000},{kSustain,0}},
            {{kTemperament,4},{kToneLayer,4},{kToneMix,90}},
            {{kTemperament,1},{kToneLayer,3},{kVibRate,5.2f},{kVibDepth,18}},
            {{kToneLayer,2},{kRelease,3200},{kEchoMix,35}},
            {{kSubWave,5},{kLeslie,8},{kVibRate,6.5f},{kVibDepth,55}},
            {{kSubWave,5},{kLeslie,95},{kVibRate,6.5f},{kVibDepth,55}},
            {{kVibRate,5},{kTremRate,5},{kVibDepth,45},{kTremDepth,50}},
            {{kVibRate,.5f},{kTremRate,.55f},{kVibDepth,35},{kTremDepth,45}},
            {{kPolyMono,1},{kGlide,180},{kBendRange,12}},
            {{kPolyMono,1},{kSubLevel,100},{kCutoff,450},{kTranspose,0}},
            {{kStereoSpread,100},{kChorusMix,85},{kRelease,3500}},
            {{kToneLayer,1},{kEchoTime,375},{kEchoMix,40},{kEchoFdbk,50}},
            {{kExpression,0},{kChorusMix,70},{kEchoMix,60},{kTremDepth,60},{kVibDepth,65}},
            {{kRefPitch,0},{kTemperament,0},{kMaster,36}},
            {{kRefPitch,1},{kTemperament,1},{kMaster,60}},
            {{kTemperament,0},{kToneLayer,4},{kExpression,90}},
            {{kRefPitch,0},{kTemperament,1},{kPolyMono,1},{kGlide,110},{kMaster,75}}
        };
        auto save = [](AEffect* fx) {
            void* ptr = nullptr;
            VstIntPtr n = fx->dispatcher(fx, effGetChunk, 0, 0, &ptr, 0.0f);
            return std::vector<uint8_t>((uint8_t*)ptr, (uint8_t*)ptr + n);
        };
        auto plain = [](const std::vector<uint8_t>& d) {
            std::vector<float> v;
            if (d.size() < 12 || std::memcmp(d.data(), "MPCP", 4) != 0) return v;
            uint32_t n; std::memcpy(&n, d.data()+8, 4);
            size_t pos=12;
            for (uint32_t i=0;i<n;++i) {
                if (pos >= d.size()) break;
                pos += 1 + d[pos];
                if (pos+8 > d.size()) break;
                float f; std::memcpy(&f,d.data()+pos,4); v.push_back(f); pos += 8;
            }
            return v;
        };
        auto snapshot = [](AEffect* fx) {
            std::vector<float> v;
            for (int i=0;i<kNumParams;++i) v.push_back(fx->getParameter(fx,i));
            return v;
        };
        Plug p(sr);
        const std::vector<float> defs=snapshot(p.fx);
        const std::vector<float> defPlain=plain(save(p.fx));
        check(p.fx->numPrograms==20 && p.fx->dispatcher(p.fx,effGetProgram,0,0,nullptr,0)==0,
              "v1.0 has 20 factory programs and starts on program 0");

        std::vector<std::vector<float>> all(20), stored(20);
        bool persistence=true;
        for (int k=0;k<20;++k) {
            // Move every setting away from defaults first, to expose leftover values.
            for (int i=0;i<kNumParams;++i)
                if (i<kResetTune || i>kResetFx) p.fx->setParameter(p.fx,i,(i%2)?0.9f:0.2f);
            p.fx->dispatcher(p.fx,effSetProgram,0,k,nullptr,0.0f);
            std::vector<float> L,R;
            render(p.fx,256,{},L,R);
            all[(size_t)k]=snapshot(p.fx);
            stored[(size_t)k]=plain(save(p.fx));

            char name[128]={}, indexed[128]={};
            p.fx->dispatcher(p.fx,effGetProgramName,0,0,name,0.0f);
            VstIntPtr ix=p.fx->dispatcher(p.fx,effGetProgramNameIndexed,k,0,indexed,0.0f);
            check(ix==1 && std::string(name)==names[k] && std::string(indexed)==names[k] &&
                  p.fx->dispatcher(p.fx,effGetProgram,0,0,nullptr,0)==k,
                  std::string("v0.8 program name: ")+name);

            bool valid=stored[(size_t)k].size()==44;
            for (int i=0;i<kNumParams && valid;++i) {
                float v=stored[(size_t)k][(size_t)i];
                const Range& r=ranges[i];
                float tol=0.002f*std::max(1.0f,std::fabs(r.mx));
                valid=valid && std::isfinite(v) && v>=r.mn-tol && v<=r.mx+tol &&
                      std::isfinite(all[(size_t)k][(size_t)i]) &&
                      all[(size_t)k][(size_t)i]>=0.0f && all[(size_t)k][(size_t)i]<=1.0f;
            }
            bool resets=true;
            for(int i=kResetTune;i<=kResetFx;++i) resets=resets && all[(size_t)k][(size_t)i]==0.0f;
            bool routing=stored[(size_t)k].size()==44;
            if (routing && k>=16) {
                const float expression[4]={100.0f,100.0f,90.0f,100.0f};
                routing=stored[(size_t)k][kLeslie]==0.0f && std::fabs(stored[(size_t)k][kExpression]-expression[k-16])<0.001f;
            } else routing=routing &&
                ((k==7 || k==8) ? stored[(size_t)k][kLeslie]>0.0f : stored[(size_t)k][kLeslie]==0.0f) &&
                std::fabs(stored[(size_t)k][kExpression]-(k==15?0.0f:100.0f))<0.001f;
            check(valid && resets && routing,std::string("v0.8 ranges, resets, Leslie and Expression: ")+names[k]);

            Plug fresh(sr);
            fresh.fx->dispatcher(fresh.fx,effSetProgram,0,k,nullptr,0.0f);
            bool keyOk=snapshot(fresh.fx)==all[(size_t)k];
            for(const Key& key:keys[(size_t)k]) {
                float v=stored[(size_t)k].at((size_t)key.idx);
                if(std::fabs(v-key.value)>0.001f*std::max(1.0f,std::fabs(key.value))) {
                    keyOk=false;
                    std::printf("  mismatch %s param %d: %.4f expected %.4f\n",names[k],key.idx,v,key.value);
                }
            }
            check(keyOk,std::string("v0.8 selecting program sets expected values without leftovers: ")+names[k]);

            Plug audio(sr);
            audio.fx->dispatcher(audio.fx,effSetProgram,0,k,nullptr,0.0f);
            std::vector<Ev> ev;
            for(int n:{48,60,64,67}) ev.push_back({4410,0x90,(uint8_t)n,100});
            for(int n:{48,60,64,67}) ev.push_back({92610,0x80,(uint8_t)n,0});
            render(audio.fx,132300,ev,L,R);
            double peak=0,sum=0; bool finite=true;
            for(size_t i=0;i<L.size();++i) {
                finite=finite && std::isfinite(L[i]) && std::isfinite(R[i]);
                peak=std::max(peak,(double)std::max(std::fabs(L[i]),std::fabs(R[i])));
                if(i>=4410 && i<92610) sum+=(double)L[i]*L[i]+(double)R[i]*R[i];
            }
            double level=std::sqrt(sum/(2.0*88200));
            std::snprintf(buf,sizeof buf,"v0.8 audio %-22s RMS %.2f dBFS, peak %.2f dBFS",names[k],
                          20*std::log10(level+1e-12),20*std::log10(peak+1e-12));
            // The four imported presets keep Wesley's original Master Level, even if that reaches the limiter.
            check(finite && level>0.003 && (k>=16 ? peak<=1.0 : peak<0.85),buf);

            // Save a user edit, switch away, then restore the saved state.
            audio.fx->setParameter(audio.fx,kFineTune,0.73f);
            render(audio.fx,256,{},L,R);
            const auto edited=snapshot(audio.fx);
            const auto chunk=save(audio.fx);
            audio.fx->dispatcher(audio.fx,effSetProgram,0,(k+1)%16,nullptr,0.0f);
            render(audio.fx,256,{},L,R);
            audio.fx->dispatcher(audio.fx,effSetProgram,0,k,nullptr,0.0f); // host restores program number first
            audio.fx->dispatcher(audio.fx,effSetChunk,0,(VstIntPtr)chunk.size(),(void*)chunk.data(),0.0f);
            render(audio.fx,4410,{},L,R);
            persistence=persistence && snapshot(audio.fx)==edited;
        }
        check(all[0]==defs && stored[0]==defPlain,"v0.8 Temper Init equals all default parameters");
        bool equalDiff=true;
        for(int i=0;i<44;++i) if(i!=kTemperament && all[0][(size_t)i]!=all[1][(size_t)i]) equalDiff=false;
        check(equalDiff,"v0.8 Pure Equal differs from Temper Init only in temperament");
        bool leslieSame=true;
        for(int i=0;i<44;++i) if(i!=kLeslie && all[7][(size_t)i]!=all[8][(size_t)i]) leslieSame=false;
        check(leslieSame,"v0.8 Leslie Fast uses the same voice as Gospel Leslie");
        check(persistence,"v0.8 loading saved state restores user edits for every program");

        // Expression Swell: CC11 brings in the effects.
        {
            Plug dry(sr),wet(sr);
            dry.fx->dispatcher(dry.fx,effSetProgram,0,15,nullptr,0.0f);
            wet.fx->dispatcher(wet.fx,effSetProgram,0,15,nullptr,0.0f);
            std::vector<float> a,b,c,d;
            render(dry.fx,44100,{{4410,0x90,60,100}},a,b);
            render(wet.fx,44100,{{0,0xB0,11,127},{4410,0x90,60,100}},c,d);
            double diff=0;
            for(size_t i=0;i<a.size();++i) diff+=std::fabs(a[i]-c[i]);
            check(wet.fx->getParameter(wet.fx,kExpression)>.999f && dry.fx->getParameter(dry.fx,kExpression)==0.0f &&
                  diff/a.size()>0.005,"v0.8 Expression Swell responds to CC11");
        }
        char ignored[]="User preset";
        p.fx->dispatcher(p.fx,effSetProgramName,0,0,ignored,0.0f);
        char name[128]={};
        p.fx->dispatcher(p.fx,effGetProgramName,0,0,name,0.0f);
        check(std::string(name)==names[19],"v0.8 renaming is ignored; built-in program name remains");
    }

    // ---- v1.0: programs 17-20 imported from Wesley's MPC presets ----
    {
        // Original SDK state chunks decoded from the four .xpl files.
        const char* original[4] = {
            "4d504350020000002c00000008726566706974636800000000000000000466696e65000000000000003f0674656d706572000000000000000004726f6f74000000000000000005626c656e640000c8420000803f097472616e73706f7365000040410000003f057672617465cdcccc3d00000000067664657074680000444248e1fa3e0268310000ae4252b85e3f026832000096420000403f026833000034426666e63e02683400008a42d7a3303f02683500009a42b81e453f07737562776176650000a0400000803f066375746f66669a1f864448e1fa3e047265736fffff69426666263f0361746b8ab0fd3fec51b83d03646563b2aef7423d0ad73e037375730000a042cdcc4c3f0372656c588683410ad7a33d066164646c766c00008c423333333f067375626c766c00000c423333b33e04746f6e650000803f0000803e07746f6e656d697800001c4214aec73e0466656e76000000420ad7a33e046b74726b000048420000003f06737072656164000082426666263f066d617374657200001042ec51b83e057472617465cdcccc3d0000000006746465707468000048420000003f067473686170650000803f0000003f0663686f7275730000000000000000056574696d658ca6d0420ad7a33e03656662cdccd24152b89e3e04656d6978000040428fc2f53e04706f6c79000000000000000005676c69646500000000000000000462656e6400000040abaa2a3e0a72657365745f74756e6500000000000000000b72657365745f73796e746800000000000000000972657365745f6d697800000000000000000872657365745f66780000000000000000066c65736c6965000000000000000004657870720000c8420000803f03000000545333",
            "4d504350020000002c0000000872656670697463680000803f0000003f0466696e65000000000000003f0674656d7065720000803f0000803e04726f6f74000000000000000005626c656e640000c8420000803f097472616e73706f7365000040410000003f05767261746531d31e3f0ad7a33e0676646570746800000000000000000268310000b041ae47613e0268320000aa429a99593f026833000048420000003f02683400009e42713d4a3f0268350000444248e1fa3e0773756277617665000040409a99193f066375746f66660e2d13466666663f047265736f999937425c8f023f0361746b49d1b7401f856b3e03646563ace232420000803e037375730000a44285eb513f0372656c0000204100000000066164646c766c0000be423333733f067375626c766c0000c8410000803e04746f6e65000040400000403f07746f6e656d697800009042ec51383f0466656e760100f0419a99993e046b74726b00008a42d7a3303f0673707265616400002042cdcccc3e066d61737465720000a042cdcc4c3f05747261746531d31e3f0ad7a33e06746465707468000048420000003f0674736861706500000000000000000663686f7275730000a041cdcc4c3e056574696d65ffff8b439d49263f036566620000f041b5b4b43e04656d6978010070419a99193e04706f6c79000000000000000005676c69646500000000000000000462656e6400000040abaa2a3e0a72657365745f74756e6500000000000000000b72657365745f73796e746800000000000000000972657365745f6d697800000000000000000872657365745f66780000000000000000066c65736c6965000000000000000004657870720000c8420000803f03000000545333",
            "4d504350020000002c0000000872656670697463680000803f0000003f0466696e65000000000000003f0674656d706572000000000000000004726f6f74000000000000000005626c656e640000c8420000803f097472616e73706f7365000040410000003f057672617465cdcccc3d000000000676646570746800000000000000000268310000d041b81e853e0268320000a642e17a543f0268330000d041b81e853e02683400008a42d7a3303f026835000086421f852b3f077375627761766500008040cdcc4c3f066375746f6666d9ebcc4485eb113f047265736fcdcc88425c8f423f0361746b01006144291b653f03646563635954435c8f023f0373757300009442a4703d3f0372656cfebf5a45b14e713f066164646c766c0000c8420000803f067375626c766c000048420000003f04746f6e65000080400000803f07746f6e656d69780000c8410000803e0466656e76010070419a99193e046b74726b0000a042cdcc4c3f067370726561640000c8420000803f066d6173746572ffff534214ae073f057472617465cdcccc3d0000000006746465707468000048420000003f0674736861706500000000000000000663686f727573000028423d0ad73e056574696d65ffffef43f258543f036566620000f041b5b4b43e04656d6978000040418fc2f53d04706f6c79000000000000000005676c69646500000000000000000462656e6400000040abaa2a3e0a72657365745f74756e6500000000000000000b72657365745f73796e746800000000000000000972657365745f6d697800000000000000000872657365745f66780000000000000000066c65736c6965000000000000000004657870720000b4426666663f03000000545333",
            "4d504350020000002c00000008726566706974636800000000000000000466696e65000000000000003f0674656d7065720000803f0000803e04726f6f74000000000000000005626c656e640000c8420000803f097472616e73706f7365000040410000003f057672617465cdcccc3d00000000067664657074680000a041cdcc4c3e02683100005041b81e053e0268320000d041b81e853e02683300009e42713d4a3f0268340000be423333733f0268350000ba427b146e3f0773756277617665000040409a99193f066375746f666690d3e543c3f5a83e047265736f33333b42b81e053f0361746b79a087405c8f423e03646563ad88dd417b142e3e037375730000b041ae47613e0372656cf9253d420000803e066164646c766c0000b4426666663f067375626c766c000098415c8f423e04746f6e65000000000000000007746f6e656d697800006842e17a143f0466656e76000048420000003f046b74726b0000a042cdcc4c3f0673707265616400002042cdcccc3e066d6173746572000096420000403f057472617465cdcccc3d0000000006746465707468000048420000003f0674736861706500000000000000000663686f7275730000000000000000056574696d6594da3942cdcc4c3d03656662999959400ad7233d04656d69780000e040295c8f3d04706f6c790000803f0000803f05676c6964650000dc42ae47e13d0462656e6400000040abaa2a3e0a72657365745f74756e6500000000000000000b72657365745f73796e746800000000000000000972657365745f6d697800000000000000000872657365745f66780000000000000000066c65736c6965000000000000000004657870720000c8420000803f03000000545333"
        };
        const char* imported[4]={"Cut Me Babe","Fast Eddie","The Breath","Cluckey Click"};
        auto state=[](AEffect* fx) {
            void* ptr=nullptr;
            VstIntPtr n=fx->dispatcher(fx,effGetChunk,0,0,&ptr,0.0f);
            std::vector<float> values;
            const uint8_t* d=(const uint8_t*)ptr;
            uint32_t count; std::memcpy(&count,d+8,4);
            size_t pos=12;
            for(uint32_t i=0;i<count;++i) {
                pos+=1+d[pos];
                float v; std::memcpy(&v,d+pos,4); values.push_back(v); pos+=8;
            }
            (void)n;
            return values;
        };
        for(int j=0;j<4;++j) {
            std::vector<uint8_t> data;
            for(const char* c=original[j];c[0] && c[1];c+=2) {
                char pair[3]={c[0],c[1],0};
                data.push_back((uint8_t)std::strtol(pair,nullptr,16));
            }
            Plug expected(sr), selected(sr);
            VstIntPtr ok=expected.fx->dispatcher(expected.fx,effSetChunk,0,(VstIntPtr)data.size(),data.data(),0.0f);
            selected.fx->dispatcher(selected.fx,effSetProgram,0,2,nullptr,0.0f);
            std::vector<float> L,R;
            render(expected.fx,256,{},L,R);
            render(selected.fx,256,{},L,R);
            selected.fx->dispatcher(selected.fx,effSetProgram,0,16+j,nullptr,0.0f);
            render(selected.fx,256,{},L,R);
            const auto e=state(expected.fx), v=state(selected.fx);
            bool same=e.size()==44 && v.size()==44;
            for(int i=0;i<44 && same;++i) {
                bool reset=i>=kResetTune && i<=kResetFx;
                if(j==1 && i==kMaster) expected.fx->setParameter(expected.fx,kMaster,0.6f); // requested revision: Fast Eddie Master Level 80 -> 60
                float want=reset?0.0f:(j==1 && i==kMaster ? state(expected.fx)[(size_t)i] : e[(size_t)i]);
                const float en=expected.fx->getParameter(expected.fx,i);
                const float sn=selected.fx->getParameter(selected.fx,i);
                bool normSame=en==sn;
                // No plain input converts to Cluckey Click's saved Echo Time knob position.
                // The actual echo time is exact; its knob position is the nearest value above the saved one.
                if(j==3 && i==kEchoTime && en==0.05f && sn>en && sn-en<0.00000002f) normSame=true;
                if(v[(size_t)i]!=want || (!reset && !normSame)) {
                    same=false;
                    std::printf("  %s param %d: selected %.9g (norm %.9g), saved %.9g (norm %.9g)\n",
                        imported[j],i,v[(size_t)i],selected.fx->getParameter(selected.fx,i),want,expected.fx->getParameter(expected.fx,i));
                }
            }
            check(ok && same,std::string("v1.0 exact imported values and resets off: ")+imported[j]);

            std::vector<Ev> ev={{4410,0x90,60,100},{4410,0x90,64,100},{4410,0x90,67,100},
                                {48510,0x80,60,0},{48510,0x80,64,0},{48510,0x80,67,0}};
            Plug audio(sr);
            audio.fx->dispatcher(audio.fx,effSetProgram,0,16+j,nullptr,0.0f);
            render(audio.fx,66150,ev,L,R);
            bool finite=true; double energy=0;
            for(size_t i=0;i<L.size();++i) {
                finite=finite && std::isfinite(L[i]) && std::isfinite(R[i]);
                energy+=(double)L[i]*L[i]+(double)R[i]*R[i];
            }
            check(finite && energy>0.01,std::string("v1.0 imported preset produces finite sound: ")+imported[j]);
        }
    }

    // ---- demo WAV ----
    {
        Plug p(sr);
        std::vector<Ev> ev;
        auto chord = [&](double t, std::vector<int> ns, double dur) {
            for (int n : ns) { ev.push_back({(int)(t * sr), 0x90, (uint8_t)n, 100}); ev.push_back({(int)((t + dur) * sr), 0x80, (uint8_t)n, 0}); }
        };
        // Just C, then Pythagorean, Meantone, Neutral, each a I - IV - V - I cadence in C
        for (int k = 0; k < 4; ++k)
        {
            double t0 = k * 6.0;
            int tp = (k == 0) ? 3 : (k == 1) ? 1 : (k == 2) ? 2 : 4;
            ev.push_back({(int)(t0 * sr), 0xF0, 0, 0}); // placeholder ignored
            chord(t0 + 0.05, {48, 60, 64, 67}, 1.4);
            chord(t0 + 1.55, {53, 60, 65, 69}, 1.4);
            chord(t0 + 3.05, {55, 59, 62, 67}, 1.4);
            chord(t0 + 4.55, {48, 60, 64, 67}, 1.35);
            (void)tp;
        }
        // remove placeholders
        std::vector<Ev> clean; for (auto& e : ev) if (e.b0 != 0xF0) clean.push_back(e);
        // parameter changes via... setParameter between renders: do segmented render
        std::vector<float> L, R, allL, allR;
        int total = (int)(24.0 * sr);
        L.assign((size_t)total, 0); R.assign((size_t)total, 0);
        int segStart = 0;
        const int tps[4] = {3, 1, 2, 4};
        for (int k = 0; k <= 4; ++k)
        {
            int segEnd = k == 4 ? total : (int)(k * 6.0 * sr);
            // render [segStart, segEnd)
            const int BS = 128; size_t e = 0;
            std::vector<Ev> seg;
            for (auto& x : clean) if (x.frame >= segStart && x.frame < segEnd) seg.push_back({x.frame - segStart, x.b0, x.b1, x.b2});
            int len = segEnd - segStart;
            for (int pos = 0; pos < len; pos += BS)
            {
                int n = std::min(BS, len - pos);
                while (e < seg.size() && seg[e].frame < pos + n) { midi(p.fx, seg[e].b0, seg[e].b1, seg[e].b2, std::max(0, seg[e].frame - pos)); ++e; }
                float* outs[2] = { L.data() + segStart + pos, R.data() + segStart + pos };
                p.fx->processReplacing(p.fx, nullptr, outs, n);
            }
            if (k < 4) P(p.fx, kTemperament, (float)tps[k]);
            segStart = segEnd;
        }
        writeWav(argv[2], L, R, 44100);
        std::printf("INFO  wrote demo %s (Just, Pythagorean, Meantone, Neutral: I-IV-V-I in C)\n", argv[2]);
    }

    std::printf("\nRESULT: %d passed, %d failed\n", passes, failures);
    return failures ? 1 : 0;
}
