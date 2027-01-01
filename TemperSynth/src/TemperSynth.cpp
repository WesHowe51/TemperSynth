// TemperSynth - "First Edition" variable temperament synthesizer for Akai MPC standalone
// By Wesley Howe. Built with the Akai MPC Plugin Builder SDK 1.2 (MIT).
//
// SPDX-License-Identifier: MIT
//
// Version: 1.0.0 (4-char ID: TpSy)
//
// Tuning engine (per note):
//   n'  = MIDI note + Transpose
//   The Root Key pitch class is anchored to 12-TET from the A4 reference (440 / 432 / 415 Hz + Fine Tune),
//   so changing Root Key never transposes the keyboard; it only re-centres the temperament's ratios.
//   d   = ((n' - root) mod 12 + 12) mod 12,   oct = floor((n' - root) / 12)
//   f   = fRoot * ratio(temperament, d) * 2^oct
//   Temper Blend interpolates in cents between 12-TET (0%) and the selected temperament (100%).
//   Pitch bend (Bend Range Off, 1..12 st, continuous) and vibrato (cents) multiply the frequency.
//
// Signal path (per voice, 8 voices poly or 1 voice mono with Glide):
//   Additive bank H1..H5 (1f..5f sines) * Add Level
//   + Subtractive oscillator (Off/Saw/Pulse/Tri/Bell/Organ) * Sub Level
//   + Tone Layer (Off/Pluck/Chime/Reed/Pipe), tuned to the temperament frequency, * Tone Mix
//   -> TPT SVF low-pass (Cutoff, Resonance, Keytrack, Filter Env) -> ADSR -> velocity
//   -> constant-power voice pan (Stereo Spread; never inverted, so the mono sum stays full)
// Post-sum stereo:
//   Expression (CC11, 0..100, 15 ms smoothed) scales the FX amounts: Chorus wet,
//   Echo send (input into the delay line so existing repeats trail off), and Tremolo depth,
//   and the oscillator vibrato depth. The dry synth note and Leslie are unaffected by Expression.
//   -> Chorus (two positive-polarity modulated taps, mono-safe; wet scaled by Expression)
//   -> Leslie rotary speaker (bypassed at Leslie = 0; unaffected by Expression)
//   -> Echo (send scaled by Expression) -> Tremolo (AM, depth scaled by Expression)
//   -> Master Level (post-FX, also driven by CC7 Volume) -> limiter
//   Leslie sits after Chorus and before Echo, so echo repeats carry the rotating-speaker motion.
//
// MIDI controllers : CC1 Mod Wheel -> Leslie, CC11 Expression -> Expression, CC7 Volume -> Master Level,
//   CC121 Reset All Controllers -> Leslie 0, Expression 100 (Master Level untouched). Each change is published
//   to the host from the background notifier thread (coalesced, ~20 ms cadence) so the on-screen knobs animate.

#include "mpc_plugin.h"
#include "dsp/adsr.h"
#include "dsp/smoother.h"
#include "dsp/svf.h"
#include "dsp/math.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace mpc::dsp;

namespace {

inline float flushDenorm(float x) { return std::fabs(x) < 1.0e-20f ? 0.0f : x; }

inline float polyBlep(float t, float dt)
{
    if (dt <= 0.0f) return 0.0f;
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}

// Simple fractional delay line (linear interpolation). Allocates only in prepare().
class DelayBuf
{
public:
    void prepare(int maxDelaySamples)
    {
        int size = 32;
        while (size < maxDelaySamples + 8) size <<= 1;
        buf_.assign((size_t)size, 0.0f);
        mask_ = size - 1;
        maxDelay_ = maxDelaySamples;
        w_ = 0;
    }
    void reset()
    {
        if (!buf_.empty()) std::memset(buf_.data(), 0, buf_.size() * sizeof(float));
        w_ = 0;
    }
    inline void write(float x) { buf_[(size_t)w_] = x; w_ = (w_ + 1) & mask_; }
    inline float read(float delaySamples) const
    {
        if (delaySamples < 1.0f) delaySamples = 1.0f;
        const float hi = (float)(maxDelay_ - 2);
        if (delaySamples > hi) delaySamples = hi;
        const float r = (float)w_ - delaySamples;
        const int i0 = (int)std::floor(r);
        const float fr = r - (float)i0;
        const float a = buf_[(size_t)(i0 & mask_)];
        const float b = buf_[(size_t)((i0 + 1) & mask_)];
        return a + fr * (b - a);
    }
    inline float readInt(int d) const { return buf_[(size_t)((w_ - d) & mask_)]; }
    int maxDelay() const { return maxDelay_; }

private:
    std::vector<float> buf_;
    int mask_ = 0, maxDelay_ = 0, w_ = 0;
};

// Temperament tables: ratios relative to the Root Key (degree 0).
enum { kEqual = 0, kPythagorean, kMeantone, kJust, kNeutral, kNumTempers };

inline double temperRatio(int temper, int d)
{
    d = ((d % 12) + 12) % 12;
    static const double pyth[12] = { 1.0, 256.0/243.0, 9.0/8.0, 32.0/27.0, 81.0/64.0, 4.0/3.0,
                                     729.0/512.0, 3.0/2.0, 128.0/81.0, 27.0/16.0, 16.0/9.0, 243.0/128.0 };
    static const double just[12] = { 1.0, 16.0/15.0, 9.0/8.0, 6.0/5.0, 5.0/4.0, 4.0/3.0,
                                     45.0/32.0, 3.0/2.0, 8.0/5.0, 5.0/3.0, 9.0/5.0, 15.0/8.0 };
    static const double neut[12] = { 1.0, 12.0/11.0, 9.0/8.0, 6.0/5.0, 27.0/22.0, 4.0/3.0,
                                     11.0/8.0, 3.0/2.0, 18.0/11.0, 27.0/16.0, 16.0/9.0, 11.0/6.0 };
    switch (temper)
    {
        case kPythagorean: return pyth[d];
        case kJust:        return just[d];
        case kNeutral:     return neut[d];
        case kMeantone:
        {
            const double f5 = std::pow(5.0, 0.25);
            switch (d)
            {
                case 0:  return 1.0;
                case 1:  return std::pow(f5, 7.0) / 16.0;
                case 2:  return f5 * f5 / 2.0;
                case 3:  return 4.0 / (f5 * f5 * f5);   // Eb: 3 fifths down + 2 octaves (310.3 cents)
                case 4:  return 1.25;
                case 5:  return 2.0 / f5;
                case 6:  return std::pow(f5, 6.0) / 8.0;
                case 7:  return f5;
                case 8:  return std::pow(f5, 8.0) / 16.0;
                case 9:  return f5 * f5 * f5 / 2.0;
                case 10: return 4.0 / (f5 * f5);
                default: return std::pow(f5, 5.0) / 4.0;
            }
        }
        default: return std::pow(2.0, d / 12.0);
    }
}

} // namespace

class TemperSynth : public mpc::Plugin
{
public:
    // Vib Rate and Trem Rate share one logarithmic curve, 0.1 Hz .. 30 Hz (SDK logParam).
// A log curve cannot include 0, so the very bottom of the travel (the 0.1 Hz minimum) is Off.
// One threshold is used by the display, the vibrato and tremolo on/off checks, and the Leslie fallback.
static constexpr float kRateMin = 0.1f;
static constexpr float kRateMax = 30.0f;
static constexpr float kRateOffBelow = 0.1005f;   // a hair above 0.1 Hz guards against float error; one knob step up is ~0.1046 Hz
static inline bool rateIsOff(float hz) { return hz < kRateOffBelow; }

enum Params
    {
        // Tab 1: TUNING
        kRefPitch, kFineTune, kTemperament, kRootKey,
        kTemperBlend, kTranspose, kVibRate, kVibDepth,
        // Tab 2: SYNTH
        kH1, kH2, kH3, kH4,
        kH5, kSubWave, kCutoff, kResonance,
        kAttack, kDecay, kSustain, kRelease,
        // Tab 3: MIX & TONES
        kAddLevel, kSubLevel, kToneLayer, kToneMix,
        kFilterEnv, kKeytrack, kStereoSpread, kMaster,
        // Tab 4: FX & MIDI
        kTremRate, kTremDepth, kTremShape, kChorusMix,
        kEchoTime, kEchoFdbk, kEchoMix, kPolyMono,
        kGlide, kBendRange,
        // Per-tab Reset controls (Off / Reset, momentary, not automatable)
        kResetTune, kResetSynth, kResetMix, kResetFx,
        kLeslie, kExpression,
        kNumParams
    };

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "TemperSynth";
        i.vendor = "Wes Howe";
        i.uniqueId = MPC_FOURCC('T', 'p', 'S', 'y');
        i.version = 1000;                // 1.0.0
        i.isInstrument = true;
        i.numInputs = 0;
        i.numOutputs = 2;
        i.tailSamples = 44100 * 8;       // 5 s release + echo tail
        return i;
    }

    TemperSynth() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        // Tab 1: TUNING
        addParam(choiceParam("refpitch", "Ref Pitch", {"440 Hz", "432 Hz", "415 Hz"}, 1));   // default 432 Hz
        addParam(floatParam ("fine",     "Fine Tune", -50.0f, 50.0f, 0.0f, "c", 0));
        addParam(choiceParam("temper",   "Temperament", {"Equal", "Pythagorean", "Meantone", "Just", "Neutral"}, 1));   // default Pythagorean
        addParam(choiceParam("root",     "Root Key", {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"}, 0));
        addParam(floatParam ("blend",    "Temper Blend", 0.0f, 100.0f, 100.0f, "%", 0));
        {
            std::vector<std::string> tr;
            for (int s = -12; s <= 12; ++s) tr.push_back(s > 0 ? "+" + std::to_string(s) : std::to_string(s));
            addParam(choiceParam("transpose", "Transpose", tr, 12));
        }
        addParam(logParam   ("vrate",  "Vib Rate",  kRateMin, kRateMax, kRateMin, "Hz", 1));   // log 0.1..30 Hz, bottom of travel = Off
        addParam(floatParam ("vdepth", "Vib Depth", 0.0f, 100.0f, 0.0f, "c",  0));

        // Tab 2: SYNTH
        addParam(floatParam ("h1", "H1 Fund",  0.0f, 100.0f, 80.0f, "%", 0));
        addParam(floatParam ("h2", "H2 Oct",   0.0f, 100.0f, 45.0f, "%", 0));
        addParam(floatParam ("h3", "H3 Fifth", 0.0f, 100.0f, 25.0f, "%", 0));
        addParam(floatParam ("h4", "H4 2Oct",  0.0f, 100.0f, 10.0f, "%", 0));
        addParam(floatParam ("h5", "H5 Third", 0.0f, 100.0f, 15.0f, "%", 0));
        addParam(choiceParam("subwave", "Sub Wave", {"Off", "Saw", "Pulse", "Tri", "Bell", "Organ"}, 3));
        addParam(logParam   ("cutoff", "Cutoff", 80.0f, 16000.0f, 4500.0f, "Hz", 0));
        addParam(floatParam ("reso",   "Resonance", 0.0f, 90.0f, 15.0f, "%", 0));
        addParam(logParam   ("atk", "Attack",  1.0f,  2000.0f,  15.0f, "ms", 0));
        addParam(logParam   ("dec", "Decay",  10.0f,  4000.0f, 500.0f, "ms", 0));
        addParam(floatParam ("sus", "Sustain", 0.0f,   100.0f,  70.0f, "%",  0));
        addParam(logParam   ("rel", "Release", 10.0f, 5000.0f, 350.0f, "ms", 0));

        // Tab 3: MIX & TONES
        addParam(floatParam ("addlvl", "Add Level",  0.0f, 100.0f, 75.0f, "%", 0));
        addParam(floatParam ("sublvl", "Sub Level",  0.0f, 100.0f, 35.0f, "%", 0));
        addParam(choiceParam("tone",   "Tone Layer", {"Off", "Pluck", "Chime", "Reed", "Pipe"}, 1));
        addParam(floatParam ("tonemix","Tone Mix",   0.0f, 100.0f, 20.0f, "%", 0));
        addParam(floatParam ("fenv",   "Filter Env", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(floatParam ("ktrk",   "Keytrack",   0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam ("spread", "Stereo Spread", 0.0f, 100.0f, 40.0f, "%", 0));
        addParam(floatParam ("master", "Master Level",  0.0f, 100.0f, 75.0f, "",  0));

        // Tab 4: FX & MIDI
        addParam(logParam   ("trate", "Trem Rate",  kRateMin, kRateMax, kRateMin, "Hz", 1));   // same log curve as Vib Rate
        addParam(floatParam ("tdepth","Trem Depth", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(choiceParam("tshape","Trem Shape", {"Sine", "Tri", "Repeat Perc"}, 0));
        addParam(floatParam ("chorus","Chorus Mix", 0.0f, 100.0f, 20.0f, "%", 0));
        addParam(logParam   ("etime", "Echo Time", 40.0f, 800.0f, 280.0f, "ms", 0));
        addParam(floatParam ("efb",   "Echo Fdbk",  0.0f, 85.0f, 30.0f, "%", 0));
        addParam(floatParam ("emix",  "Echo Mix",   0.0f, 100.0f, 15.0f, "%", 0));
        addParam(choiceParam("poly",  "Poly / Mono", {"Poly", "Mono"}, 0));
        addParam(floatParam ("glide", "Glide", 0.0f, 1000.0f, 0.0f, "ms", 0));
        addParam(choiceParam("bend",  "Bend Range", {"Off", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"}, 2));

        // per-tab Reset controls; boolean buttons (Off / On), shown as gray/red rounded rectangles,
        // lit for 150 ms after a press, then self-reset to Off.
        for (const char* nm : {"Reset Tune", "Reset Synth", "Reset Mix", "Reset FX"})
        {
            std::string id = nm;
            for (char& c : id) { c = (char)std::tolower((unsigned char)c); if (c == ' ') c = '_'; }
            mpc::Param p = mpc::boolParam(id.c_str(), nm, false);
            p.automatable = false;
            addParam(p);
        }

        // Appended after the Reset buttons so indices 0..41 are unchanged.
        addParam(floatParam ("leslie", "Leslie", 0.0f, 100.0f, 0.0f, "%", 0));        // 42, FX tab
        addParam(floatParam ("expr",   "Expression", 0.0f, 100.0f, 100.0f, "%", 0));  // 43, MIX tab

        if (numParams() != kNumParams)
            mpc::log("TemperSynth: parameter count mismatch (%d vs %d)", numParams(), (int)kNumParams);

        addFactoryPrograms();
    }

    // built-in factory programs (plain values in parameter order). Every program starts from the
    // complete set of parameter defaults and overrides only the named parameters, so each one carries all 44.
    void addFactoryPrograms()
    {
        std::vector<float> defaults((size_t)kNumParams, 0.0f);
        for (int i = 0; i < (int)kNumParams; ++i) defaults[(size_t)i] = param(i).def;

        struct Set { Params index; float value; };
        auto make = [&](const std::vector<float>& base, std::initializer_list<Set> changes) {
            std::vector<float> v = base;
            for (const Set& c : changes) v[(size_t)c.index] = c.value;
            for (int r = kResetTune; r <= kResetFx; ++r) v[(size_t)r] = 0.0f;
            return v;
        };
        auto add = [&](const char* name, const std::vector<float>& v) {
            addProgram(name, v);
        };

        // Temperament: 0 Equal, 1 Pythagorean, 2 Meantone, 3 Just, 4 Neutral.
        // Sub Wave: 0 Off, 1 Saw, 2 Pulse, 3 Tri, 4 Bell, 5 Organ.
        // Tone Layer: 0 Off, 1 Pluck, 2 Chime, 3 Reed, 4 Pipe. Poly / Mono: 0 Poly, 1 Mono.
        const std::vector<float> gospel = make(defaults, { {kMaster, 36},
            {kTemperament, 1}, {kVibRate, 6.5f}, {kVibDepth, 55},
            {kH1, 80}, {kH2, 65}, {kH3, 45}, {kH4, 35}, {kH5, 20},
            {kSubWave, 5}, {kCutoff, 6500}, {kResonance, 5},
            {kAttack, 5}, {kDecay, 400}, {kSustain, 100}, {kRelease, 120},
            {kAddLevel, 70}, {kSubLevel, 35}, {kToneLayer, 4}, {kToneMix, 25},
            {kFilterEnv, 0}, {kStereoSpread, 65},
            {kChorusMix, 0}, {kEchoMix, 0}, {kLeslie, 8} });

        add("Temper Init", make(defaults, {}));
        add("Pure Equal", make(defaults, { {kTemperament, 0} }));
        add("Just Strings", make(defaults, {
            {kTemperament, 3}, {kH1, 100}, {kH2, 80}, {kH3, 65}, {kH4, 45}, {kH5, 30},
            {kSubWave, 5}, {kCutoff, 2800}, {kResonance, 10},
            {kAttack, 650}, {kDecay, 1200}, {kSustain, 85}, {kRelease, 1400},
            {kAddLevel, 100}, {kSubLevel, 40}, {kToneLayer, 0}, {kToneMix, 0},
            {kFilterEnv, 15}, {kStereoSpread, 70},
            {kChorusMix, 65}, {kEchoTime, 360}, {kEchoFdbk, 25}, {kEchoMix, 12},
            {kMaster, 35} }));
        add("Meantone Harpsichord", make(defaults, {
            {kTemperament, 2}, {kH1, 100}, {kH2, 90}, {kH3, 70}, {kH4, 55}, {kH5, 40},
            {kSubWave, 5}, {kCutoff, 10000}, {kResonance, 10},
            {kAttack, 5}, {kDecay, 800}, {kSustain, 0}, {kRelease, 180},
            {kAddLevel, 70}, {kSubLevel, 50}, {kToneLayer, 1}, {kToneMix, 80},
            {kFilterEnv, 20}, {kStereoSpread, 45},
            {kChorusMix, 0}, {kEchoMix, 0}, {kMaster, 44} }));
        add("Neutral Pipe", make(defaults, {
            {kTemperament, 4}, {kH1, 70}, {kH2, 15}, {kH3, 5}, {kH4, 0}, {kH5, 0},
            {kSubWave, 3}, {kCutoff, 3200}, {kResonance, 5},
            {kAttack, 70}, {kDecay, 300}, {kSustain, 90}, {kRelease, 300},
            {kAddLevel, 20}, {kSubLevel, 0}, {kToneLayer, 4}, {kToneMix, 90},
            {kFilterEnv, 0}, {kStereoSpread, 30},
            {kChorusMix, 10}, {kEchoTime, 320}, {kEchoFdbk, 20}, {kEchoMix, 10},
            {kMaster, 56} }));
        add("Pythagorean Reed", make(defaults, {
            {kTemperament, 1}, {kVibRate, 5.2f}, {kVibDepth, 18},
            {kH1, 65}, {kH2, 30}, {kH3, 20}, {kH4, 5}, {kH5, 10},
            {kSubWave, 0}, {kCutoff, 4200}, {kResonance, 15},
            {kAttack, 30}, {kDecay, 350}, {kSustain, 80}, {kRelease, 220},
            {kAddLevel, 25}, {kSubLevel, 0}, {kToneLayer, 3}, {kToneMix, 90},
            {kFilterEnv, 10}, {kStereoSpread, 25},
            {kChorusMix, 10}, {kEchoTime, 300}, {kEchoFdbk, 25}, {kEchoMix, 12},
            {kMaster, 42} }));
        add("Chime Bells", make(defaults, {
            {kTemperament, 3}, {kH1, 80}, {kH2, 30}, {kH3, 0}, {kH4, 30}, {kH5, 0},
            {kSubWave, 4}, {kCutoff, 9000}, {kResonance, 5},
            {kAttack, 3}, {kDecay, 2500}, {kSustain, 30}, {kRelease, 3200},
            {kAddLevel, 60}, {kSubLevel, 40}, {kToneLayer, 2}, {kToneMix, 100},
            {kFilterEnv, 0}, {kStereoSpread, 60},
            {kChorusMix, 15}, {kEchoTime, 420}, {kEchoFdbk, 45}, {kEchoMix, 35},
            {kMaster, 73} }));
        add("Gospel Leslie", gospel);
        add("Leslie Fast", make(gospel, { {kLeslie, 95} }));
        add("Sync Wobble", make(defaults, {
            {kVibRate, 5.0f}, {kVibDepth, 45}, {kTremRate, 5.0f}, {kTremDepth, 50}, {kTremShape, 0},
            {kSubWave, 3}, {kChorusMix, 10}, {kEchoMix, 10}, {kSustain, 85}, {kMaster, 84} }));
        add("Beat Drift", make(defaults, {
            {kVibRate, 0.50f}, {kVibDepth, 35}, {kTremRate, 0.55f}, {kTremDepth, 45}, {kTremShape, 0},
            {kAttack, 120}, {kDecay, 800}, {kSustain, 90}, {kRelease, 1200},
            {kSubWave, 3}, {kToneLayer, 4}, {kToneMix, 30},
            {kChorusMix, 0}, {kEchoMix, 10}, {kMaster, 56} }));
        add("Mono Glide Lead", make(defaults, {
            {kH1, 90}, {kH2, 55}, {kH3, 35}, {kH4, 20}, {kH5, 15},
            {kSubWave, 2}, {kCutoff, 3800}, {kResonance, 30},
            {kAttack, 8}, {kDecay, 400}, {kSustain, 80}, {kRelease, 250},
            {kAddLevel, 80}, {kSubLevel, 55}, {kToneLayer, 0}, {kToneMix, 0},
            {kFilterEnv, 25}, {kStereoSpread, 20},
            {kChorusMix, 15}, {kEchoTime, 320}, {kEchoFdbk, 30}, {kEchoMix, 15},
            {kPolyMono, 1}, {kGlide, 180}, {kBendRange, 12}, {kMaster, 41} }));
        add("Sub Bass", make(defaults, {
            {kTranspose, 0 /* choice 0 = -12 semitones */}, {kH1, 100}, {kH2, 30}, {kH3, 0}, {kH4, 0}, {kH5, 0},
            {kSubWave, 3}, {kCutoff, 450}, {kResonance, 20},
            {kAttack, 5}, {kDecay, 450}, {kSustain, 75}, {kRelease, 120},
            {kAddLevel, 60}, {kSubLevel, 100}, {kToneLayer, 0}, {kToneMix, 0},
            {kFilterEnv, 15}, {kKeytrack, 30}, {kStereoSpread, 0},
            {kChorusMix, 0}, {kEchoMix, 0},
            {kPolyMono, 1}, {kGlide, 40}, {kBendRange, 2}, {kMaster, 58} }));
        add("Wide Pad", make(defaults, {
            {kTemperament, 0}, {kH1, 100}, {kH2, 75}, {kH3, 45}, {kH4, 35}, {kH5, 20},
            {kSubWave, 5}, {kCutoff, 2200}, {kResonance, 12},
            {kAttack, 900}, {kDecay, 1800}, {kSustain, 85}, {kRelease, 3500},
            {kAddLevel, 100}, {kSubLevel, 50}, {kToneLayer, 4}, {kToneMix, 25},
            {kFilterEnv, 15}, {kStereoSpread, 100},
            {kChorusMix, 85}, {kEchoTime, 480}, {kEchoFdbk, 30}, {kEchoMix, 12},
            {kMaster, 42} }));
        add("Echo Pluck", make(defaults, {
            {kH1, 100}, {kH2, 70}, {kH3, 40}, {kH4, 20}, {kH5, 10},
            {kSubWave, 5}, {kCutoff, 5500}, {kResonance, 10},
            {kAttack, 5}, {kDecay, 1200}, {kSustain, 0}, {kRelease, 400},
            {kAddLevel, 70}, {kSubLevel, 45}, {kToneLayer, 1}, {kToneMix, 80},
            {kFilterEnv, 15}, {kStereoSpread, 55},
            {kChorusMix, 10}, {kEchoTime, 375}, {kEchoFdbk, 50}, {kEchoMix, 40},   // 375 ms = dotted eighth at 120 BPM
            {kMaster, 57} }));
        // Starts nearly dry; CC11 (Expression) brings in all four effects together.
        add("Expression Swell", make(defaults, {
            {kVibRate, 5.5f}, {kVibDepth, 65},
            {kTremRate, 6.0f}, {kTremDepth, 60}, {kTremShape, 0},
            {kChorusMix, 70}, {kEchoTime, 360}, {kEchoFdbk, 55}, {kEchoMix, 60},
            {kAttack, 20}, {kSustain, 85}, {kRelease, 600},
            {kExpression, 0}, {kMaster, 61} }));

        // v1.0: Saved MPC presets. Values are kept as saved; Master Level is not rebalanced.
        // Two logarithmic values are the adjacent float that the SDK converts to the exact saved knob position.
        add("Cut Me Babe", make(defaults, {
            {kRefPitch, 0}, {kFineTune, 0}, {kTemperament, 0}, {kRootKey, 0},
            {kTemperBlend, 100}, {kTranspose, 12}, {kVibRate, 0.1f}, {kVibDepth, 49},
            {kH1, 87}, {kH2, 75}, {kH3, 45}, {kH4, 69},
            {kH5, 77}, {kSubWave, 5}, {kCutoff, 1072.9877f}, {kResonance, 58.499996f},
            {kAttack, 1.98195f}, {kDecay, 123.8412f}, {kSustain, 80}, {kRelease, 16.440598f},
            {kAddLevel, 70}, {kSubLevel, 35}, {kToneLayer, 1}, {kToneMix, 39},
            {kFilterEnv, 32}, {kKeytrack, 50}, {kStereoSpread, 65}, {kMaster, 36},
            {kTremRate, 0.1f}, {kTremDepth, 50}, {kTremShape, 1}, {kChorusMix, 0},
            {kEchoTime, 104.32529f}, {kEchoFdbk, 26.35f}, {kEchoMix, 48}, {kPolyMono, 0},
            {kGlide, 0}, {kBendRange, 2}, {kResetTune, 0}, {kResetSynth, 0},
            {kResetMix, 0}, {kResetFx, 0}, {kLeslie, 0}, {kExpression, 100}
        }));
        // These items show how to add new presets if you want to recompile the program.
        // The MPC allows you to save any current settings under a name of your choice.
        add("Fast Eddie", make(defaults, {
            {kRefPitch, 1}, {kFineTune, 0}, {kTemperament, 1}, {kRootKey, 0},
            {kTemperBlend, 100}, {kTranspose, 12}, {kVibRate, 0.62041f}, {kVibDepth, 0},
            {kH1, 22}, {kH2, 85}, {kH3, 50}, {kH4, 79},
            {kH5, 49}, {kSubWave, 3}, {kCutoff, 9419.264f}, {kResonance, 45.899998f},
            {kAttack, 5.7442975f}, {kDecay, 44.72136f}, {kSustain, 82}, {kRelease, 10},
            {kAddLevel, 95}, {kSubLevel, 25}, {kToneLayer, 3}, {kToneMix, 72},
            {kFilterEnv, 30.000002f}, {kKeytrack, 69}, {kStereoSpread, 40}, {kMaster, 60},
            {kTremRate, 0.62041f}, {kTremDepth, 50}, {kTremShape, 0}, {kChorusMix, 20},
            {kEchoTime, 280}, {kEchoFdbk, 30}, {kEchoMix, 15.000001f}, {kPolyMono, 0},
            {kGlide, 0}, {kBendRange, 2}, {kResetTune, 0}, {kResetSynth, 0},
            {kResetMix, 0}, {kResetFx, 0}, {kLeslie, 0}, {kExpression, 100}
        }));
        add("The Breath", make(defaults, {
            {kRefPitch, 1}, {kFineTune, 0}, {kTemperament, 0}, {kRootKey, 0},
            {kTemperBlend, 100}, {kTranspose, 12}, {kVibRate, 0.1f}, {kVibDepth, 0},
            {kH1, 26}, {kH2, 83}, {kH3, 26}, {kH4, 69},
            {kH5, 67}, {kSubWave, 4}, {kCutoff, 1639.3702f}, {kResonance, 68.4f},
            {kAttack, 900.00006f}, {kDecay, 212.34917f}, {kSustain, 74}, {kRelease, 3499.9995f},
            {kAddLevel, 100}, {kSubLevel, 50}, {kToneLayer, 4}, {kToneMix, 25},
            {kFilterEnv, 15.000001f}, {kKeytrack, 80}, {kStereoSpread, 100}, {kMaster, 52.999996f},
            {kTremRate, 0.1f}, {kTremDepth, 50}, {kTremShape, 0}, {kChorusMix, 42},
            {kEchoTime, 479.99997f}, {kEchoFdbk, 30}, {kEchoMix, 12}, {kPolyMono, 0},
            {kGlide, 0}, {kBendRange, 2}, {kResetTune, 0}, {kResetSynth, 0},
            {kResetMix, 0}, {kResetFx, 0}, {kLeslie, 0}, {kExpression, 90}
        }));
        add("Cluckey Click", make(defaults, {
            {kRefPitch, 0}, {kFineTune, 0}, {kTemperament, 1}, {kRootKey, 0},
            {kTemperBlend, 100}, {kTranspose, 12}, {kVibRate, 0.1f}, {kVibDepth, 20},
            {kH1, 13}, {kH2, 26}, {kH3, 79}, {kH4, 95},
            {kH5, 93}, {kSubWave, 3}, {kCutoff, 459.65283f}, {kResonance, 46.8f},
            {kAttack, 4.238339f}, {kDecay, 27.691736f}, {kSustain, 22}, {kRelease, 47.287083f},
            {kAddLevel, 90}, {kSubLevel, 19}, {kToneLayer, 0}, {kToneMix, 58},
            {kFilterEnv, 50}, {kKeytrack, 80}, {kStereoSpread, 40}, {kMaster, 75},
            {kTremRate, 0.1f}, {kTremDepth, 50}, {kTremShape, 0}, {kChorusMix, 0},
            {kEchoTime, 46.463455f}, {kEchoFdbk, 3.3999999f}, {kEchoMix, 7}, {kPolyMono, 1},
            {kGlide, 110}, {kBendRange, 2}, {kResetTune, 0}, {kResetSynth, 0},
            {kResetMix, 0}, {kResetFx, 0}, {kLeslie, 0}, {kExpression, 100}
        }));
    }

    ~TemperSynth() override
    {
        quit_.store(true);
        if (notifier_.joinable()) notifier_.join();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        for (int v = 0; v < kMaxVoices; ++v)
        {
            Voice& vc = voices_[(size_t)v];
            vc.env.setSampleRate(sampleRate);
            vc.fenv.setSampleRate(sampleRate);
            vc.filt.setSampleRate(sampleRate);
            vc.ks.prepare((int)(sr_ / 8.0f) + 8);        // down to ~8 Hz
            vc.toneLp.setSampleRate(sampleRate);
        }
        chL_.prepare((int)(0.040f * sr_) + 8);
        chR_.prepare((int)(0.040f * sr_) + 8);
        for (auto* d : {&lesHornL_, &lesHornR_, &lesDrumL_, &lesDrumR_}) d->prepare((int)(0.006f * sr_) + 8);
        for (auto* f : {&xoLpL1_, &xoLpL2_, &xoLpR1_, &xoLpR2_, &hornLpL_, &hornLpR_}) f->setSampleRate(sampleRate);
        exprSm_.setTime(15.0f, sampleRate);
        lesMixSm_.setTime(25.0f, sampleRate);
        ecL_.prepare((int)(0.85f * sr_) + 8);
        ecR_.prepare((int)(0.85f * sr_) + 8);

        addSm_.setTime(15.0f, sampleRate);
        subSm_.setTime(15.0f, sampleRate);
        toneSm_.setTime(15.0f, sampleRate);
        masterSm_.setTime(10.0f, sampleRate);
        chorusSm_.setTime(20.0f, sampleRate);
        echoMixSm_.setTime(20.0f, sampleRate);
        echoTimeSm_.setTime(60.0f, sampleRate);

        if (!notifier_.joinable())
            notifier_ = std::thread([this] { notifierLoop(); });
        tremDepSm_.setTime(15.0f, sampleRate);
        reset();
    }

    void reset() override
    {
        // A state load is followed by reset() on the audio thread. Loading a Reset button
        // that was saved while still lit (red) calls parameterChanged and would otherwise reset
        // that tab, throwing away the restored values. Drop that pending press. If the loaded
        // button is On, restart its 150 ms hold so it still returns to Off by itself.
        if (stateLoaded_.exchange(false, std::memory_order_acq_rel))
        {
            for (int b = 0; b < 4; ++b)
            {
                resetPending_[(size_t)b].store(false, std::memory_order_release);
                if (get(kResetTune + b) >= 0.5f)
                {
                    resetHold_[(size_t)b] = (int)std::lround(sr_ * 0.150);
                    resetHoldFresh_[(size_t)b] = true;
                }
                else
                {
                    resetHold_[(size_t)b] = 0;
                    resetHoldFresh_[(size_t)b] = false;
                }
            }
        }
        for (int v = 0; v < kMaxVoices; ++v)
        {
            Voice& vc = voices_[(size_t)v];
            vc.env.reset();
            vc.fenv.reset();
            vc.filt.reset();
            vc.ks.reset();
            vc.note = -1;
            vc.held = vc.sustained = false;
            vc.vel = 1.0f;
            vc.age = 0;
            for (int h = 0; h < 5; ++h) vc.ph[h] = 0.0f;
            vc.subPh = vc.subPh2 = 0.0f;
            vc.triState = 0.0f;
            vc.tonePh = vc.tonePh2 = 0.0f;
            vc.toneAge = 0.0f;
            vc.chimeIdx = 0.0f;
            vc.ksActive = false;
            vc.logF = std::log2(261.63);
            vc.rng = 0x9E3779B9u ^ (uint32_t)(v * 2654435761u);
        }
        chL_.reset(); chR_.reset(); ecL_.reset(); ecR_.reset();
        monoNumHeld_ = 0;
        sustainDown_ = false;
        bend_ = 0.0f;
        ageCtr_ = 0;
        ctrlCtr_ = 0;
        vibPhase_ = 0.0f;
        tremPhase_ = 0.0f;
        chorusPhase_ = 0.0f;
        monoGlideValid_ = false;
        dcXL_ = dcYL_ = dcXR_ = dcYR_ = 0.0f;
        for (auto* d : {&lesHornL_, &lesHornR_, &lesDrumL_, &lesDrumR_}) d->reset();
        for (auto* f : {&xoLpL1_, &xoLpL2_, &xoLpR1_, &xoLpR2_, &hornLpL_, &hornLpR_}) f->reset();
        hornPh_ = 0.0f; drumPh_ = 0.0f; hornSpeed_ = 0.8f; drumSpeed_ = 0.7f;
        lesLpCtr_ = 0;
        {
            const float e = clamp(get(kExpression) * 0.01f, 0.0f, 1.0f);
            exprSm_.snap(e);
            lesMixSm_.snap(get(kLeslie) > 0.0f ? 1.0f : 0.0f);
        }
        addSm_.snap(get(kAddLevel) * 0.01f);
        subSm_.snap(get(kSubLevel) * 0.01f);
        toneSm_.snap(get(kToneMix) * 0.01f);
        masterSm_.snap(get(kMaster) * 0.01f);
        chorusSm_.snap(get(kChorusMix) * 0.01f);
        echoMixSm_.snap(get(kEchoMix) * 0.01f);
        echoTimeSm_.snap(get(kEchoTime) * 0.001f * sr_);
        tremDepSm_.snap(get(kTremDepth) * 0.01f);
        p_.polyphonic = getInt(kPolyMono) == 0;
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index == kVibRate || index == kTremRate)
        {
            if (rateIsOff(plainValue)) { out = "Off"; return true; }
            char buf[32];
            std::snprintf(buf, sizeof(buf), plainValue < 1.0f ? "%.2f" : "%.1f", (double)plainValue);   // 2 decimals below 1 Hz
            out = buf;
            return true;
        }
        if (index == kGlide && plainValue < 0.5f) { out = "Off"; return true; }
        if (index == kFineTune)
        {
            const int c = (int)std::lround(plainValue);
            out = (c > 0 ? "+" : "") + std::to_string(c);
            return true;
        }
        if (index == kMaster)
        {
            int n = (int)std::floor(plainValue / 100.0f * 11.0f + 1e-4f);
            n = mpc::clamp(n, 0, 11);
            out = std::to_string(n);
            return true;
        }
        return false;
    }

    // Mark a state load so the following reset() can clear lit Reset buttons.
    void saveExtraState(std::vector<uint8_t>& out) override
    {
        out.push_back('T'); out.push_back('S'); out.push_back('3');
    }
    void loadExtraState(const uint8_t* /*data*/, size_t /*size*/) override
    {
        stateLoaded_.store(true, std::memory_order_release);
    }

    // A Reset control moved to "Reset" arms that tab's reset (applied at the next process call)
    void parameterChanged(int index, float plainValue) override
    {
        if (index >= kResetTune && index <= kResetFx && plainValue >= 0.5f)
            resetPending_[(size_t)(index - kResetTune)].store(true, std::memory_order_release);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        applyPendingResets();
        readParams();
        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            const int off = ev.sampleOffset < ctx.numFrames ? ev.sampleOffset : ctx.numFrames;
            if (off > pos) { renderBlock(ctx, pos, off); pos = off; }
            handleMidi(ev);
        }
        renderBlock(ctx, pos, ctx.numFrames);
        advanceResetHolds(ctx.numFrames);
    }

private:
    static constexpr int kMaxVoices = 8;
    static constexpr int kMaxMonoHeld = 32;
    static constexpr int kCtrl = 16;

    struct Voice
    {
        ADSR env, fenv;
        SVF filt;
        SVF toneLp;
        DelayBuf ks;
        int note = -1;
        bool held = false, sustained = false;
        float vel = 1.0f;
        uint32_t age = 0;
        float ph[5] = {};
        float subPh = 0.0f, subPh2 = 0.0f, triState = 0.0f;
        float tonePh = 0.0f, tonePh2 = 0.0f;
        float toneAge = 0.0f;       // seconds since note start (tone-layer decays)
        float chimeIdx = 0.0f;
        bool ksActive = false;
        bool ksFill_pending = false;
        float freq = 261.63f, dt = 0.0f;
        int ksLen_ = 0;
        float ksLp = 0.0f;
        double logF = 8.0;          // current pitch as log2(Hz), for glide
        uint32_t rng = 1;
        float panL = 0.7071f, panR = 0.7071f;
    };

    struct P
    {
        double refA = 440.0;
        int temper = 3, root = 0, transpose = 0;
        double blend = 1.0;
        float vibRate = 0, vibDepth = 0;
        float h[5] = {};
        int subWave = 3;
        float cutoff = 4500, reso = 0.15f;
        float attack = 15, decay = 500, sustain = 0.7f, release = 350;
        int toneLayer = 1;
        float filterEnv = 0.3f, keytrack = 0.5f, spread = 0.4f;
        float tremRate = 0; int tremShape = 0;
        float echoFdbk = 0.3f;
        bool polyphonic = true;
        float glideMs = 0;
        float bendRange = 2;
    } p_{};

    // ---- tuning -----------------------------------------------------------
    double noteLog2Hz(int midiNote) const
    {
        const int n = midiNote + p_.transpose;
        const int rel = n - p_.root;
        int d = rel % 12; if (d < 0) d += 12;
        const double oct = std::floor((double)rel / 12.0);
        // Root-key anchor: the Root Key pitch class at MIDI number == root (0..11), 12-TET from A4.
        const double logRoot = std::log2(p_.refA) + (double)(p_.root - 69) / 12.0;
        const double eq = (double)d / 12.0;
        const double tp = std::log2(temperRatio(p_.temper, d));
        return logRoot + (1.0 - p_.blend) * eq + p_.blend * tp + oct;
    }

    void readParams()
    {
        static const double refs[3] = { 440.0, 432.0, 415.0 };
        int rp = getInt(kRefPitch); if (rp < 0 || rp > 2) rp = 0;
        p_.refA = refs[rp] * std::pow(2.0, (double)get(kFineTune) / 1200.0);
        p_.temper = getInt(kTemperament);
        p_.root = getInt(kRootKey);
        p_.blend = clamp(get(kTemperBlend) * 0.01f, 0.0f, 1.0f);
        p_.transpose = getInt(kTranspose) - 12;
        p_.vibRate = get(kVibRate);
        p_.vibDepth = get(kVibDepth);

        p_.h[0] = get(kH1) * 0.01f; p_.h[1] = get(kH2) * 0.01f; p_.h[2] = get(kH3) * 0.01f;
        p_.h[3] = get(kH4) * 0.01f; p_.h[4] = get(kH5) * 0.01f;
        p_.subWave = getInt(kSubWave);
        p_.cutoff = get(kCutoff);
        p_.reso = get(kResonance) * 0.01f;
        p_.attack = get(kAttack); p_.decay = get(kDecay);
        p_.sustain = get(kSustain) * 0.01f; p_.release = get(kRelease);

        p_.toneLayer = getInt(kToneLayer);
        p_.filterEnv = get(kFilterEnv) * 0.01f;
        p_.keytrack = get(kKeytrack) * 0.01f;
        p_.spread = get(kStereoSpread) * 0.01f;

        p_.tremRate = get(kTremRate);
        p_.tremShape = getInt(kTremShape);
        p_.echoFdbk = get(kEchoFdbk) * 0.01f;
        const bool wantPoly = getInt(kPolyMono) == 0;
        if (wantPoly != p_.polyphonic) switchPolyMode(wantPoly);
        p_.polyphonic = wantPoly;
        p_.glideMs = get(kGlide);
        p_.bendRange = (float)getInt(kBendRange);   // Off = 0

        for (int v = 0; v < kMaxVoices; ++v)
        {
            voices_[(size_t)v].env.set(p_.attack, p_.decay, p_.sustain, p_.release);
            voices_[(size_t)v].fenv.set(std::max(p_.attack, 2.0f), p_.decay, p_.sustain, p_.release);
        }
        addSm_.setTarget(get(kAddLevel) * 0.01f);
        subSm_.setTarget(get(kSubLevel) * 0.01f);
        toneSm_.setTarget(get(kToneMix) * 0.01f);
        masterSm_.setTarget(get(kMaster) * 0.01f);
        chorusSm_.setTarget(get(kChorusMix) * 0.01f);
        echoMixSm_.setTarget(get(kEchoMix) * 0.01f);
        echoTimeSm_.setTarget(get(kEchoTime) * 0.001f * sr_);
        tremDepSm_.setTarget(get(kTremDepth) * 0.01f);
        {
            const float e = clamp(get(kExpression) * 0.01f, 0.0f, 1.0f);
            exprSm_.setTarget(e);                                       // Expression multiplier (Chorus wet, Echo send, Tremolo depth, vibrato depth)
            lesMixSm_.setTarget(get(kLeslie) > 0.0f ? 1.0f : 0.0f);     // Click-free Leslie bypass
        }

        static constexpr float kPan[kMaxVoices] = { -0.7f, 0.7f, -0.35f, 0.35f, -1.0f, 1.0f, -0.15f, 0.15f };
        for (int v = 0; v < kMaxVoices; ++v)
        {
            const float pan = kPan[v] * p_.spread;
            const float ang = (pan + 1.0f) * 0.25f * kPi;
            voices_[(size_t)v].panL = std::cos(ang);
            voices_[(size_t)v].panR = std::sin(ang);
        }
    }

    void switchPolyMode(bool wantPoly)
    {
        if (!wantPoly)
        {
            for (int v = 1; v < kMaxVoices; ++v)
            {
                voices_[(size_t)v].held = voices_[(size_t)v].sustained = false;
                voices_[(size_t)v].env.noteOff();
                voices_[(size_t)v].fenv.noteOff();
            }
            monoNumHeld_ = 0;
            if (voices_[0].held && voices_[0].note >= 0) monoHeld_[monoNumHeld_++] = voices_[0].note;
        }
        else monoNumHeld_ = 0;
        monoGlideValid_ = false;
    }

    // ---- MIDI -------------------------------------------------------------
    void handleMidi(const mpc::MidiEvent& ev)
    {
        if (ev.isNoteOn()) noteOn(ev.note(), (float)ev.velocity() / 127.0f);
        else if (ev.isNoteOff()) noteOff(ev.note());
        else if (ev.isPitchBend()) bend_ = (float)ev.pitchBend() / 8192.0f;
        else if (ev.isController())
        {
            const int cc = ev.controller();
            if (cc == 64)
            {
                const bool down = ev.controllerValue() >= 64;
                if (sustainDown_ && !down)
                    for (int v = 0; v < kMaxVoices; ++v)
                    {
                        Voice& vc = voices_[(size_t)v];
                        if (vc.sustained && !vc.held) { vc.sustained = false; vc.env.noteOff(); vc.fenv.noteOff(); }
                    }
                sustainDown_ = down;
            }
            else if (cc == 1)        // Mod Wheel -> Leslie
                ccSetParam(kLeslie, (float)ev.controllerValue() * 100.0f / 127.0f);
            else if (cc == 11)       // Expression pedal -> Expression
                ccSetParam(kExpression, (float)ev.controllerValue() * 100.0f / 127.0f);
            else if (cc == 7)        // Volume -> Master Level
                ccSetParam(kMaster, (float)ev.controllerValue() * 100.0f / 127.0f);
            else if (cc == 121)      // Reset All Controllers (MIDI spec: mod wheel 0, expression max, volume unchanged)
            {
                ccSetParam(kLeslie, 0.0f);
                ccSetParam(kExpression, 100.0f);
            }
            else if (cc == 120 || cc == 123)
            {
                sustainDown_ = false;
                monoNumHeld_ = 0;
                for (int v = 0; v < kMaxVoices; ++v)
                {
                    Voice& vc = voices_[(size_t)v];
                    vc.held = vc.sustained = false;
                    if (cc == 120) { vc.env.reset(); vc.fenv.reset(); vc.ksActive = false; }
                    else { vc.env.noteOff(); vc.fenv.noteOff(); }
                }
                if (cc == 120) { ecL_.reset(); ecR_.reset(); }
            }
        }
    }

    static inline float nextNoise(uint32_t& s)
    {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return ((float)(s & 0xFFFFu) / 32767.5f) - 1.0f;
    }

    void startVoice(Voice& vc, int note, float vel, bool fresh)
    {
        vc.note = note;
        vc.held = true;
        vc.sustained = false;
        vc.vel = 0.35f + 0.65f * vel;
        vc.age = ++ageCtr_;
        if (fresh)
        {
            for (int h = 0; h < 5; ++h) vc.ph[h] = 0.0f;
            vc.subPh = 0.0f; vc.subPh2 = 0.25f;
            vc.triState = 0.0f;
            vc.tonePh = 0.0f; vc.tonePh2 = 0.0f;
            vc.filt.reset();
            vc.toneLp.reset();
        }
        vc.toneAge = 0.0f;
        vc.chimeIdx = 1.0f;
        // Pluck: Karplus-Strong excitation (filtered noise burst), tuned later from the live frequency
        vc.ks.reset();
        vc.ksLp = 0.0f;
        vc.ksActive = true;
        vc.ksFill_pending = true;
        vc.env.noteOn();
        vc.fenv.noteOn();
    }

    void noteOn(int note, float vel)
    {
        if (!p_.polyphonic)
        {
            bool found = false;
            for (int i = 0; i < monoNumHeld_; ++i) if (monoHeld_[i] == note) { found = true; break; }
            if (!found && monoNumHeld_ < kMaxMonoHeld) monoHeld_[monoNumHeld_++] = note;
            int top = note;
            for (int i = 0; i < monoNumHeld_; ++i) if (monoHeld_[i] > top) top = monoHeld_[i];

            Voice& vc = voices_[0];
            const bool silent = !vc.env.isActive();
            const bool retrigger = silent || !vc.held;
            if (silent || !monoGlideValid_) vc.logF = noteLog2Hz(top);
            monoGlideValid_ = true;
            startVoice(vc, top, vel, silent);
            if (!retrigger) { vc.env.noteOn(); }
            return;
        }

        int slot = -1;
        for (int v = 0; v < kMaxVoices; ++v)
            if (voices_[(size_t)v].note == note && voices_[(size_t)v].env.isActive()) { slot = v; break; }
        if (slot < 0)
            for (int v = 0; v < kMaxVoices; ++v)
                if (!voices_[(size_t)v].env.isActive()) { slot = v; break; }
        if (slot < 0)
        {
            uint32_t oldest = UINT32_MAX;
            for (int v = 0; v < kMaxVoices; ++v)
                if (!voices_[(size_t)v].held && voices_[(size_t)v].age < oldest) { oldest = voices_[(size_t)v].age; slot = v; }
        }
        if (slot < 0)
        {
            uint32_t oldest = UINT32_MAX;
            for (int v = 0; v < kMaxVoices; ++v)
                if (voices_[(size_t)v].age < oldest) { oldest = voices_[(size_t)v].age; slot = v; }
        }
        Voice& vc = voices_[(size_t)slot];
        const bool fresh = !vc.env.isActive();
        vc.logF = noteLog2Hz(note);
        startVoice(vc, note, vel, fresh);
    }

    void noteOff(int note)
    {
        if (!p_.polyphonic)
        {
            for (int i = 0; i < monoNumHeld_; ++i)
                if (monoHeld_[i] == note)
                {
                    for (int j = i + 1; j < monoNumHeld_; ++j) monoHeld_[j - 1] = monoHeld_[j];
                    --monoNumHeld_;
                    break;
                }
            Voice& vc = voices_[0];
            if (monoNumHeld_ > 0)
            {
                int top = monoHeld_[0];
                for (int i = 1; i < monoNumHeld_; ++i) if (monoHeld_[i] > top) top = monoHeld_[i];
                if (top != vc.note) { vc.note = top; vc.ksFill_pending = true; vc.toneAge = 0.0f; vc.chimeIdx = 1.0f; }
                vc.held = true;
            }
            else
            {
                vc.held = false;
                if (sustainDown_) vc.sustained = true;
                else { vc.env.noteOff(); vc.fenv.noteOff(); }
            }
            return;
        }
        for (int v = 0; v < kMaxVoices; ++v)
        {
            Voice& vc = voices_[(size_t)v];
            if (vc.held && vc.note == note)
            {
                vc.held = false;
                if (sustainDown_) vc.sustained = true;
                else { vc.env.noteOff(); vc.fenv.noteOff(); }
            }
        }
    }

    // ---- oscillators ------------------------------------------------------
    inline float subOsc(Voice& vc, float f, float dt)
    {
        float& ph = vc.subPh;
        float y = 0.0f;
        switch (p_.subWave)
        {
            case 1: // Saw
                y = 2.0f * ph - 1.0f - polyBlep(ph, dt);
                break;
            case 2: // Pulse 50%
            {
                y = ph < 0.5f ? 1.0f : -1.0f;
                y += polyBlep(ph, dt);
                float t2 = ph + 0.5f; if (t2 >= 1.0f) t2 -= 1.0f;
                y -= polyBlep(t2, dt);
                y *= 0.8f;
                break;
            }
            case 3: // Triangle: leaky integration of the band-limited square
            {
                float sq = ph < 0.5f ? 1.0f : -1.0f;
                sq += polyBlep(ph, dt);
                float t2 = ph + 0.5f; if (t2 >= 1.0f) t2 -= 1.0f;
                sq -= polyBlep(t2, dt);
                vc.triState = flushDenorm(vc.triState * 0.9995f + 4.0f * dt * sq);
                y = vc.triState * 0.95f;
                break;
            }
            case 4: // Bell: 2-operator FM, modulator at 3.5x (inharmonic), index decaying per note
            {
                const float idx = 1.6f * std::exp(-vc.toneAge * 1.2f) + 0.25f;
                y = std::sin(kTwoPi * ph + idx * std::sin(kTwoPi * vc.subPh2));
                vc.subPh2 += dt * 3.5f; if (vc.subPh2 >= 1.0f) vc.subPh2 -= std::floor(vc.subPh2);
                break;
            }
            case 5: // Organ: drawbar-style sine stack
            {
                y = 0.55f * std::sin(kTwoPi * ph)
                  + 0.30f * std::sin(kTwoPi * 2.0f * ph)
                  + 0.22f * std::sin(kTwoPi * 3.0f * ph)
                  + 0.14f * std::sin(kTwoPi * 4.0f * ph)
                  + 0.10f * std::sin(kTwoPi * 6.0f * ph)
                  + 0.08f * std::sin(kTwoPi * 8.0f * ph);
                break;
            }
            default: break;
        }
        ph += dt; if (ph >= 1.0f) ph -= 1.0f;
        (void)f;
        return y;
    }

    inline float toneLayer(Voice& vc, float f, float dt)
    {
        float y = 0.0f;
        switch (p_.toneLayer)
        {
            case 1: // Pluck: Karplus-Strong
            {
                if (!vc.ksActive) break;
                float delay = sr_ / std::max(f, 8.0f) - 0.5f;
                if (vc.ksFill_pending)
                {
                    // fill one period with a smoothed noise burst
                    vc.ks.reset();
                    const int len = (int)clamp(delay, 2.0f, (float)(vc.ks.maxDelay() - 3));
                    float lp = 0.0f;
                    for (int i = 0; i < len; ++i) { lp += 0.5f * (nextNoise(vc.rng) - lp); vc.ks.write(lp * 1.6f); }
                    vc.ksLen_ = len;
                    vc.ksFill_pending = false;
                }
                delay = clamp(delay, 2.0f, (float)(vc.ks.maxDelay() - 3));
                const float a = vc.ks.read(delay);
                const float b = vc.ks.read(delay + 1.0f);
                // damping: brighter for higher notes, gentle decay
                const float damp = 0.5f;
                const float out = damp * a + (1.0f - damp) * b;
                const float decay = 0.9965f;
                vc.ks.write(flushDenorm(out * decay));
                y = a * 1.2f;
                break;
            }
            case 2: // Chime: FM bell, modulator ratio 3.5, index decays
            {
                const float idx = 3.0f * vc.chimeIdx;
                y = std::sin(kTwoPi * vc.tonePh + idx * std::sin(kTwoPi * vc.tonePh2)) * (0.25f + 0.75f * vc.chimeIdx);
                vc.tonePh2 += dt * 3.5f; if (vc.tonePh2 >= 1.0f) vc.tonePh2 -= std::floor(vc.tonePh2);
                vc.chimeIdx *= chimeDecay_;
                vc.tonePh += dt; if (vc.tonePh >= 1.0f) vc.tonePh -= 1.0f;
                break;
            }
            case 3: // Reed: buzzy band-limited pulse through a formant band-pass
            {
                float& ph = vc.tonePh;
                const float pw = 0.18f;
                float s = ph < pw ? 1.0f : -1.0f;
                s += polyBlep(ph, dt);
                float t2 = ph - pw; if (t2 < 0.0f) t2 += 1.0f;
                s -= polyBlep(t2, dt);
                ph += dt; if (ph >= 1.0f) ph -= 1.0f;
                float lp, bp, hp;
                vc.toneLp.processAll(s, lp, bp, hp);
                y = 0.55f * s + 1.4f * bp;
                break;
            }
            case 4: // Pipe: breathy flute/organ pipe - sine + soft octave + decaying chiff noise
            {
                float& ph = vc.tonePh;
                const float chiff = 0.35f * std::exp(-vc.toneAge * 18.0f);
                y = std::sin(kTwoPi * ph) * 0.8f + 0.18f * std::sin(kTwoPi * 2.0f * ph)
                  + 0.05f * std::sin(kTwoPi * 3.0f * ph) + chiff * nextNoise(vc.rng);
                ph += dt; if (ph >= 1.0f) ph -= 1.0f;
                break;
            }
            default: break;
        }
        return y;
    }

    // ---- render -----------------------------------------------------------
    void renderBlock(mpc::ProcessContext& ctx, int from, int to)
    {
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        const float invSr = 1.0f / sr_;
        chimeDecay_ = std::exp(-invSr / 0.9f);
        // While Leslie is engaged, Vib Rate / Vib Depth drive the Leslie instead of the oscillator vibrato.
        const bool leslieOn = get(kLeslie) > 0.0f;
        const bool vibOn = !rateIsOff(p_.vibRate) && p_.vibDepth > 0.0f && !leslieOn;   // Same Off threshold as the display
        const float vibInc = p_.vibRate * invSr;
        const bool tremOn = !rateIsOff(p_.tremRate);                                  // Same Off threshold as the display
        const float tremInc = p_.tremRate * invSr;
        const float chorusInc = 0.6f * invSr;

        for (int i = from; i < to; ++i)
        {
            // Expression: computed once per sample here and reused by Chorus, Echo send and Tremolo below.
            const float ex = exprSm_.process();

            float vibCents = 0.0f;
            if (vibOn)
            {
                // Expression scales the oscillator vibrato depth; the phase keeps running while gated.
                // p_.vibDepth itself is not changed, so the Leslie depth (which reads p_.vibDepth) is unaffected.
                vibCents = p_.vibDepth * ex * std::sin(kTwoPi * vibPhase_);
                vibPhase_ += vibInc; if (vibPhase_ >= 1.0f) vibPhase_ -= 1.0f;
            }
            const double pitchMul = std::pow(2.0, ((double)bend_ * p_.bendRange * 100.0 + (double)vibCents) / 1200.0);

            if (ctrlCtr_ <= 0)
            {
                ctrlCtr_ = kCtrl;
                for (int v = 0; v < kMaxVoices; ++v)
                {
                    Voice& vc = voices_[(size_t)v];
                    if (!vc.env.isActive() || vc.note < 0) continue;
                    const double target = noteLog2Hz(vc.note);
                    if (!p_.polyphonic && v == 0 && p_.glideMs > 0.5f)
                    {
                        // constant-time glide: the whole interval is covered in Glide ms
                        if (target != glideTargetLog_)
                        {
                            glideTargetLog_ = target;
                            glideStep_ = std::fabs(target - vc.logF) / ((double)p_.glideMs * 0.001 * sr_);
                        }
                        const double step = glideStep_ * (double)kCtrl;
                        if (vc.logF < target) vc.logF = std::min(target, vc.logF + step);
                        else if (vc.logF > target) vc.logF = std::max(target, vc.logF - step);
                    }
                    else vc.logF = target;

                    const double hz = std::pow(2.0, vc.logF) * pitchMul;
                    vc.freq = (float)hz;
                    vc.dt = clamp((float)hz * invSr, 0.0f, 0.45f);

                    // Filter: cutoff with keytrack (relative to middle C) and filter envelope (up to +4 octaves)
                    const float keySemis = (float)(vc.note + p_.transpose - 60);
                    float fc = p_.cutoff * std::pow(2.0f, p_.keytrack * keySemis / 12.0f);
                    fc *= std::pow(2.0f, p_.filterEnv * 4.0f * vc.fenv.level());
                    vc.filt.set(clamp(fc, 20.0f, 0.45f * sr_), p_.reso);
                    if (p_.toneLayer == 3) vc.toneLp.set(clamp(3.0f * (float)hz + 700.0f, 100.0f, 0.4f * sr_), 0.7f);
                }
            }
            --ctrlCtr_;

            const float addL = addSm_.process();
            const float subL = subSm_.process();
            const float toneM = toneSm_.process();

            float sumL = 0.0f, sumR = 0.0f;
            int active = 0;
            for (int v = 0; v < kMaxVoices; ++v)
            {
                Voice& vc = voices_[(size_t)v];
                if (!vc.env.isActive()) continue;
                ++active;
                const float dt = vc.dt;

                // additive bank
                float add = 0.0f;
                for (int h = 0; h < 5; ++h)
                {
                    if (p_.h[h] > 0.0005f && dt * (float)(h + 1) < 0.5f)
                        add += p_.h[h] * std::sin(kTwoPi * vc.ph[h]);
                    vc.ph[h] += dt * (float)(h + 1);
                    if (vc.ph[h] >= 1.0f) vc.ph[h] -= std::floor(vc.ph[h]);
                }
                float s = add * addL * 0.6f;
                if (p_.subWave != 0) s += subOsc(vc, vc.freq, dt) * subL * 0.6f;
                else { vc.subPh += dt; if (vc.subPh >= 1.0f) vc.subPh -= 1.0f; }
                if (p_.toneLayer != 0) s += toneLayer(vc, vc.freq, dt) * toneM * 0.6f;
                vc.toneAge += invSr;

                float y = vc.filt.process(s, SVF::Mode::Lowpass);
                const float e = vc.env.process();
                vc.fenv.process();
                y *= e * vc.vel;
                sumL += y * vc.panL;
                sumR += y * vc.panR;
            }
            const float pg = active > 1 ? 1.0f / std::sqrt((float)active) : 1.0f;
            sumL *= pg; sumR *= pg;

            // Scales Chorus wet, Echo send and Tremolo depth (dry & Leslie unaffected)

            // Chorus: two positive-polarity modulated taps of the same mono-summed signal -> mono-safe
            const float chMix = chorusSm_.process() * ex;
            float yL = sumL, yR = sumR;
            {
                const float monoIn = 0.5f * (sumL + sumR);
                const float lfo = std::sin(kTwoPi * chorusPhase_);
                const float lfo2 = std::sin(kTwoPi * (chorusPhase_ + 0.25f));
                chorusPhase_ += chorusInc; if (chorusPhase_ >= 1.0f) chorusPhase_ -= 1.0f;
                chL_.write(monoIn);
                chR_.write(monoIn);
                const float base = 0.014f * sr_;
                const float dep = 0.0035f * sr_;
                const float wL = chL_.read(base + dep * lfo);
                const float wR = chR_.read(base * 1.25f + dep * lfo2);
                // dry stays in place; wet added with positive gain, normalised
                const float norm = 1.0f / (1.0f + 0.7f * chMix);
                yL = (sumL + 0.7f * chMix * wL) * norm;
                yR = (sumR + 0.7f * chMix * wR) * norm;
            }

            //  Leslie rotary speaker (after Chorus, before Echo)
            {
                const float lm = lesMixSm_.process();
                if (lm > 0.0f || leslieOn)
                {
                    float wL, wR;
                    leslieSample(yL, yR, wL, wR);
                    yL += lm * (wL - yL);
                    yR += lm * (wR - yR);
                }
                else leslieAdvanceIdle();
            }

            // Echo (same time both sides, gentle cross-feed kept positive -> mono-safe)
            {
                const float eMix = echoMixSm_.process();
                const float t = echoTimeSm_.process();
                const float dL = ecL_.read(t);
                const float dR = ecR_.read(t * 1.0f);
                ecL_.write(flushDenorm(yL * ex + p_.echoFdbk * (0.85f * dL + 0.15f * dR)));
                ecR_.write(flushDenorm(yR * ex + p_.echoFdbk * (0.85f * dR + 0.15f * dL)));
                yL += eMix * dL;
                yR += eMix * dR;
            }

            // Tremolo (true amplitude modulation)
            float trem = 1.0f;
            const float tDep = tremDepSm_.process() * ex;
            if (tremOn && tDep > 0.0f)
            {
                float m; // 0..1, 1 = full level
                if (p_.tremShape == 0) m = 0.5f + 0.5f * std::sin(kTwoPi * tremPhase_);
                else if (p_.tremShape == 1) m = tremPhase_ < 0.5f ? tremPhase_ * 2.0f : 2.0f - tremPhase_ * 2.0f;
                else
                {
                    // Repeat Perc: choppy gate, ~35% duty, fast but click-softened edges
                    const float edge = 0.04f;
                    const float ph = tremPhase_;
                    if (ph < edge) m = ph / edge;
                    else if (ph < 0.35f) m = 1.0f;
                    else if (ph < 0.35f + edge) m = 1.0f - (ph - 0.35f) / edge;
                    else m = 0.0f;
                }
                trem = 1.0f - tDep * (1.0f - m);
            }
            if (tremOn) { tremPhase_ += tremInc; if (tremPhase_ >= 1.0f) tremPhase_ -= 1.0f; }

            const float g = masterSm_.process() * trem * 1.1f;
            yL *= g; yR *= g;

            // DC blocker
            const float dL = yL - dcXL_ + 0.995f * dcYL_; dcXL_ = yL; dcYL_ = flushDenorm(dL);
            const float dR = yR - dcXR_ + 0.995f * dcYR_; dcXR_ = yR; dcYR_ = flushDenorm(dR);
            outL[i] = safety(dL);
            if (outR) outR[i] = safety(dR);
        }
    }

    static inline float safety(float y)
    {
        if (!std::isfinite(y)) return 0.0f;
        const float a = std::fabs(y);
        if (a <= 0.85f) return y;
        const float l = 0.85f + 0.15f * fastTanh((a - 0.85f) / 0.15f);
        return y < 0.0f ? -l : l;
    }

    // ---- per-tab reset ------------------------------------------------
    void resetToDefault(int idx)
    {
        set(idx, param(idx).def);
        hostDirty_[(size_t)idx].store(true, std::memory_order_release);
    }

    void resetTab(int button)
    {
        static const int tune[]  = { kRefPitch, kFineTune, kTemperament, kRootKey, kTemperBlend, kTranspose };
        static const int synth[] = { kH1, kH2, kH3, kH4, kH5, kSubWave, kCutoff, kResonance, kAttack, kDecay, kSustain, kRelease };
        static const int mix[]   = { kAddLevel, kSubLevel, kToneLayer, kToneMix, kFilterEnv, kKeytrack, kStereoSpread, kMaster, kExpression };
        static const int fx[]    = { kTremRate, kTremDepth, kTremShape, kChorusMix, kEchoTime, kEchoFdbk, kEchoMix, kPolyMono, kGlide, kBendRange, kVibRate, kVibDepth, kLeslie };
        const int* list = tune; int n = 6;
        if (button == kResetSynth) { list = synth; n = 12; }
        if (button == kResetMix)   { list = mix;   n = 9; }
        if (button == kResetFx)    { list = fx;    n = 13; }  // + Vib Rate, Vib Depth
        for (int i = 0; i < n; ++i) resetToDefault(list[i]);
        // The button stays On (red); its 150 ms hold timer returns it to Off later.
        // The block that applies the press is not counted, so the button is never turned Off
        // in the same block it was pressed, even if one block is longer than 150 ms.
        resetHold_[(size_t)(button - kResetTune)] = (int)std::lround(sr_ * 0.150);
        resetHoldFresh_[(size_t)(button - kResetTune)] = true;
    }

    void applyPendingResets()
    {
        for (int b = 0; b < 4; ++b)
            if (resetPending_[(size_t)b].exchange(false, std::memory_order_acq_rel))
                resetTab(kResetTune + b);
    }

    // Sample-counted hold. Called after rendering a block of n frames; the block in which the
    // button was pressed counts toward the 150 ms.
    void advanceResetHolds(int n)
    {
        for (int b = 0; b < 4; ++b)
        {
            if (resetHold_[(size_t)b] <= 0) continue;
            if (resetHoldFresh_[(size_t)b]) { resetHoldFresh_[(size_t)b] = false; continue; }
            resetHold_[(size_t)b] -= n;
            if (resetHold_[(size_t)b] <= 0)
            {
                resetHold_[(size_t)b] = 0;
                set(kResetTune + b, 0.0f);
                hostDirty_[(size_t)(kResetTune + b)].store(true, std::memory_order_release);
            }
        }
    }

    // Host notification from a non-audio thread (the SDK advises against audioMasterAutomate on the audio thread).
    void notifierLoop()
    {
        while (!quit_.load(std::memory_order_relaxed))
        {
            for (int i = 0; i < numParams() && i < kMaxTracked; ++i)
                if (hostDirty_[(size_t)i].exchange(false, std::memory_order_acq_rel))
                    notifyHostParameterChanged(i);
            // CC-driven knobs: coalesce rapid CC streams to about one host update per 20 ms per knob,
            // and always flush the final resting value (the dirty flag stays set until it has been sent).
            const auto now = std::chrono::steady_clock::now();
            for (int k = 0; k < 3; ++k)
            {
                if (!ccDirty_[(size_t)k].load(std::memory_order_acquire)) continue;
                if (now - ccLastSent_[(size_t)k] < std::chrono::milliseconds(20)) continue;
                ccDirty_[(size_t)k].store(false, std::memory_order_release);
                ccLastSent_[(size_t)k] = now;
                notifyHostParameterChanged(kCcParam[k]);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    // Set a knob from a MIDI CC (audio thread) and ask the background notifier to animate it on the host.
    void ccSetParam(int idx, float plain)
    {
        set(idx, plain);
        for (int k = 0; k < 3; ++k)
            if (kCcParam[k] == idx) ccDirty_[(size_t)k].store(true, std::memory_order_release);
    }

    // ---- Leslie rotary speaker -------------------------------------------------------------
    // Keeps the rotor phases moving while bypassed so engaging Leslie never jumps.
    void leslieAdvanceIdle()
    {
        hornPh_ += hornSpeed_ / sr_; if (hornPh_ >= 1.0f) hornPh_ -= 1.0f;
        drumPh_ += drumSpeed_ / sr_; if (drumPh_ >= 1.0f) drumPh_ -= 1.0f;
    }

    void leslieSample(float inL, float inR, float& outL, float& outR)
    {
        const float invSr = 1.0f / sr_;
        const float les = clamp(get(kLeslie) * 0.01f, 0.0f, 1.0f);
        // Target speeds: Leslie 1% = slow Chorale, 100% = fast Tremolo.
        const float hornFast = !rateIsOff(p_.vibRate) ? p_.vibRate : 6.5f;   // Same Off threshold as the display
        const float drumFast = 0.82f * hornFast;
        const float t = les > 0.0f ? clamp((les - 0.01f) / 0.99f, 0.0f, 1.0f) : 0.0f;
        const float hornTgt = les > 0.0f ? 0.8f + (hornFast - 0.8f) * t : hornSpeed_;
        const float drumTgt = les > 0.0f ? 0.7f + (drumFast - 0.7f) * t : drumSpeed_;
        // Motor inertia (one-pole): horn 1.2 s up / 1.8 s down, drum 2.0 s up / 2.6 s down.
        auto inertia = [&](float cur, float tgt, float up, float down) {
            const float tau = tgt > cur ? up : down;
            return cur + (tgt - cur) * (1.0f - std::exp(-invSr / tau));
        };
        hornSpeed_ = inertia(hornSpeed_, hornTgt, 1.2f, 1.8f);
        drumSpeed_ = inertia(drumSpeed_, drumTgt, 2.0f, 2.6f);

        // Modulation depth: 35% baseline at Vib Depth 0, up to 100% at Vib Depth 100.
        const float depth = 0.35f + 0.65f * clamp(p_.vibDepth * 0.01f, 0.0f, 1.0f);
        // Stereo mic offset: 0 at Spread 0, 120 degrees at Spread 100.
        const float micOff = clamp(p_.spread, 0.0f, 1.0f) * (120.0f / 360.0f);

        // 800 Hz Linkwitz-Riley crossover (two cascaded Butterworth SVFs per band), per channel.
        if (lesLpCtr_ <= 0)
        {
            lesLpCtr_ = 16;
            for (auto* f : {&xoLpL1_, &xoLpL2_, &xoLpR1_, &xoLpR2_}) f->set(800.0f, 0.7071f);
        }
        const float loL = xoLpL2_.process(xoLpL1_.process(inL, SVF::Mode::Lowpass), SVF::Mode::Lowpass);
        const float hiL = xoLpL2_.process(xoLpL1_.process(inL, SVF::Mode::Highpass), SVF::Mode::Highpass);
        const float loR = xoLpR2_.process(xoLpR1_.process(inR, SVF::Mode::Lowpass), SVF::Mode::Lowpass);
        const float hiR = xoLpR2_.process(xoLpR1_.process(inR, SVF::Mode::Highpass), SVF::Mode::Highpass);

        auto wrap = [](float x) { return x >= 1.0f ? x - 1.0f : x; };
        // Horn: Doppler (0.8..2.8 ms delay sweep), directional AM, brightness sweep.
        float hOut[2];
        const float hornIn[2] = { hiL, hiR };
        DelayBuf* hd[2] = { &lesHornL_, &lesHornR_ };
        SVF* hb[2] = { &hornLpL_, &hornLpR_ };
        for (int c = 0; c < 2; ++c)
        {
            const float ph = wrap(hornPh_ + (c == 1 ? micOff : 0.0f));
            const float face = std::cos(kTwoPi * ph);          // +1 facing the listener
            hd[c]->write(hornIn[c]);
            const float dly = (1.8f + 1.0f * depth * face) * 0.001f * sr_;
            float y = hd[c]->read(dly);
            // brightness: darker when facing away
            const float fc = 1800.0f * std::pow(2.0f, 3.0f * (0.5f + 0.5f * face));   // ~1.8 kHz .. ~14 kHz
            hb[c]->set(clamp(fc, 200.0f, 0.45f * sr_), 0.7071f);
            const float dark = hb[c]->process(y, SVF::Mode::Lowpass);
            const float brightMix = 0.5f + 0.5f * face;        // 1 facing, 0 away
            y = dark + (y - dark) * (1.0f - depth * (1.0f - brightMix));
            y *= 1.0f - 0.45f * depth * (0.5f - 0.5f * face);
            hOut[c] = y;
        }
        // Drum: gentler AM and subtle Doppler on the lows.
        float dOut[2];
        const float drumIn[2] = { loL, loR };
        DelayBuf* dd[2] = { &lesDrumL_, &lesDrumR_ };
        for (int c = 0; c < 2; ++c)
        {
            const float ph = wrap(drumPh_ + (c == 1 ? micOff * 0.5f : 0.0f));
            const float face = std::cos(kTwoPi * ph);
            dd[c]->write(drumIn[c]);
            const float dly = (1.6f + 0.3f * depth * face) * 0.001f * sr_;
            float y = dd[c]->read(dly);
            y *= 1.0f - 0.22f * depth * (0.5f - 0.5f * face);
            dOut[c] = y;
        }
        // LR4 crossover: the high band is polarity-inverted relative to the low band; flip it back to recombine.
        outL = dOut[0] - hOut[0];
        outR = dOut[1] - hOut[1];

        hornPh_ += hornSpeed_ * invSr; if (hornPh_ >= 1.0f) hornPh_ -= 1.0f;
        drumPh_ += drumSpeed_ * invSr; if (drumPh_ >= 1.0f) drumPh_ -= 1.0f;
        --lesLpCtr_;
    }

    static constexpr int kMaxTracked = 64;   // 44 parameters
    static constexpr int kCcParam[3] = { kLeslie, kExpression, kMaster };
    std::atomic<bool> ccDirty_[3] = {};
    std::chrono::steady_clock::time_point ccLastSent_[3] = {};
    std::atomic<bool> resetPending_[4] = {};
    int resetHold_[4] = {};            // Samples remaining of the 150 ms red flash
    bool resetHoldFresh_[4] = {};      // Set in the block that started the hold (that block is not counted)
    std::atomic<bool> stateLoaded_{false};
    std::atomic<bool> hostDirty_[kMaxTracked] = {};
    std::atomic<bool> quit_{false};
    std::thread notifier_;

    float sr_ = 44100.0f;
    Voice voices_[kMaxVoices];
    DelayBuf chL_, chR_, ecL_, ecR_;
    // Leslie
    DelayBuf lesHornL_, lesHornR_, lesDrumL_, lesDrumR_;
    SVF xoLpL1_, xoLpL2_, xoLpR1_, xoLpR2_, hornLpL_, hornLpR_;
    Smoother exprSm_, lesMixSm_;
    float hornPh_ = 0.0f, drumPh_ = 0.0f, hornSpeed_ = 0.8f, drumSpeed_ = 0.7f;
    int lesLpCtr_ = 0;
    Smoother addSm_, subSm_, toneSm_, masterSm_, chorusSm_, echoMixSm_, echoTimeSm_, tremDepSm_;
    int monoHeld_[kMaxMonoHeld] = {};
    int monoNumHeld_ = 0;
    bool sustainDown_ = false;
    bool monoGlideValid_ = false;
    double glideTargetLog_ = -1.0e9, glideStep_ = 0.0;
    float bend_ = 0.0f;
    uint32_t ageCtr_ = 0;
    int ctrlCtr_ = 0;
    float vibPhase_ = 0.0f, tremPhase_ = 0.0f, chorusPhase_ = 0.0f;
    float chimeDecay_ = 0.999f;
    float dcXL_ = 0, dcYL_ = 0, dcXR_ = 0, dcYR_ = 0;
};

MPC_PLUGIN_ENTRY(TemperSynth)
