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

    bool hasTune (int v)  { return v <= DrumSynth::hiTom; }
    bool hasTone (int v)  { return v == DrumSynth::kick || v == DrumSynth::snare || v >= DrumSynth::cymbal; }
    bool hasDecay (int v) { return v == DrumSynth::kick || v == DrumSynth::cymbal || v == DrumSynth::openHat; }

    /** Multiplier per sample that falls to 1% in `seconds`. */
    inline float decayCoef (double seconds, double sr)
    {
        return (float) std::exp (-4.6 / juce::jmax (1.0, seconds * sr));
    }

    juce::String pct (float v, int) { return juce::String (juce::roundToInt (v)) + "%"; }

    void addPct (Layout& l, const juce::String& id, const juce::String& name, float min, float def)
    {
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, "Drum " + name,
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
int DrumSynth::midiNote (int v) noexcept   { return notes[juce::jlimit (0, numVoices - 1, v)]; }

juce::String DrumSynth::voiceName (int v, bool alt)
{
    v = juce::jlimit (0, numVoices - 1, v);
    return alt && hasAltSound (v) ? altNames[v] : names[v];
}

int DrumSynth::voiceForNote (int note) noexcept
{
    for (int v = 0; v < numVoices; ++v)
        if (notes[v] == note) return v;
    return -1;
}

bool DrumSynth::isAlt (int v) const noexcept
{
    return hasAltSound (v) && p.alt[v] != nullptr && p.alt[v]->load() > 0.5f;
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
}

//==============================================================================
void DrumSynth::Biquad::set (int type, double fs, double f, double q) noexcept
{
    f = juce::jlimit (10.0, fs * 0.45, f);
    const double w = twoPi * f / fs, c = std::cos (w), alpha = std::sin (w) / (2.0 * q), a0 = 1.0 + alpha;
    switch (type)
    {
        case 0:  b0 = (float) ((1 - c) / 2 / a0); b1 = (float) ((1 - c) / a0); b2 = b0; break;
        case 1:  b0 = (float) ((1 + c) / 2 / a0); b1 = (float) (-(1 + c) / a0); b2 = b0; break;
        default: b0 = (float) (alpha / a0); b1 = 0.0f; b2 = (float) (-alpha / a0); break;
    }
    a1 = (float) (-2.0 * c / a0);
    a2 = (float) ((1.0 - alpha) / a0);
}

void DrumSynth::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 44100.0;
    reset();
}

void DrumSynth::reset()
{
    for (auto& v : vs) v = VoiceState{};
    envFast = envSlow = envSusFast = envSusSlow = 0.0f;
    svfIc1 = svfIc2 = 0.0f;
    metalPh = {};
}

float DrumSynth::noise() noexcept
{
    seed = seed * 1664525u + 1013904223u;
    return (float) (int32_t) seed * (1.0f / 2147483648.0f);
}

//==============================================================================
void DrumSynth::trigger (int v, bool accent, float gain)
{
    if (v < 0 || v >= numVoices) return;
    auto& s = vs[(size_t) v];
    const float accentAmt = param (p.accent, 50.0f) / 100.0f;
    const float level = param (p.level[v], 75.0f) / 100.0f;
    s = VoiceState{};
    s.active = true;
    s.alt = isAlt (v);
    s.gain = 0.7f * level * gain * (accent ? 1.0f + accentAmt : 1.0f);
    s.amp = s.amp2 = s.pitchEnv = 1.0f;
    ++hits[(size_t) v];

    const float tune = param (p.tune[v], 50.0f) / 100.0f;
    const float decay = param (p.decay[v], 50.0f) / 100.0f;
    const float tone = param (p.tone[v], 50.0f) / 100.0f;

    switch (v)
    {
        case kick:
            s.ampCoef = decayCoef (0.08 * std::pow (20.0, (double) decay) * (accent ? 1.15 : 1.0), sr);
            s.pitchCoef = (float) std::exp (-1.0 / (0.006 * sr));
            // Tone: dark and round (body filtered, no click) -> hard and knocky (driven body, beater click)
            s.amp2Coef = decayCoef (0.006 + 0.014 * tone, sr);
            s.f1.set (0, sr, 1500.0 + 9000.0 * tone * tone, 0.7);
            s.f2.set (0, sr, 160.0 + 6000.0 * tone * tone, 0.6);
            break;
        case snare:
            s.ampCoef = decayCoef (0.13, sr);
            s.amp2Coef = decayCoef (0.18 + 0.08 * tone, sr);
            s.f1.set (0, sr, 3000.0 + 11000.0 * tone, 0.7);
            s.f2.set (1, sr, 900.0, 0.7);
            juce::ignoreUnused (tune);
            break;
        case lowTom: case midTom: case hiTom:
            s.ampCoef = decayCoef (s.alt ? 0.17 : (v == lowTom ? 0.5 : v == midTom ? 0.4 : 0.32), sr);
            s.pitchCoef = (float) std::exp (-1.0 / ((s.alt ? 0.01 : 0.05) * sr));
            s.amp2Coef = decayCoef (0.003, sr);
            break;
        case rim:
            s.ampCoef = decayCoef (s.alt ? 0.04 : 0.022, sr);
            s.f1.set (1, sr, 350.0, 0.7);
            break;
        case clap:
            s.f1.set (s.alt ? 1 : 2, sr, s.alt ? 5000.0 : 1150.0, s.alt ? 0.7 : 1.6);
            s.f2.set (0, sr, 9000.0, 0.7);
            break;
        case cowbell:
            s.ampCoef = decayCoef (0.03, sr);
            s.amp2Coef = decayCoef (0.38, sr);
            s.f1.set (2, sr, 2200.0, 1.2);
            break;
        case cymbal:
            s.ampCoef = decayCoef (0.4 + 2.2 * decay, sr);
            s.amp2Coef = decayCoef (0.08, sr);
            s.f1.set (2, sr, 3440.0, 2.0);
            s.f2.set (1, sr, 7100.0, 0.8);
            break;
        case openHat:
            s.ampCoef = decayCoef (0.12 + 0.9 * decay, sr);
            s.f1.set (1, sr, 3500.0 + 6000.0 * tone, 0.8);
            s.f2.set (0, sr, 6000.0 + 12000.0 * tone, 0.7);
            break;
        case closedHat:
            vs[(size_t) openHat].active = false;   // the closed hat cuts the open hat
            s.ampCoef = decayCoef (0.05, sr);
            s.f1.set (1, sr, 4000.0 + 6000.0 * tone, 0.8);
            s.f2.set (0, sr, 6000.0 + 12000.0 * tone, 0.7);
            break;
        default: break;
    }
}

float DrumSynth::metal (VoiceState&) noexcept
{
    float sum = 0.0f;
    for (size_t i = 0; i < 6; ++i)
        sum += metalPh[i] < 0.5 ? 1.0f : -1.0f;
    return sum / 6.0f;
}

float DrumSynth::renderVoice (int v, VoiceState& s) noexcept
{
    const double dt = 1.0 / sr;
    const float tune = param (p.tune[v], 50.0f) / 100.0f;
    const float tone = param (p.tone[v], 50.0f) / 100.0f;
    float out = 0.0f;

    switch (v)
    {
        case kick:
        {
            const double f0 = 42.0 * std::pow (2.0, (double) tune * 0.9);
            s.ph1 += f0 * (1.0 + 1.6 * s.pitchEnv) * dt;
            const float body = (float) std::sin (twoPi * s.ph1);
            const float drive = 1.2f + 3.5f * tone;
            const float shaped = s.f2.process (std::tanh (drive * body * s.amp) / std::tanh (drive));
            const float beater = s.f1.process (noise()) * s.amp2 * 1.8f * tone;
            out = shaped + beater;
            s.amp *= s.ampCoef; s.amp2 *= s.amp2Coef; s.pitchEnv *= s.pitchCoef;
            if (s.amp < 1.0e-4f) s.active = false;
            break;
        }
        case snare:
        {
            const double r = std::pow (2.0, ((double) tune - 0.5) * 0.7);
            s.ph1 += 185.0 * r * dt;
            s.ph2 += 330.0 * r * dt;
            const float body = 0.6f * (float) std::sin (twoPi * s.ph1) + 0.4f * (float) std::sin (twoPi * s.ph2) * s.amp;
            const float snap = s.f1.process (s.f2.process (noise())) * s.amp2 * 1.3f * param (p.snappy, 50.0f) / 100.0f;
            out = body * s.amp * 0.8f + snap;
            s.amp *= s.ampCoef; s.amp2 *= s.amp2Coef;
            if (s.amp < 1.0e-4f && s.amp2 < 1.0e-4f) s.active = false;
            break;
        }
        case lowTom: case midTom: case hiTom:
        {
            static constexpr double toms[] { 95.0, 135.0, 190.0 }, congas[] { 180.0, 260.0, 370.0 };
            const double base = (s.alt ? congas : toms)[v - lowTom] * std::pow (2.0, ((double) tune - 0.5) * 0.85);
            s.ph1 += base * (1.0 + (s.alt ? 0.06 : 0.3) * s.pitchEnv) * dt;
            out = (float) std::sin (twoPi * s.ph1) * s.amp + noise() * s.amp2 * 0.15f;
            s.amp *= s.ampCoef; s.amp2 *= s.amp2Coef; s.pitchEnv *= s.pitchCoef;
            if (s.amp < 1.0e-4f) s.active = false;
            break;
        }
        case rim:
        {
            if (s.alt)
            {
                s.ph1 += 2450.0 * dt;
                out = (float) std::sin (twoPi * s.ph1) * s.amp * 0.8f;
            }
            else
            {
                s.ph1 += 470.0 * dt;
                s.ph2 += 1690.0 * dt;
                const float x = 0.6f * (float) std::sin (twoPi * s.ph1) + 0.5f * (float) std::sin (twoPi * s.ph2);
                out = std::tanh (2.0f * s.f1.process (x) * s.amp) * 0.7f;
            }
            s.amp *= s.ampCoef;
            if (s.amp < 1.0e-4f) s.active = false;
            break;
        }
        case clap:
        {
            const float t = (float) s.t;
            float env;
            if (s.alt)
            {
                env = juce::jmin (1.0f, t / 0.003f) * std::exp (-t / 0.012f);
                if (t > 0.12f) s.active = false;
            }
            else
            {
                const float burstT = std::fmod (t, 0.011f);
                const float burst = t < 0.033f ? std::exp (-burstT / 0.0028f) : 0.0f;
                const float len = 0.06f + 0.4f * param (p.clapLength, 40.0f) / 100.0f;
                const float tail = t > 0.022f ? 0.75f * std::exp (-4.6f * (t - 0.022f) / len) : 0.0f;
                env = juce::jmax (burst, tail);
                if (t > 0.03f && tail < 1.0e-4f) s.active = false;
            }
            out = s.f2.process (s.f1.process (noise())) * env * (s.alt ? 1.2f : 2.2f);
            break;
        }
        case cowbell:
        {
            s.ph1 += 587.0 * dt;
            s.ph2 += 845.0 * dt;
            const float sq = (std::fmod (s.ph1, 1.0) < 0.5 ? 0.5f : -0.5f) + (std::fmod (s.ph2, 1.0) < 0.5 ? 0.5f : -0.5f);
            out = s.f1.process (sq) * (0.55f * s.amp + 0.45f * s.amp2) * 1.6f;
            s.amp *= s.ampCoef; s.amp2 *= s.amp2Coef;
            if (s.amp2 < 1.0e-4f) s.active = false;
            break;
        }
        case cymbal:
        {
            const float m = metal (s);
            const float lowBand = s.f1.process (m), highBand = s.f2.process (m);
            out = (lowBand * (1.2f - tone) + highBand * (0.4f + tone)) * (0.6f * s.amp + 0.5f * s.amp2) * 1.2f;
            s.amp *= s.ampCoef; s.amp2 *= s.amp2Coef;
            if (s.amp < 1.0e-4f) s.active = false;
            break;
        }
        case openHat: case closedHat:
        {
            const float m = metal (s);
            out = s.f2.process (s.f1.process (m)) * s.amp * 1.6f;
            s.amp *= s.ampCoef;
            if (s.amp < 1.0e-4f) s.active = false;
            break;
        }
        default: break;
    }
    s.t += dt;
    if (s.ph1 > 1.0e6) s.ph1 = 0.0;
    return out * s.gain;
}

//==============================================================================
void DrumSynth::render (float* left, float* right, int numSamples)
{
    bool any = false;
    for (const auto& s : vs) any = any || s.active;
    const float volDb = param (p.volume, 0.0f);
    const float vol = volDb <= -59.95f ? 0.0f : juce::Decibels::decibelsToGain (volDb);
    const bool fltOn = param (p.fltOn, 0.0f) > 0.5f, fltHp = param (p.fltHp, 0.0f) > 0.5f;
    const float cutTarget = param (p.fltCutoff, 2000.0f), reso = param (p.fltReso, 20.0f) / 100.0f;
    const float att = param (p.wdAttack, 0.0f) / 100.0f, sus = param (p.wdSustain, 0.0f) / 100.0f;
    const bool wdOn = std::abs (att) > 0.005f || std::abs (sus) > 0.005f;

    // the bus keeps running a moment after the last hit so filter / envelopes settle
    if (! any && std::abs (svfIc1) + std::abs (svfIc2) < 1.0e-6f && envSusSlow < 1.0e-6f) return;

    bool send[numVoices];
    for (int v = 0; v < numVoices; ++v) send[v] = param (p.send[v], 0.0f) > 0.5f;

    static constexpr double metalFreqs[] { 205.3, 304.4, 369.6, 522.7, 540.0, 800.0 };
    const bool metalOn = vs[cymbal].active || vs[openHat].active || vs[closedHat].active;

    const float cFastA = (float) std::exp (-1.0 / (0.0005 * sr)), cFastR = (float) std::exp (-1.0 / (0.02 * sr));
    const float cSlowA = (float) std::exp (-1.0 / (0.02 * sr));
    const float cSusFR = (float) std::exp (-1.0 / (0.03 * sr)), cSusSR = (float) std::exp (-1.0 / (0.3 * sr));
    const float cAtt1 = (float) std::exp (-1.0 / (0.001 * sr));

    for (int i = 0; i < numSamples; ++i)
    {
        if (metalOn)
            for (size_t k = 0; k < 6; ++k)
            {
                metalPh[k] += metalFreqs[k] / sr;
                if (metalPh[k] >= 1.0) metalPh[k] -= 1.0;
            }

        float dry = 0.0f, bus = 0.0f;
        for (int v = 0; v < numVoices; ++v)
        {
            auto& s = vs[(size_t) v];
            if (! s.active) continue;
            const float x = renderVoice (v, s);
            if (send[v]) bus += x; else dry += x;
        }

        // Wave Designer: transient (attack) and tail (sustain) shaping
        if (wdOn)
        {
            const float a = std::abs (bus);
            envFast = a > envFast ? cFastA * envFast + (1 - cFastA) * a : cFastR * envFast + (1 - cFastR) * a;
            envSlow = a > envSlow ? cSlowA * envSlow + (1 - cSlowA) * a : cFastR * envSlow + (1 - cFastR) * a;
            envSusFast = a > envSusFast ? cAtt1 * envSusFast + (1 - cAtt1) * a : cSusFR * envSusFast + (1 - cSusFR) * a;
            envSusSlow = a > envSusSlow ? cAtt1 * envSusSlow + (1 - cAtt1) * a : cSusSR * envSusSlow + (1 - cSusSR) * a;
            const float db = [] (float e) { return 20.0f * std::log10 (e + 1.0e-6f); } (envFast);
            const float dTrans = juce::jmax (0.0f, db - 20.0f * std::log10 (envSlow + 1.0e-6f));
            const float dTail = envSusSlow > 1.0e-4f
                                  ? juce::jmax (0.0f, 20.0f * std::log10 (envSusSlow + 1.0e-6f) - 20.0f * std::log10 (envSusFast + 1.0e-6f))
                                  : 0.0f;
            const float gDb = juce::jlimit (-24.0f, 18.0f, att * dTrans * 1.2f + sus * dTail * 0.9f);
            bus *= juce::Decibels::decibelsToGain (gDb);
        }

        // 12 dB filter (state variable)
        if (fltOn)
        {
            smoothedCut += (cutTarget - smoothedCut) * 0.002f;
            const float g = (float) std::tan (juce::MathConstants<double>::pi * juce::jlimit (20.0, sr * 0.45, (double) smoothedCut) / sr);
            const float k = 2.0f - 1.9f * reso;
            const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            const float v3 = bus - svfIc2, v1 = a1 * svfIc1 + a2 * v3, v2 = svfIc2 + a2 * svfIc1 + a3 * v3;
            svfIc1 = 2.0f * v1 - svfIc1;
            svfIc2 = 2.0f * v2 - svfIc2;
            bus = fltHp ? bus - k * v1 - v2 : v2;
        }
        else
        {
            svfIc1 = svfIc2 = 0.0f;
            smoothedCut = cutTarget;
        }

        const float out = (dry + bus) * vol;
        left[i] += out;
        right[i] += out;
    }
}
