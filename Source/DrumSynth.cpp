#include "DrumSynth.h"
#include <cmath>

namespace
{
    constexpr double twoPi = juce::MathConstants<double>::twoPi;
    using Layout = juce::AudioProcessorValueTreeState::ParameterLayout;

    constexpr const char* ids[] { "bd", "sd", "lt", "mt", "ht", "rs", "cp", "cb", "cy", "oh", "ch" };
    constexpr const char* names[] { "Kick", "Snare", "Low tom", "Mid tom", "Hi tom", "Rim shot", "Clap", "Cowbell",
                                    "Cymbal", "Open hat", "Closed hat" };
    constexpr const char* altNames[] { "", "", "Low conga", "Mid conga", "Hi conga", "Claves", "Maracas", "", "", "", "" };
    constexpr int notes[] { 36, 40, 45, 47, 50, 37, 39, 56, 51, 46, 42 };
    constexpr int gmNotes[] { 36, 38, 45, 47, 50, 37, 39, 51, 49, 46, 42 };

    bool hasTune (int v)  { return v <= DrumSynth::hiTom || v == DrumSynth::openHat || v == DrumSynth::closedHat; }
    // the Hybrid machine's knobs, as on its panel: Tune on the drums, ride and crash (and the hats, an addition); Decay on the
    // kick, toms and hats; Tone and Snappy on the snare; Attack on the kick
    bool hybridTune (int v)  { return v != DrumSynth::rim && v != DrumSynth::clap; }
    bool hybridDecay (int v) { return v == DrumSynth::kick || (v >= DrumSynth::lowTom && v <= DrumSynth::hiTom) || v >= DrumSynth::openHat; }
    bool hasTone (int v)  { return v == DrumSynth::kick || v == DrumSynth::snare || v >= DrumSynth::cymbal; }
    bool hasDecay (int v) { return v == DrumSynth::kick || v == DrumSynth::cymbal || v == DrumSynth::openHat; }

    juce::String pct (float v, int) { return juce::String (juce::roundToInt (v)) + "%"; }

    void addPct (Layout& l, const juce::String& id, const juce::String& name, float min, float def,
                 int version = 1)
    {
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, version }, "Drum " + name,
                                                             juce::NormalisableRange<float> (min, 100.0f), def,
                                                             juce::AudioParameterFloatAttributes().withLabel ("%")
                                                                 .withStringFromValueFunction (pct)));
    }

    void addBool (Layout& l, const juce::String& id, const juce::String& name, bool def)
    {
        l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, "Drum " + name, def));
    }
}

//==============================================================================
juce::String DrumSynth::voiceId (int v)    { return ids[juce::jlimit (0, numVoices - 1, v)]; }
bool DrumSynth::hasAltSound (int v) noexcept { return v >= lowTom && v <= clap; }
int DrumSynth::midiNote (int v, bool gm) noexcept
{
    return (gm ? gmNotes : notes)[juce::jlimit (0, numVoices - 1, v)];
}

juce::String DrumSynth::voiceName (int v, bool alt)
{
    v = juce::jlimit (0, numVoices - 1, v);
    return alt && hasAltSound (v) ? altNames[v] : names[v];
}

int DrumSynth::voiceForNote (int note, bool gm) noexcept
{
    const auto& map = gm ? gmNotes : notes;
    for (int v = 0; v < numVoices; ++v)
        if (map[v] == note) return v;
    return -1;
}

bool DrumSynth::isAlt (int v) const noexcept
{
    return ! isHybrid() && hasAltSound (v) && p.alt[v] != nullptr && p.alt[v]->load() > 0.5f;
}

juce::String DrumSynth::nameOn (int v, int machine) const
{
    v = juce::jlimit (0, numVoices - 1, v);
    if (machine == 1) return HybridDrums::name (v);
    return voiceName (v, hasAltSound (v) && p.alt[v] != nullptr && p.alt[v]->load() > 0.5f);
}

juce::String DrumSynth::nameOf (int v) const
{
    v = juce::jlimit (0, numVoices - 1, v);
    return isHybrid() ? juce::String (HybridDrums::name (v)) : voiceName (v, isAlt (v));
}

juce::String DrumSynth::hybridParamId (int v, const juce::String& knob)
{
    return juce::String ("drumh_") + ids[juce::jlimit (0, numVoices - 1, v)] + "_" + knob;
}

juce::String DrumSynth::hatDecayParamId (int v, bool hybrid)
{
    return (hybrid ? "drumh_" : "drum_") + voiceId (v) + "_decay_amount";
}

void DrumSynth::addParameters (Layout& l)
{
    for (int v = 0; v < numVoices; ++v)
    {
        const juce::String id = juce::String ("drum_") + ids[v] + "_";
        const juce::String n = names[v];
        addPct (l, id + "level", n + " Level", 0, v == cowbell ? 60.0f : 75.0f);
        if (hasTune (v))  addPct (l, id + "tune", n + " Tune", 0, 50);
        if (hasTone (v))  addPct (l, id + "tone", n + " Tone", 0, 50);
        if (hasDecay (v)) addPct (l, id + "decay", n + " Decay", 0, v == kick ? 50.0f : 40.0f);
        if (hasAltSound (v))
            addBool (l, id + "alt", n + (v == rim ? " Claves" : v == clap ? " Maracas" : " Conga"), false);
        addBool (l, id + "send", n + " FX Send", false);
    }
    addPct (l, "drum_sd_snappy", "Snare Snappy", 0, 50);
    addPct (l, "drum_cp_length", "Clap Length", 0, 40);
    addPct (l, "drum_accent", "Accent", 0, 50);
    l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "drum_volume", 1 }, "Drum Volume",
                                                         juce::NormalisableRange<float> (-60.0f, 6.0f), 0.0f,
                                                         juce::AudioParameterFloatAttributes().withLabel ("dB")
                                                             .withStringFromValueFunction ([] (float v, int)
                                                             { return v <= -59.95f ? juce::String ("-inf dB") : juce::String (v, 1) + " dB"; })));

    auto bip = [] (float v, int) { const int a = juce::roundToInt (v); return (a > 0 ? "+" : "") + juce::String (a); };
    l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "drum_wd_attack", 1 }, "Drum WD Attack",
                                                         juce::NormalisableRange<float> (-100.0f, 100.0f), 0.0f,
                                                         juce::AudioParameterFloatAttributes().withStringFromValueFunction (bip)));
    l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "drum_wd_sustain", 1 }, "Drum WD Sustain",
                                                         juce::NormalisableRange<float> (-100.0f, 100.0f), 0.0f,
                                                         juce::AudioParameterFloatAttributes().withStringFromValueFunction (bip)));
    addBool (l, "drum_flt_on", "Filter On", false);
    addBool (l, "drum_flt_hp", "Filter HPF", false);
    juce::NormalisableRange<float> cut (20.0f, 20000.0f);
    cut.setSkewForCentre (1000.0f);
    l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "drum_flt_cutoff", 1 }, "Drum Filter Cutoff", cut, 2000.0f,
                                                         juce::AudioParameterFloatAttributes().withLabel ("Hz")
                                                             .withStringFromValueFunction ([] (float v, int)
                                                             { return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " kHz" : juce::String (v, 0) + " Hz"; })));
    addPct (l, "drum_flt_reso", "Filter Resonance", 0, 20);
    addBool (l, "drum_flt_auto", "Filter Automation", true);

    // the Hybrid machine
    addBool (l, "drum_hybrid", "Machine Hybrid", false);
    for (int v = 0; v < numVoices; ++v)
    {
        const juce::String n = juce::String ("Hybrid ") + HybridDrums::name (v);
        addPct (l, hybridParamId (v, "level"), n + " Level", 0, 75);
        if (hybridTune (v))  addPct (l, hybridParamId (v, "tune"), n + " Tune", 0, 50);
        if (hybridDecay (v)) addPct (l, hybridParamId (v, "decay"), n + " Decay", 0, 50);
    }
    addPct (l, hybridParamId (kick, "attack"), "Hybrid Kick Attack", 0, 50);
    addPct (l, hybridParamId (snare, "tone"), "Hybrid Snare Tone", 0, 50);
    addPct (l, hybridParamId (snare, "snappy"), "Hybrid Snare Snappy", 0, 50);
    addBool (l, "drum_gm_midi_map", "GM MIDI Map", false);

    // Keep the circuit decay parameters for saved projects, automation and calibration.
    for (int machine = 0; machine < 2; ++machine)
        for (int v : { openHat, closedHat })
            addPct (l, hatDecayParamId (v, machine != 0),
                    (machine != 0 ? "Hybrid " : "") + voiceName (v) + " Decay Amount", 0, 100, 2);
}

void DrumSynth::attach (juce::AudioProcessorValueTreeState& s)
{
    for (int v = 0; v < numVoices; ++v)
    {
        const juce::String id = juce::String ("drum_") + ids[v] + "_";
        p.level[v] = s.getRawParameterValue (id + "level");
        p.tune[v]  = s.getRawParameterValue (id + "tune");
        p.tone[v]  = s.getRawParameterValue (id + "tone");
        p.decay[v] = s.getRawParameterValue (id + "decay");
        p.alt[v]   = s.getRawParameterValue (id + "alt");
        p.send[v]  = s.getRawParameterValue (id + "send");
    }
    p.snappy = s.getRawParameterValue ("drum_sd_snappy");
    p.clapLength = s.getRawParameterValue ("drum_cp_length");
    p.accent = s.getRawParameterValue ("drum_accent");
    p.volume = s.getRawParameterValue ("drum_volume");
    p.wdAttack = s.getRawParameterValue ("drum_wd_attack");
    p.wdSustain = s.getRawParameterValue ("drum_wd_sustain");
    p.fltOn = s.getRawParameterValue ("drum_flt_on");
    p.fltHp = s.getRawParameterValue ("drum_flt_hp");
    p.fltCutoff = s.getRawParameterValue ("drum_flt_cutoff");
    p.fltReso = s.getRawParameterValue ("drum_flt_reso");
    p.hybrid = s.getRawParameterValue ("drum_hybrid");
    p.gmMidiMap = s.getRawParameterValue ("drum_gm_midi_map");
    for (int v = 0; v < numVoices; ++v)
    {
        p.hLevel[v] = s.getRawParameterValue (hybridParamId (v, "level"));
        p.hTune[v]  = s.getRawParameterValue (hybridParamId (v, "tune"));
        p.hDecay[v] = s.getRawParameterValue (hybridParamId (v, "decay"));
    }
    p.hAttack = s.getRawParameterValue (hybridParamId (kick, "attack"));
    p.hTone = s.getRawParameterValue (hybridParamId (snare, "tone"));
    p.hSnappy = s.getRawParameterValue (hybridParamId (snare, "snappy"));
    for (int machine = 0; machine < 2; ++machine)
        for (int v : { openHat, closedHat })
            p.hatDecay[machine][v - openHat] = s.getRawParameterValue (hatDecayParamId (v, machine != 0));
}

//==============================================================================
// Circuit building blocks. Parts values are from the TR-808 service manual (June 1981), voice
// schematics on pages 9 and 13, using the production values where the manual marks a change.
namespace
{
    constexpr double pi = juce::MathConstants<double>::pi;
    constexpr double vNormal = 4.0;          // trigger pulse, volts: 4 V for a normal hit ...
    constexpr double vAccentRange = 10.0;    // ... up to 14 V with Accent all the way up
    constexpr double pulseLength = 0.001;    // the common trigger is 1 ms long

    using Coefs = std::array<double, 5>;

    /** Multiplier per sample for a decay with time constant `tau`. */
    inline double decayPerSample (double tau, double fs) { return std::exp (-1.0 / juce::jmax (1.0, tau * fs)); }

    /** Time constant for a fall of 20 dB (to 1/10, as the manual measures decay) in `seconds`. */
    inline double tauFor20dB (double seconds) { return seconds / std::log (10.0); }

    /** The manual gives short / mid / long decays for a knob's ends and middle: pass through all three. */
    inline double knob3 (double k, double atMin, double atMid, double atMax)
    {
        return k < 0.5 ? atMin * std::pow (atMid / atMin, k * 2.0) : atMid * std::pow (atMax / atMid, (k - 0.5) * 2.0);
    }

    inline double softplus (double z) { return z > 30.0 ? z : std::log1p (std::exp (z)); }

    /** PolyBLEP correction so the square oscillators don't alias. */
    inline double blep (double t, double dt)
    {
        if (t < dt)       { t /= dt;            return t + t - t * t - 1.0; }
        if (t > 1.0 - dt) { t = (t - 1.0) / dt; return t * t + t + t + 1.0; }
        return 0.0;
    }
    inline double square (double ph, double dt)
    {
        double ph2 = ph + 0.5;
        if (ph2 >= 1.0) ph2 -= 1.0;
        return (ph < 0.5 ? 1.0 : -1.0) + blep (ph, dt) - blep (ph2, dt);
    }

    /** The bridged-T resonator every drum here is built on: an op-amp with C1 from its - input to
        the middle node, C2 from the middle node to the output, Rf from the output back to the -
        input, Ra from the middle node to ground and (if Rx > 0) Rx bringing the inverted output
        back into the middle node, which makes it ring longer. The pulse goes in on the + input. */
    template <typename F>
    void designCore (F& f, double Ra, double Rf, double C1, double C2, double Rx, double fs)
    {
        const double Gx = Rx > 0.0 ? 1.0 / Rx : 0.0, G = 1.0 / Ra + Gx;
        const double a2 = Rf * C1 * C2;
        f.design ({ G, (C1 + C2) + G * Rf * C1, a2, 0, 0 }, { G, C1 + C2 - Gx * Rf * C1, a2, 0, 0 }, 2, fs,
                  std::sqrt (G / a2) / twoPi);
    }

    template <typename F> void highPass1 (F& f, double R, double C, double fs) { f.design ({ 0, R * C, 0, 0, 0 }, { 1, R * C, 0, 0, 0 }, 1, fs); }
    template <typename F> void lowPass1 (F& f, double R, double C, double fs)  { f.design ({ 1, 0, 0, 0, 0 }, { 1, R * C, 0, 0, 0 }, 1, fs); }

    /** Sallen-Key high-pass: two equal capacitors C, R1 from their join to the output, R2 from
        the amplifier's input to ground, amplifier gain K. */
    template <typename F> void sallenKeyHighPass (F& f, double C, double R1, double R2, double K, double fs)
    {
        f.design ({ 0, 0, K, 0, 0 }, { 1.0 / (R1 * R2 * C * C), 2.0 / (R2 * C) + (1.0 - K) / (R1 * C), 1, 0, 0 }, 2, fs,
                  1.0 / (twoPi * C * std::sqrt (R1 * R2)));
    }

    /** An inverting stage with R + C in series at its input and R || C in its feedback, as on
        the hi-hat and cymbal outputs: a broad band-pass. */
    template <typename F> void outputStage (F& f, double Rin, double Cin, double Rfb, double Cfb, double fs)
    {
        f.design ({ 0, Rfb * Cin, 0, 0, 0 }, { 1, Rfb * Cfb + Rin * Cin, Rfb * Cfb * Rin * Cin, 0, 0 }, 2, fs);
    }

    // Voice levels: each voice's height in volts peak-to-peak at its output with the level knob
    // up, from the manual's voice checking table (normal hit, and with Accent at max).
    // Index: the 11 voices, then the second sounds (low / mid / hi conga, claves, maracas).
    // The table's clap figures (6 normal, 2 accent) are read the other way round: every other
    // voice gets louder with accent.
    constexpr double tableVpp[16]    { 3.5, 3.0, 3.5, 3.0, 3.5, 3.0, 2.0, 3.5, 3.5, 3.5, 3.0,   3.5, 3.0, 3.5, 2.5, 3.0 };
    constexpr double tableAccent[16] { 10,  10,  12,  11,  12,  10,  6,   12,  7,   7,   6,     12,  10,  12,  8,   5   };
    // What each model puts out (peak, in its own units) for a normal hit with the knobs at their
    // defaults; measured, so every voice can be scaled to the table above.
    constexpr double modelPeak[16]   { 3.7756, 1.7113, 1.4924, 1.1608, 1.6039, 8.9120, 0.4634, 2.4393, 0.012483, 6.7096, 2.9233,
                                       1.8476, 1.1823, 1.9765, 6.0136, 1.2508 };
    // Overall: a normal kick with its level at the default 75% peaks at 0.62 (about -4 dBFS).
    constexpr double fullScalePerVolt = 0.62 / 1.75;
    // Snare: how much the noise VCA passes (Snappy at 50% puts the noise level with the drums).
    constexpr double snareNoise = 1.6;
    // Cymbal, open hat, closed hat: the six oscillators beat against each other, so the sound
    // swells and dips; these stretch the envelopes so the decay you'd read off a scope (as the
    // manual does) comes out at the table's times.
    // Rim shot: how strongly the 455 Hz drum (IC21) comes through. The parts as read (R318 220k
    // against R320 22k) would leave it ~30 dB under the 1.7 kHz one, but the manual lists both
    // frequencies and a 10 ms decay, which needs it clearly there.
    constexpr double rimLow = 0.3;
    constexpr double metalTime[3] { 1.33, 1.18, 1.42 };

    inline int soundIndex (int v, bool alt) { return alt && v >= DrumSynth::lowTom && v <= DrumSynth::clap ? 11 + (v - DrumSynth::lowTom) : v; }
}

void DrumSynth::Analog::design (const Coefs& num, const Coefs& den, int order, double fs, double warpHz) noexcept
{
    n = juce::jlimit (0, 4, order);
    const double K = warpHz > 0.0 && warpHz < fs * 0.45 ? twoPi * warpHz / std::tan (pi * warpHz / fs) : 2.0 * fs;
    double B[5] {}, A[5] {};
    for (int k = 0; k <= n; ++k)
    {
        // s^k  ->  K^k (1 - 1/z)^k (1 + 1/z)^(n - k)
        double poly[6] { 1.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
        int deg = 0;
        for (int i = 0; i < k; ++i, ++deg)
            for (int j = deg + 1; j > 0; --j) poly[j] -= poly[j - 1];
        for (int i = k; i < n; ++i, ++deg)
            for (int j = deg + 1; j > 0; --j) poly[j] += poly[j - 1];
        const double Kk = std::pow (K, (double) k);
        for (int j = 0; j <= n; ++j)
        {
            B[j] += num[(size_t) k] * Kk * poly[j];
            A[j] += den[(size_t) k] * Kk * poly[j];
        }
    }
    for (int j = 0; j < 5; ++j)
    {
        b[j] = j <= n ? B[j] / A[0] : 0.0;
        a[j] = j <= n ? A[j] / A[0] : 0.0;
    }
}

void DrumSynth::PulseIn::set (double tauSeconds, double divider, bool diode, double fs) noexcept
{
    ratio = divider;
    clamp = diode;
    sampleOverTau = tauSeconds > 0.0 ? 1.0 / (fs * tauSeconds) : 0.0;
    if (sampleOverTau > 0.0)
    {
        k = std::exp (-sampleOverTau);
        mean = (1.0 - k) / sampleOverTau;  // keep the area of short spikes
    }
}

double DrumSynth::PulseIn::step (double vt) noexcept
{
    if (sampleOverTau <= 0.0) return vt * ratio;
    return integrate (vt, k, mean);
}

double DrumSynth::PulseIn::integrate (double vt, double decay, double average) noexcept
{
    double vx = vt - vc;                                   // the far side of the coupling capacitor
    if (clamp && vx < -0.6) { vx = -0.6; vc = vt + 0.6; }  // its diode stops it going below -0.6 V
    const double out = vx * average;
    vc = vt + (vc - vt) * decay;
    return out * ratio;
}

double DrumSynth::PulseIn::stepPulse (double vt, double highFraction) noexcept
{
    if (highFraction <= 0.0) return step (0.0);
    if (highFraction >= 1.0) return step (vt);
    if (sampleOverTau <= 0.0) return vt * highFraction * ratio;
    const double high = highFraction * sampleOverTau;
    const double low = (1.0 - highFraction) * sampleOverTau;
    const double highMean = integrate (vt, std::exp (-high), -std::expm1 (-high) / sampleOverTau);
    return highMean + integrate (0.0, std::exp (-low), -std::expm1 (-low) / sampleOverTau);
}

void DrumSynth::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 44100.0;
    kickSteps = juce::jmax (1, (int) std::ceil (sr / 200000.0));
    hybridDrums.prepare (sr);
    reset();
}

void DrumSynth::reset()
{
    for (auto& v : vs) v = VoiceState{};
    for (auto& tails : hatTails) tails.fill (HatTail {});
    bus = FxBus{};
    hybridBus = FxBus{};
    for (auto& b : voiceBus) b = FxBus{};
    for (auto& b : hybridVoiceBus) b = FxBus{};
    hybridDrums.reset();
    metalPh = {};
    designMetal();
}

// bridged-T band-pass in an inverting amp's feedback (see designMetal)
void DrumSynth::designBand (Analog& f, double Cin, double Rin, double C, double Rleg, double Rfb, double fs)
{
    const double A1 = Rleg * 2.0 * C, A2 = Rfb * Rleg * C * C, T = Rin * Cin;
    f.design ({ 0, -Cin * Rfb, -Cin * Rfb * A1, 0, 0 }, { 1, A1 + T, A2 + T * A1, T * A2, 0 }, 3, fs,
              1.0 / (twoPi * C * std::sqrt (Rleg * Rfb)));
}

void DrumSynth::designBandHigh (Analog& f, double pitch) const
{
    // the high band; `pitch` scales its capacitors (pitch 2 = an octave up)
    designBand (f, 0.001e-6 / pitch, 22e3, 0.0033e-6 / pitch, 560.0, 82e3, sr * metalOver);
}

void DrumSynth::designMetal()
{
    // The six oscillators are mixed and split into two bands by bridged-T band-pass filters
    // (IC3): an inverting amp with C + R in at its input and the bridged-T in its feedback.
    //   high band: C11 .001, R55 22k in; C15 = C16 .0033, R58 560, R59 82k   (~7.1 kHz, Q 6)
    //   low band:  C10 .0033, R52 33k in; C13 = C14 .0068, R56 560, R57 82k  (~3.5 kHz, Q 6)
    metalOver = juce::jmax (1, (int) std::lround (176400.0 / sr));
    const double fsMetal = sr * metalOver;
    designBandHigh (bandHigh, 1.0);
    designBand (bandLow, 0.0033e-6, 33e3, 0.0068e-6, 560.0, 82e3, fsMetal);

    // 4th-order Butterworth low-pass at 22 kHz: brings the metal bands down to the host rate,
    // and keeps the noise to the audible band above 48 kHz
    bandLimit = sr > 50000.0;
    const double w = twoPi * 22000.0;
    for (int i = 0; i < 2; ++i)
    {
        const double q = i == 0 ? 0.7654 : 1.8478;
        const Coefs num { 1, 0, 0, 0, 0 }, den { 1, q / w, 1.0 / (w * w), 0, 0 };
        noiseLp[i].design (num, den, 2, sr, 22000.0);
        decimate[i].design (num, den, 2, fsMetal, 22000.0);
    }
}

float DrumSynth::noise() noexcept
{
    seed = seed * 1664525u + 1013904223u;
    return (float) (int32_t) seed * (1.0f / 2147483648.0f);
}

//==============================================================================
void DrumSynth::HatTail::start (double amount, double sampleRate) noexcept
{
    // Leave the attack intact. At minimum, the extra envelope falls 20 dB every 5 ms.
    const double shorten = 1.0 - amount;
    multiplier = (float) std::exp (-std::log (10.0) * shorten * shorten / (0.005 * sampleRate));
    gain = 1.0f;
    attackSamples = (int) std::round (0.002 * sampleRate);
}

float DrumSynth::HatTail::apply (float sample) noexcept
{
    if (multiplier == 1.0f) return sample;
    if (attackSamples > 0)
        --attackSamples;
    else
        gain = gain > 1.0e-6f ? gain * multiplier : 0.0f;

    return sample * gain;
}

DrumSynth::VoiceSettings DrumSynth::voiceSettings (int v, bool hybrid) const noexcept
{
    VoiceSettings settings;
    settings.level = param (hybrid ? p.hLevel[v] : p.level[v], settings.level);
    settings.tune = param (hybrid ? p.hTune[v] : p.tune[v], settings.tune);
    settings.tone = param (hybrid ? p.hTone : p.tone[v], settings.tone);
    settings.decay = param (hybrid ? p.hDecay[v] : p.decay[v], settings.decay);
    if (isHat (v))
        settings.hatDecay = param (p.hatDecay[hybrid ? 1 : 0][v - openHat], settings.hatDecay);
    settings.snappy = param (hybrid ? p.hSnappy : p.snappy, settings.snappy);
    settings.attack = param (p.hAttack, settings.attack);
    settings.length = param (p.clapLength, settings.length);
    settings.alt = ! hybrid && param (p.alt[v], 0.0f) > 0.5f;
    return settings;
}

DrumSynth::Kit DrumSynth::captureKit (int machine) const noexcept
{
    Kit kit;
    kit.hybrid = machine < 0 ? isHybrid() : machine == 1;
    kit.accent = param (p.accent, kit.accent);
    for (int v = 0; v < numVoices; ++v)
        kit.voices[(size_t) v] = voiceSettings (v, kit.hybrid);
    return kit;
}

void DrumSynth::Kit::applyTo (juce::AudioProcessorValueTreeState& state) const
{
    const auto set = [&state] (const juce::String& id, float value)
    {
        if (auto* parameter = state.getParameter (id))
        {
            const float normalized = parameter->convertTo0to1 (value);
            if (normalized != parameter->getValue())
                parameter->setValueNotifyingHost (normalized);
        }
    };

    for (int v = 0; v < numVoices; ++v)
    {
        const auto& voice = voices[(size_t) v];
        const auto id = [this, v] (const juce::String& control)
        {
            return hybrid ? hybridParamId (v, control) : "drum_" + voiceId (v) + "_" + control;
        };
        set (id ("level"), voice.level);
        set (id ("tune"), voice.tune);
        set (id ("tone"), voice.tone);
        set (id ("decay"), voice.decay);
        if (isHat (v)) set (hatDecayParamId (v, hybrid), voice.hatDecay);
        if (! hybrid && hasAltSound (v)) set (id ("alt"), voice.alt ? 1.0f : 0.0f);
    }
    set ("drum_accent", accent);
    set (hybrid ? hybridParamId (snare, "snappy") : "drum_sd_snappy", voices[snare].snappy);
    if (hybrid) set (hybridParamId (kick, "attack"), voices[kick].attack);
    else        set ("drum_cp_length", voices[clap].length);
    set ("drum_hybrid", hybrid ? 1.0f : 0.0f);
}

namespace
{
    const std::pair<const char*, float DrumSynth::VoiceSettings::*> kitProperties[] {
        { "level", &DrumSynth::VoiceSettings::level }, { "tune", &DrumSynth::VoiceSettings::tune },
        { "tone", &DrumSynth::VoiceSettings::tone }, { "decay", &DrumSynth::VoiceSettings::decay },
        { "hatDecay", &DrumSynth::VoiceSettings::hatDecay }, { "snappy", &DrumSynth::VoiceSettings::snappy },
        { "attack", &DrumSynth::VoiceSettings::attack }, { "length", &DrumSynth::VoiceSettings::length }
    };

    float kitValue (const juce::ValueTree& tree, const char* name, float fallback)
    {
        const auto value = (float) tree.getProperty (name, fallback);
        return std::isfinite (value) ? juce::jlimit (0.0f, 100.0f, value) : fallback;
    }
}

juce::ValueTree DrumSynth::Kit::toTree() const
{
    juce::ValueTree tree ("DRUM_KIT");
    tree.setProperty ("hybrid", hybrid, nullptr);
    tree.setProperty ("accent", accent, nullptr);
    for (int v = 0; v < numVoices; ++v)
    {
        juce::ValueTree voice ("VOICE");
        voice.setProperty ("index", v, nullptr);
        const auto& settings = voices[(size_t) v];
        for (const auto& [name, member] : kitProperties)
            voice.setProperty (name, settings.*member, nullptr);
        if (settings.alt) voice.setProperty ("alt", true, nullptr);
        tree.appendChild (voice, nullptr);
    }
    return tree;
}

DrumSynth::Kit DrumSynth::Kit::fromTree (const juce::ValueTree& tree)
{
    Kit kit;
    kit.hybrid = (bool) tree.getProperty ("hybrid", false);
    kit.accent = kitValue (tree, "accent", kit.accent);
    for (const auto& voice : tree)
    {
        const int v = (int) voice.getProperty ("index", -1);
        if (! voice.hasType ("VOICE") || v < 0 || v >= numVoices) continue;
        auto& settings = kit.voices[(size_t) v];
        for (const auto& [name, member] : kitProperties)
            settings.*member = kitValue (voice, name, settings.*member);
        settings.alt = (bool) voice.getProperty ("alt", false);
    }
    return kit;
}

void DrumSynth::trigger (int v, bool accent, float gain, const Kit* savedKit, int machine)
{
    if (v < 0 || v >= numVoices) return;
    auto& s = vs[(size_t) v];
    if (machine >= 0 && savedKit != nullptr && savedKit->hybrid != (machine == 1)) savedKit = nullptr;
    const bool hybrid = machine >= 0 ? machine == 1 : savedKit != nullptr ? savedKit->hybrid : isHybrid();
    const double accentAmt = (savedKit != nullptr ? savedKit->accent : param (p.accent, 50.0f)) / 100.0;
    const auto settings = savedKit != nullptr ? savedKit->voices[(size_t) v] : voiceSettings (v, hybrid);
    if (isHat (v))
    {
        const size_t machine = hybrid ? 1 : 0, hat = (size_t) (v - openHat);
        hatTails[machine][hat].start (settings.hatDecay / 100.0, sr);
    }
    const double tune = settings.tune / 100.0;
    const double decay = settings.decay / 100.0;
    const double tone = settings.tone / 100.0;
    if (hybrid)
    {
        // A voice from the other machine can still ring while this hit plays.
        HybridDrums::Knobs k;
        k.tune = tune;
        k.decay = decay;
        k.tone = tone;
        k.snappy = settings.snappy / 100.0;
        k.attack = settings.attack / 100.0;
        hybridDrums.trigger (v, accent, accentAmt, (float) (settings.level / 75.0 * gain), k);
        ++hits[(size_t) v];
        return;
    }
    const double level = settings.level / 100.0;

    // The filters keep ringing from the last hit (as the circuit does); only the timing restarts.
    s.active = true;
    s.alt = settings.alt;
    s.hasSavedSettings = savedKit != nullptr;
    s.savedTone = settings.tone;
    s.savedSnappy = settings.snappy;
    s.savedClapLength = settings.length;
    s.t = 0.0;
    s.vTrig = vNormal + (accent ? vAccentRange * accentAmt : 0.0);
    ++hits[(size_t) v];

    const int si = soundIndex (v, s.alt);
    // Voices whose trigger circuit is modelled get louder with accent by themselves (a taller
    // pulse). The others follow the manual's normal / accent heights.
    double accentGain = 1.0;
    auto tableAccentGain = [&] { return accent ? 1.0 + accentAmt * (tableAccent[si] / tableVpp[si] - 1.0) : 1.0; };

    switch (v)
    {
        case kick:
        {
            // Tune isn't on the original: it scales C41 and C42 together (pitch +-0.45 octave), 50% = stock.
            s.capScale = std::pow (2.0, -(tune - 0.5) * 0.9);
            // VR6 decay (500k). Its ends and middle are set so the decay lands on the manual's
            // 50 / 300 / 800 ms (to -20 dB): 40k / 286k / 472k in this circuit.
            s.decayR = knob3 (decay, 40.0e3, 286.0e3, 472.0e3);
            // Tone: R171 220 + (R172 10k || VR5 10k reverse-log) into C45 .1  (~300 Hz .. 7 kHz low-pass)
            const double vr5 = 10.0e3 * std::pow (1.0 - tone, 2.0);
            const double req = 220.0 + (vr5 * 10.0e3) / (vr5 + 10.0e3 + 1.0e-9);
            s.lpA = 1.0 - std::exp (-1.0 / (sr * req * 0.1e-6));
            highPass1 (s.post1, 182.0e3, 0.47e-6, sr);    // C49 / R176 + R177 at the output
            break;
        }
        case snare:
        {
            // Two bridged-Ts on IC14: C58 .056 (production; .027 early), C59 .027, R196 680, R197 820k (~173 Hz)
            // and C60 .0068, C61 .015 (production; .0068 early), R195 2.2k, R198 1M (~336 Hz).
            // Tune isn't on the original: it scales the four capacitors, 50% = stock.
            const double c = std::pow (2.0, -(tune - 0.5) * 0.7);
            designCore (s.core1, 680.0, 820e3, 0.056e-6 * c, 0.027e-6 * c, 0.0, sr);
            designCore (s.core2, 2.2e3, 1.0e6, 0.0068e-6 * c, 0.015e-6 * c, 0.0, sr);
            s.in1.set (0.0068e-6 * 100.68e3, 680.0 / 100.68e3, false, sr);   // C57, R189 100k, R190 680
            s.in2.set (0.047e-6 * 10.22e3, 220.0 / 10.22e3, false, sr);      // C63, R191 10k, R192 220
            // Snappy: white noise -> VCA (Q48) -> Sallen-Key high-pass C66 = C67 .0018, R201 22k, R202 47k
            // (~2.8 kHz) -> C69 .01 / R203 22k (~720 Hz) -> R205 27k into the mix.
            sallenKeyHighPass (s.post1, 0.0018e-6, 22e3, 47e3, 1.0, sr);
            highPass1 (s.post2, 22e3, 0.01e-6, sr);
            s.env1 = 1.0;
            s.c1 = decayPerSample (0.032, sr);
            break;
        }
        case lowTom: case midTom: case hiTom:
        {
            // Bridged-T with R820k from the inverted output back into its middle node. The tom /
            // conga switch adds capacitance across C2 and changes the input divider.
            // Tuning is the 500-ohm pot in series with the 1k leg resistor (the table's low / high).
            // (The germanium diodes across the leg only conduct far above these levels.)
            struct Parts { double C1, C2, C2tom, Cin, Rin, Rsh, RshConga; };
            static constexpr Parts parts[]
            {
                { 0.056e-6, 0.012e-6, 0.047e-6,              0.0068e-6, 22e3, 4.7e3, 1.5e3 },  // LT: C76, C78, +C77; C73, R226, R225 (|| R224)
                { 0.027e-6, 0.012e-6, 0.027e-6 + 0.0082e-6, 0.0027e-6, 22e3, 6.8e3, 2.2e3 },  // MT: C90, C92, +C91 +C89; C86, R255, R254 (|| R253)
                { 0.027e-6, 0.0056e-6, 0.022e-6,             0.0027e-6, 22e3, 5.6e3, 1.5e3 },  // HT: C103, C105, +C104; C99, R282, R281 (|| R280)
            };
            const auto& q = parts[v - lowTom];
            const double leg = 1.0e3 + 500.0 * (1.0 - tune);
            designCore (s.core1, leg, 820e3, q.C1, q.C2 + (s.alt ? 0.0 : q.C2tom), 820e3, sr);
            const double rsh = s.alt ? q.Rsh * q.RshConga / (q.Rsh + q.RshConga) : q.Rsh;
            s.in1.set (q.Cin * (q.Rin + rsh), rsh / (q.Rin + rsh), true, sr);
            highPass1 (s.post1, 100e3, 0.047e-6, sr);    // R233 100k / C81 .047 into the level amp
            // Toms only: a click of pink noise (Q52), C74 .047 / R223 22k and R222 22k / C75 .018.
            highPass1 (s.post2, 22e3, 0.047e-6, sr);
            lowPass1 (s.post3, 22e3, 0.018e-6, sr);
            break;
        }
        case rim:
        {
            // IC20: C119 = C117 .0022, R312 1k, R308 820k (claves, ~2.5 kHz). For the rim shot SW11
            // puts C118 .0022 across C117 (~1.8 kHz); for the claves it brings the inverted output
            // back through R313 390k, which on paper would just tip it into oscillation: here the
            // feedback is set so it rings for the manual's 25 ms.
            if (s.alt) designCore (s.core1, 1.0e3, 820e3, 0.0022e-6, 0.0022e-6, 492e3, sr);
            else       designCore (s.core1, 1.0e3, 820e3, 0.0022e-6, 0.0044e-6, 0.0, sr);
            s.in1.set (0.001e-6 * 14.55e3, 10.0 / 43.0, true, sr);           // C114 .001, D64, R310 33k / R311 10k
            // IC21: C116 = C115 .0047, R315 5.6k, R316 1M (~450 Hz), rim shot only
            designCore (s.core2, 5.6e3, 1.0e6, 0.0047e-6, 0.0047e-6, 0.0, sr);
            s.in2.set (0.01e-6 * 36.3e3, 10.0 / 57.0, true, sr);             // C111 .01, D62, R301 47k / R302 10k
            // Out through C125 .01 into R326 10k (rim shot) or R319 220k + R326 (claves), then IC19
            // with R330 470k || C153 22p.
            highPass1 (s.post1, s.alt ? 230e3 : 10e3, 0.01e-6, sr);
            lowPass1 (s.post2, 470e3, 22e-12, sr);
            break;
        }
        case clap:
            accentGain = tableAccentGain();
            if (s.alt)
            {
                // Maracas: white noise -> VCA -> C131 .01 / R338 15k -> Sallen-Key high-pass
                // C132 = C133 .001, R339 3.3k, R340 68k (~10.6 kHz, peaky)
                highPass1 (s.post1, 15e3, 0.01e-6, sr);
                sallenKeyHighPass (s.post2, 0.001e-6, 3.3e3, 68e3, 1.0, sr);
            }
            else
            {
                // Hand clap: white noise -> band-pass (IC21) R332 27k in, R333 10k, C128 = C129 .0047,
                // R334 100k (~1.25 kHz, Q 1.85) -> the sawtooth (three claps) and reverb envelopes.
                const double R1 = 27e3, R2 = 10e3, R3 = 100e3, C = 0.0047e-6;
                s.post1.design ({ 0, -R3 * C / R1, 0, 0, 0 }, { 1.0 / R1 + 1.0 / R2, 2.0 * C, R3 * C * C, 0, 0 }, 2, sr,
                                std::sqrt ((1.0 / R1 + 1.0 / R2) / (R3 * C * C)) / twoPi);
            }
            break;
        case cowbell:
        {
            // The 540 and 800 Hz oscillators (shared with the cymbal) through VCAs Q15 / Q14 into the
            // band-pass on IC2: each in through R26 / R27 10k + C30 / C31 .0022, R24 2.2k, C29 .0033,
            // C28 .01, R25 470k (peak ~875 Hz). Then C76 .022 / R117 22k.
            accentGain = tableAccentGain();
            const double R = 10e3, C = 0.0022e-6, G24 = 1.0 / 2.2e3, C28 = 0.01e-6, C29 = 0.0033e-6, R25 = 470e3;
            const double A = C28 * C29 * R25;
            s.post1.design ({ 0, 0, -C * C28 * R25, 0, 0 },
                            { G24, C28 + C29 + G24 * R * C + 2.0 * C, A + (C28 + C29) * R * C, A * R * C, 0 }, 3, sr, 875.0);
            highPass1 (s.post2, 22e3, 0.022e-6, sr);
            // Envelope: C9 .47 shares its charge with C34 1u through R82 33k (a quick drop), then the
            // rest dies away: 50 ms to -20 dB.
            s.env1 = 0.68; s.c1 = decayPerSample (0.0105, sr);
            s.env2 = 0.32; s.c2 = decayPerSample (0.0408, sr);
            break;
        }
        case cymbal:
        {
            accentGain = tableAccentGain();
            const double fm = sr * metalOver;
            s.metalGateSamples = pulseLength * fm;
            // Three paths, mixed by the Tone pot (VR4 20k, wiper to ground):
            //  A: high band -> VCA Q16 -> C49 .0033, R106 6.8k, C53 = C54 .001, R108 = R109 18k, IC5 gain 1 + 39k/22k
            //  B: high band -> VCA Q17 -> C51 = C52 .001, R107 = R113 18k, IC5 gain 2
            //  C: low band  -> VCA Q18 -> C48 = C59 .0015, R124 22k, R127 82k -> C58 .01 / R123 100k, C57 .0033
            {
                const double c1 = 0.0033e-6, c2 = 0.001e-6, c3 = 0.001e-6, G6 = 1.0 / 6.8e3, G8 = 1.0 / 18e3, G9 = 1.0 / 18e3, K = 1.0 + 39.0 / 22.0;
                const double p2 = c2 * c3, p1 = c2 * G9 + G8 * c3 + G9 * c3 - K * G8 * c3, p0 = G8 * G9;
                const double q1 = c1 + c2, q0 = G6;
                s.post1.design ({ 0, 0, 0, K * c1 * c2 * c3, 0 },
                                { p0 * q0, p1 * q0 + p0 * q1, p2 * q0 + p1 * q1 - c2 * c2 * G9, p2 * q1 - c2 * c2 * c3, 0 }, 3, fm, 10000.0);
            }
            sallenKeyHighPass (s.post2, 0.001e-6, 18e3, 18e3, 2.0, fm);
            {
                const double C48 = 0.0015e-6, C59 = 0.0015e-6, G124 = 1.0 / 22e3, G127 = 1.0 / 82e3;
                s.post3.design ({ 0, 0, C48 * C59, 0, 0 }, { G124 * G127, C59 * G124 + G127 * (C48 + C59), C48 * C59, 0, 0 }, 2, fm);
            }
            s.core1.design ({ 0, 0.01e-6 * 110e3, 0, 0, 0 }, { 1, 0.01e-6 * 110e3 + 10.7e3 * 0.0033e-6, 0.01e-6 * 110e3 * 10.7e3 * 0.0033e-6, 0, 0 }, 2, fm);
            // The output amp IC6: R119 22k and R129 15k meet at C90 .01, R128 470k || C77 220p.
            {
                const double Gs = 1.0 / 22e3 + 1.0 / 15e3, C90 = 0.01e-6, R128 = 470e3, C77 = 220e-12;
                s.post4.design ({ 0, C90 * R128, 0, 0, 0 }, { Gs, C90 + Gs * R128 * C77, C90 * R128 * C77, 0, 0 }, 2, fm);
            }
            s.toneR = tone;
            // Decay (VR2) sets the long envelope (Q20): 350 / 800 / 1200 ms to -20 dB. Path A's
            // envelope (Q19 through D6) is short: the splash on the attack.
            s.env1 = 1.0; s.c1 = decayPerSample (0.040, fm);
            s.env2 = 1.0; s.c2 = decayPerSample (metalTime[0] * tauFor20dB (knob3 (decay, 0.35, 0.8, 1.2)), fm);
            s.env3 = s.env2; s.c3 = s.c2;
            s.dec[0] = decimate[0]; s.dec[1] = decimate[1];
            s.dec[0].clear(); s.dec[1].clear();
            break;
        }
        case openHat: case closedHat:
        {
            accentGain = tableAccentGain();
            const double fm = sr * metalOver;
            // High band -> VCA -> Sallen-Key high-pass (R2.7k, R68k: open C66 = C68 .0015 ~7.8 kHz,
            // closed C72 = C73 .001 ~11.7 kHz) -> output amp (open C80 470p + R160 39k, closed C74 470p
            // + R162 33k; R470k || C220p). Tone isn't on the original: it moves both filters by up
            // to 1.25 octaves either way; 50% is the stock circuit.
            const bool open = v == openHat;
            // Keep the modeled envelope charged during the trigger pulse.
            s.metalGateSamples = pulseLength * fm;
            // Tune isn't on the original either: it moves the hat's own copy of the six oscillators
            // and the high band up to an octave either way. It starts in step with the shared ones,
            // so at 50% the hat is the stock circuit, note for note.
            s.pitch = std::pow (2.0, (tune - 0.5) * 2.0);
            s.ph = metalPh;
            s.band = bandHigh;
            if (s.pitch != 1.0) designBandHigh (s.band, s.pitch);
            const double r = std::pow (2.0, -(tone - 0.5) * 2.5);
            sallenKeyHighPass (s.post1, (open ? 0.0015e-6 : 0.001e-6) * r, 2.7e3, 68e3, 1.0, fm);
            outputStage (s.post2, open ? 39e3 : 33e3, 470e-12 * r, 470e3, 220e-12, fm);
            s.env1 = 1.0;
            if (open)
                s.c1 = decayPerSample (metalTime[1] * tauFor20dB (knob3 (decay, 0.09, 0.45, 0.6)), fm);
            else
            {
                s.c1 = decayPerSample (metalTime[2] * tauFor20dB (0.05), fm);
                auto& ringingHat = vs[(size_t) openHat];   // Q21 discharges the open-hat envelope.
                if (ringingHat.active)
                {
                    ringingHat.metalGateSamples = 0.0;
                    ringingHat.c1 = decayPerSample (0.001, fm);
                }
            }
            s.dec[0] = decimate[0]; s.dec[1] = decimate[1];
            s.dec[0].clear(); s.dec[1].clear();
            break;
        }
        default: break;
    }

    s.gain = (float) (level / 0.75 * accentGain * gain * fullScalePerVolt * tableVpp[si] * 0.5 / modelPeak[si]);
}

//==============================================================================
double DrumSynth::renderKick (VoiceState& s) noexcept
{
    // Bass drum (service manual p.9; Werner, Abel & Smith, DAFx-14). Simulated directly:
    //  - pulse shaper: R163 100k || C40 .015 in series, R162 4.7k to ground, D53 clips below ground
    //  - bridged-T on IC12: C41 = C42 .015, R167 1M, the middle node to ground through R166 6.8k +
    //    R165 47k (Q43 shorts R165 for the first ~6 ms: the pitch jump on the attack), R161 1M
    //    from the retrigger pulse (C39 .033, D52), R170 470k from the feedback buffer
    //  - feedback buffer IC12: R164 47k in, R169 47k || (VR6 500k + C43 33u) feedback: the decay
    //  - leakage through Q43 when the middle node swings below about -0.5 V (loud hits): the
    //    pitch "sigh". Fit from the paper: iC = -(m / alpha) log(1 + e^(-alpha (Vcomm - V0))).
    constexpr double R161 = 1.0e6, R162 = 4.7e3, R163 = 100e3, R164 = 47e3, R165 = 47e3, R166 = 6.8e3,
                     R167 = 1.0e6, R169 = 47e3, R170 = 470e3, C39 = 0.033e-6, C40 = 0.015e-6, C43 = 33e-6;
    constexpr double alpha = 14.315, V0 = -0.556, m = 1.4765e-5;
    const double C41 = 0.015e-6 * s.capScale, C42 = C41, VR6 = s.decayR;
    const int n = kickSteps;
    const double h = 1.0 / (sr * n);
    double* x = s.x;                // 0 C40, 1 C39, 2 C41, 3 C42, 4 C43 (volts across each)
    const double gShaper = 1.0 / R162 + 1.0 / R163, eShaper = std::exp (-gShaper * h / C40);
    const double eRetrig = std::exp (-h / (R161 * C39));
    const double G = 1.0 / R169 + 1.0 / VR6;
    double vp = 0.0, vo = 0.0;

    auto step = [&] (double start, double dt, double vt, double shaperDecay, double retrigDecay)
    {
        const double t = start + 0.5 * dt;
        const double vinf = vt / (R162 * gShaper);
        x[0] = vinf + (x[0] - vinf) * shaperDecay;
        vp = vt - x[0];
        if (vp < 0.0) vp = -0.7 * (1.0 - std::exp (vp / 0.7));

        // The envelope from Q41 / Q42: high for the pulse and ~5 ms after.
        const double on = 1.0 / (1.0 + std::exp ((t - 0.006) / 0.0005));
        const double venv = 12.0 * on, gq = on / 30.0;
        x[1] = venv + (x[1] - venv) * retrigDecay;
        double vrp = venv - x[1];
        if (vrp < -0.6) { vrp = -0.6; x[1] = venv + 0.6; }

        auto deriv = [&] (const double* y, double* d)
        {
            const double vc = vp + y[0], out = vc + y[1];
            const double vfb = -(out / R164 + y[2] / VR6) / G;
            d[2] = (-vfb - y[2]) / (VR6 * C43);
            const double iC = -softplus (-alpha * (vc - V0)) * m / alpha;
            const double vq = (vc / R166 - iC) / (1.0 / R166 + 1.0 / R165 + gq);
            const double iLeg = (vc - vq) / R166;
            d[0] = -(out - vp) / (R167 * C41);
            d[1] = (C41 * d[0] - (vfb - vc) / R170 - (vrp - vc) / R161 + iLeg) / C42;
        };
        double k1[3], k2[3], k3[3], k4[3], y[3];
        double* st = x + 2;
        deriv (st, k1);
        for (int i = 0; i < 3; ++i) y[i] = st[i] + 0.5 * dt * k1[i];
        deriv (y, k2);
        for (int i = 0; i < 3; ++i) y[i] = st[i] + 0.5 * dt * k2[i];
        deriv (y, k3);
        for (int i = 0; i < 3; ++i) y[i] = st[i] + dt * k3[i];
        deriv (y, k4);
        for (int i = 0; i < 3; ++i) st[i] += dt / 6.0 * (k1[i] + 2.0 * k2[i] + 2.0 * k3[i] + k4[i]);
    };

    for (int k = 0; k < n; ++k)
    {
        const double start = s.t + k * h;
        const double highTime = pulseLength - start;
        if (highTime > 0.0 && highTime < h)
        {
            // Keep the falling edge at its measured time between integration points.
            const double lowTime = h - highTime;
            step (start, highTime, s.vTrig, std::exp (-gShaper * highTime / C40),
                  std::exp (-highTime / (R161 * C39)));
            step (start + highTime, lowTime, 0.0, std::exp (-gShaper * lowTime / C40),
                  std::exp (-lowTime / (R161 * C39)));
        }
        else step (start, h, highTime > 0.0 ? s.vTrig : 0.0, eShaper, eRetrig);
    }
    vo = vp + x[2] + x[3];
    s.lp += (vo - s.lp) * s.lpA;
    return s.post1.process (s.lp);
}

double DrumSynth::renderMetal (int v, VoiceState& s, double high, double low) noexcept
{
    const bool isCymbal = v == cymbal;
    double out = 0.0;
    if (isCymbal)
    {
        const double a = s.post1.process (high * s.env1);
        const double b = s.post2.process (high * s.env2);
        const double c = s.core1.process (s.post3.process (low * s.env3));
        // Tone pot VR4 20k: its wiper (grounded) shunts path A at one end, B + C at the other.
        const double tone = s.toneR;
        const double gA = 1.0 / 22e3, gOut = 1.0 / 22e3, gShA = 1.0 / (20e3 * tone + 10.0);
        const double nodeA = a * gA / (gA + gShA + gOut);
        const double gB = 1.0 / 10e3, gC = 1.0 / 110e3, gShB = 1.0 / (20e3 * (1.0 - tone) + 2.2e3), gOutB = 1.0 / 15e3;
        const double nodeB = (b * gB + c * gC) / (gB + gC + gShB + gOutB);
        out = -s.post4.process (nodeA * gOut + nodeB * gOutB) * 1.0e-3;
    }
    else
        out = -s.post2.process (s.post1.process (high * s.env1));

    if (s.metalGateSamples >= 1.0)
        s.metalGateSamples -= 1.0;
    else
    {
        // Integrate the envelope decay over the part of this sample after the gate falls.
        const auto decay = [remaining = s.metalGateSamples] (double multiplier)
        {
            return remaining > 0.0 ? std::pow (multiplier, 1.0 - remaining) : multiplier;
        };
        s.env1 *= decay (s.c1);
        if (isCymbal)
        {
            s.env2 *= decay (s.c2);
            s.env3 *= decay (s.c3);
            if (s.env3 < 1.0e-4 && s.env2 < 1.0e-4) s.active = false;
        }
        else if (s.env1 < 1.0e-4) s.active = false;
        s.metalGateSamples = 0.0;
    }
    return s.dec[1].process (s.dec[0].process (out));
}

float DrumSynth::renderVoice (int v, VoiceState& s) noexcept
{
    const double dt = 1.0 / sr;
    double out = 0.0;

    switch (v)
    {
        case kick:
        {
            out = renderKick (s);
            if (s.t > 0.05 && std::abs (out) + std::abs (s.x[2]) + std::abs (s.x[3]) < 2.0e-6) s.active = false;
            break;
        }
        case snare:
        {
            const double highFraction = (pulseLength - s.t) * sr;
            const double low = s.core1.process (s.in1.stepPulse (s.vTrig, highFraction));
            const double high = s.core2.process (s.in2.stepPulse (s.vTrig, highFraction));
            const double snappy = (s.hasSavedSettings ? s.savedSnappy : param (p.snappy, 50.0f)) / 100.0;
            const double tone = (s.hasSavedSettings ? s.savedTone : param (p.tone[v], 50.0f)) / 100.0;
            // Noise: the generator's 130 mV rms, through the VCA (gain set by Snappy, VR9 10k)
            // (the envelope is charged by the same trigger, so accent lifts it too).
            const double nz = s.post2.process (s.post1.process (noiseNow * 0.225 * s.env1 * snappy * s.vTrig / vNormal * snareNoise));
            s.env1 *= s.c1;
            // IC13 sums the low drum, the high drum through Tone (VR8 100k) and R204 100k, and the noise through R205 27k
            out = low + tone * high + nz * (100.0 / 27.0);
            if (s.t > 0.05 && std::abs (low) + std::abs (high) < 1.0e-5 && s.env1 < 1.0e-4) s.active = false;
            break;
        }
        case lowTom: case midTom: case hiTom:
        {
            const double highFraction = (pulseLength - s.t) * sr;
            const double drum = s.core1.process (s.in1.stepPulse (s.vTrig, highFraction));
            double nz = 0.0;
            if (! s.alt)
            {
                // Q52 conducts while C71 is above ~0.6 V: C72 charged to the pulse, through R216 15k / R217 3.3k.
                const double vb = s.vTrig * (3.3 / 18.3) * std::exp (-s.t / 0.0008);
                nz = s.post3.process (s.post2.process (noiseNow * 0.225 * juce::jmax (0.0, vb - 0.6) * 4.0));
            }
            out = -s.post1.process (drum + nz);    // IC15b inverts; R233 / R232 100k sum the two
            if (s.t > 0.05 && std::abs (drum) < 1.0e-5) s.active = false;
            break;
        }
        case rim:
        {
            const double highFraction = (pulseLength - s.t) * sr;
            const double hi = s.core1.process (s.in1.stepPulse (s.vTrig, highFraction));
            double y;
            if (s.alt) y = -hi;                                 // IC20b's output through R319
            else
            {
                const double lo = s.core2.process (s.in2.stepPulse (s.vTrig, highFraction));
                // R318 220k (IC21), R320 22k (IC20b, inverted), R317 10k to ground; Q62 holds that
                // node at ground except for a few ms after the hit.
                const double gate = (1.0 - std::exp (-s.t / 0.0001)) / (1.0 + std::exp ((s.t - 0.010) / 0.001));
                y = (rimLow * lo - 0.303 * hi) * gate * 10.0;
            }
            out = -s.post2.process (s.post1.process (y));
            if (s.t > 0.03 && std::abs (hi) < 1.0e-5) s.active = false;
            break;
        }
        case clap:
        {
            const double t = s.t;
            double env;
            if (s.alt)
            {
                env = juce::jmin (1.0, t / 0.003) * std::exp (-t / 0.012);
                if (t > 0.12) s.active = false;
                out = s.post2.process (s.post1.process (noiseNow * env));
            }
            else
            {
                // Sawtooth envelope (three claps, ~11 ms apart), then the reverb envelope (C138 .047,
                // 1M): 100 ms to -20 dB with Length at its default, as in the manual.
                constexpr double burstInterval = 0.011;
                // Hold the first burst at its peak while the trigger pulse is high.
                // The following bursts come from the clap circuit at their existing spacing.
                const double burstAge = t < burstInterval ? juce::jmax (0.0, t - pulseLength)
                                                          : std::fmod (t, burstInterval);
                const double burst = t < 3.0 * burstInterval ? std::exp (-burstAge / 0.0028) : 0.0;
                const double length = (s.hasSavedSettings ? s.savedClapLength : param (p.clapLength, 40.0f)) / 100.0;
                const double len = 0.045 + 0.33 * length;
                const double tail = t > 0.022 ? 0.75 * std::exp (-4.6 * (t - 0.022) / len) : 0.0;
                env = juce::jmax (burst, tail);
                if (t > 0.03 && tail < 1.0e-4) s.active = false;
                out = s.post1.process (noiseNow) * env;
            }
            break;
        }
        case cowbell:
        {
            const double u = (square (metalPh[4], 540.0 * dt) + square (metalPh[5], 800.0 * dt)) * (s.env1 + s.env2);   // (same oscillators, read once per sample)
            out = s.post2.process (s.post1.process (u));
            // Hold the modeled envelope charge during the gate, then decay both components.
            if (s.t >= pulseLength)
            {
                s.env1 *= s.c1;
                s.env2 *= s.c2;
            }
            else if (const double decayFraction = (s.t + dt - pulseLength) * sr; decayFraction > 0.0)
            {
                s.env1 *= std::pow (s.c1, decayFraction);
                s.env2 *= std::pow (s.c2, decayFraction);
            }
            if (s.env1 + s.env2 < 1.0e-4) s.active = false;
            break;
        }
        case cymbal: case openHat: case closedHat:
            out = s.metalOut;           // (worked out in render, at the metal section's rate)
            break;
        default: break;
    }
    s.t += dt;
    return (float) (out * s.gain);
}

//==============================================================================
float DrumSynth::processFx (FxBus& b, float x, const FxCoefs& c) const noexcept
{
    // Wave Designer: transient (attack) and tail (sustain) shaping
    if (c.wdOn)
    {
        const float a = std::abs (x);
        b.envFast = a > b.envFast ? c.cFastA * b.envFast + (1 - c.cFastA) * a : c.cFastR * b.envFast + (1 - c.cFastR) * a;
        b.envSlow = a > b.envSlow ? c.cSlowA * b.envSlow + (1 - c.cSlowA) * a : c.cFastR * b.envSlow + (1 - c.cFastR) * a;
        b.envSusFast = a > b.envSusFast ? c.cAtt1 * b.envSusFast + (1 - c.cAtt1) * a : c.cSusFR * b.envSusFast + (1 - c.cSusFR) * a;
        b.envSusSlow = a > b.envSusSlow ? c.cAtt1 * b.envSusSlow + (1 - c.cAtt1) * a : c.cSusSR * b.envSusSlow + (1 - c.cSusSR) * a;
        const float db = 20.0f * std::log10 (b.envFast + 1.0e-6f);
        const float dTrans = juce::jmax (0.0f, db - 20.0f * std::log10 (b.envSlow + 1.0e-6f));
        const float dTail = b.envSusSlow > 1.0e-4f
                              ? juce::jmax (0.0f, 20.0f * std::log10 (b.envSusSlow + 1.0e-6f) - 20.0f * std::log10 (b.envSusFast + 1.0e-6f))
                              : 0.0f;
        const float gDb = juce::jlimit (-24.0f, 18.0f, c.att * dTrans * 1.2f + c.sus * dTail * 0.9f);
        x *= juce::Decibels::decibelsToGain (gDb);
    }
    else b.envFast = b.envSlow = b.envSusFast = b.envSusSlow = 0.0f;

    // 12 dB filter (state variable)
    if (c.fltOn)
    {
        b.cut += (c.cutTarget - b.cut) * 0.002f;
        const float g = (float) std::tan (juce::MathConstants<double>::pi * juce::jlimit (20.0, sr * 0.45, (double) b.cut) / sr);
        const float k = 2.0f - 1.9f * c.reso;
        const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
        const float v3 = x - b.ic2, v1 = a1 * b.ic1 + a2 * v3, v2 = b.ic2 + a2 * b.ic1 + a3 * v3;
        b.ic1 = 2.0f * v1 - b.ic1;
        b.ic2 = 2.0f * v2 - b.ic2;
        x = c.fltHp ? x - k * v1 - v2 : v2;
    }
    else
    {
        b.ic1 = b.ic2 = 0.0f;
        b.cut = c.cutTarget;
    }
    return x;
}

void DrumSynth::render (float* left, float* right, int numSamples, float* const* voiceOut,
                        float* hybridLeft, float* hybridRight, float* const* hybridVoiceOut)
{
    if (hybridLeft == nullptr || hybridRight == nullptr) { hybridLeft = left; hybridRight = right; }
    bool any = hybridDrums.anyActive();
    for (const auto& s : vs) any = any || s.active;
    const float volDb = param (p.volume, 0.0f);
    const float vol = volDb <= -59.95f ? 0.0f : juce::Decibels::decibelsToGain (volDb);

    FxCoefs c;
    c.fltOn = param (p.fltOn, 0.0f) > 0.5f;
    c.fltHp = param (p.fltHp, 0.0f) > 0.5f;
    c.cutTarget = cutoffOverride > 0.0f ? cutoffOverride : param (p.fltCutoff, 2000.0f);
    c.reso = param (p.fltReso, 20.0f) / 100.0f;
    c.att = param (p.wdAttack, 0.0f) / 100.0f;
    c.sus = param (p.wdSustain, 0.0f) / 100.0f;
    c.wdOn = std::abs (c.att) > 0.005f || std::abs (c.sus) > 0.005f;

    bool send[numVoices];
    for (int v = 0; v < numVoices; ++v) send[v] = param (p.send[v], 0.0f) > 0.5f;

    // the bus keeps running a moment after the last hit so filter / envelopes settle
    bool busy = any || ! bus.settled() || ! hybridBus.settled();
    if (voiceOut != nullptr)
        for (int v = 0; v < numVoices; ++v) busy = busy || (voiceOut[v] != nullptr && ! voiceBus[(size_t) v].settled());
    if (hybridVoiceOut != nullptr)
        for (int v = 0; v < numVoices; ++v) busy = busy || (hybridVoiceOut[v] != nullptr && ! hybridVoiceBus[(size_t) v].settled());
    if (! busy) return;

    // The square oscillators (from the measured frequencies of real units: the schematic's RC
    // values give the same two the manual specifies for the cowbell, 540 and 800 Hz).
    static constexpr double metalFreqs[] { 205.3, 304.4, 369.6, 522.7, 540.0, 800.0 };
    c.cFastA = (float) std::exp (-1.0 / (0.0005 * sr));
    c.cFastR = (float) std::exp (-1.0 / (0.02 * sr));
    c.cSlowA = (float) std::exp (-1.0 / (0.02 * sr));
    c.cSusFR = (float) std::exp (-1.0 / (0.03 * sr));
    c.cSusSR = (float) std::exp (-1.0 / (0.3 * sr));
    c.cAtt1 = (float) std::exp (-1.0 / (0.001 * sr));

    for (int i = 0; i < numSamples; ++i)
    {
        {
            // six oscillators through 120k each into R53 1k, free-running as on the hardware
            const double fsMetal = sr * metalOver;
            for (int o = 0; o < metalOver; ++o)
            {
                double m = 0.0;
                for (size_t k = 0; k < 6; ++k)
                {
                    const double inc = metalFreqs[k] / fsMetal;
                    metalPh[k] += inc;
                    if (metalPh[k] >= 1.0) metalPh[k] -= 1.0;
                    m += square (metalPh[k], inc);
                }
                m *= 1.0 / 6.0;
                const double high = bandHigh.process (m), low = bandLow.process (m);
                if (vs[(size_t) cymbal].active)
                    vs[(size_t) cymbal].metalOut = renderMetal (cymbal, vs[(size_t) cymbal], high, low);
                for (int v : { (int) openHat, (int) closedHat })
                {
                    auto& h = vs[(size_t) v];
                    if (! h.active) continue;
                    double hm = 0.0;
                    for (size_t k = 0; k < 6; ++k)
                    {
                        const double inc = metalFreqs[k] * h.pitch / fsMetal;
                        h.ph[k] += inc;
                        if (h.ph[k] >= 1.0) h.ph[k] -= 1.0;
                        hm += square (h.ph[k], inc);
                    }
                    h.metalOut = renderMetal (v, h, h.band.process (hm * (1.0 / 6.0)), 0.0);
                }
            }
        }

        hybridDrums.tick();
        noiseNow = noise();
        if (bandLimit) noiseNow = noiseLp[1].process (noiseLp[0].process (noiseNow * std::sqrt (sr / 48000.0)));

        float dry = 0.0f, sent = 0.0f, hDry = 0.0f, hSent = 0.0f;
        for (int v = 0; v < numVoices; ++v)
        {
            auto& s = vs[(size_t) v];
            const bool stem = voiceOut != nullptr && voiceOut[v] != nullptr;
            const bool hStem = hybridVoiceOut != nullptr && hybridVoiceOut[v] != nullptr;
            const bool hy = hybridDrums.isActive (v);
            if (! s.active && ! hy && ! (stem && send[v] && ! voiceBus[(size_t) v].settled())
                && ! (hStem && send[v] && ! hybridVoiceBus[(size_t) v].settled())) continue;
            float analog = s.active ? renderVoice (v, s) : 0.0f;
            float hybrid = hy ? hybridDrums.render (v) : 0.0f;
            if (isHat (v))
            {
                const auto hat = (size_t) (v - openHat);
                analog = hatTails[0][hat].apply (analog);
                hybrid = hatTails[1][hat].apply (hybrid);
            }
            if (send[v]) { sent += analog; hSent += hybrid; } else { dry += analog; hDry += hybrid; }
            if (hStem)
            {
                hybridVoiceOut[v][i] += (send[v] ? processFx (hybridVoiceBus[(size_t) v], hybrid, c) : hybrid) * vol;
                if (stem) voiceOut[v][i] += (send[v] ? processFx (voiceBus[(size_t) v], analog, c) : analog) * vol;
            }
            else if (stem)
            {
                const float x = analog + hybrid;
                voiceOut[v][i] += (send[v] ? processFx (voiceBus[(size_t) v], x, c) : x) * vol;
            }
        }

        const float out = (dry + processFx (bus, sent, c)) * vol;
        const float hOut = (hDry + processFx (hybridBus, hSent, c)) * vol;
        left[i] += out;
        right[i] += out;
        hybridLeft[i] += hOut;
        hybridRight[i] += hOut;
    }
}
