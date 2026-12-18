#include "BassSynth.h"
#include <cmath>
#include <limits>

namespace
{
    constexpr double twoPi = juce::MathConstants<double>::twoPi;

    inline float polyBlep (double t, double dt) noexcept
    {
        if (t < dt)       { t /= dt; return (float) (t + t - t * t - 1.0); }
        if (t > 1.0 - dt) { t = (t - 1.0) / dt; return (float) (t * t + t + t + 1.0); }
        return 0.0f;
    }

    inline double wrap (double t) noexcept { return t - std::floor (t); }

    inline float sawBl (double t, double dt) noexcept    { return (float) (2.0 * t - 1.0) - polyBlep (t, dt); }
    inline float squareBl (double t, double dt) noexcept
    {
        return (t < 0.5 ? 1.0f : -1.0f) + polyBlep (t, dt) - polyBlep (wrap (t + 0.5), dt);
    }
    inline float sawOctBl (double t, double dt) noexcept
    {
        return 0.5f * (sawBl (t, dt) + sawBl (wrap (2.0 * t), juce::jmin (0.49, 2.0 * dt)));
    }

    /** shape 0 Saw octave, 1 Saw, 2 Square, 3 Sine */
    inline float shapeBl (int shape, double t, double dt) noexcept
    {
        switch (shape)
        {
            case 0:  return sawOctBl (t, dt);
            case 1:  return sawBl (t, dt);
            case 2:  return squareBl (t, dt);
            default: return (float) std::sin (twoPi * t);
        }
    }

    inline float onePoleCoef (double hz, double sr) noexcept
    {
        return (float) (1.0 - std::exp (-twoPi * juce::jlimit (1.0, sr * 0.45, hz) / sr));
    }

    /** Multiplier per sample that falls to 1% (-40 dB) in `seconds`. */
    inline float decayCoefFor (double seconds, double sr) noexcept
    {
        return (float) std::exp (-4.6 / juce::jmax (1.0, seconds * sr));
    }

    using Layout = juce::AudioProcessorValueTreeState::ParameterLayout;

    juce::String pctText (float v, int) { return juce::String (juce::roundToInt (v)) + "%"; }

    void addFloat (Layout& l, const juce::String& id, const juce::String& name, float min, float max, float def,
                   const juce::String& label, float centre = 0.0f,
                   std::function<juce::String (float, int)> text = {})
    {
        juce::NormalisableRange<float> range (min, max);
        if (centre > 0.0f) range.setSkewForCentre (centre);
        auto attrs = juce::AudioParameterFloatAttributes().withLabel (label);
        if (text) attrs = attrs.withStringFromValueFunction (std::move (text));
        else if (label == "%") attrs = attrs.withStringFromValueFunction (pctText);
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, "Bass " + name, range, def, attrs));
    }

    void addBool (Layout& l, const juce::String& id, const juce::String& name, bool def)
    {
        l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, "Bass " + name, def));
    }

    void addChoice (Layout& l, const juce::String& id, const juce::String& name, const juce::StringArray& items, int def)
    {
        l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id, 1 }, "Bass " + name, items, def));
    }
}

//==============================================================================
void BassSynth::addParameters (Layout& l)
{
    // velocity control strip
    addFloat (l, "bass_velAmp", "Vel Amp", 0, 100, 50, "%");
    addFloat (l, "bass_velFilter", "Vel Filter", 0, 100, 0, "%");
    addFloat (l, "bass_velBoost", "Vel Boost", 0, 100, 0, "%");
    l.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "bass_octave", 1 }, "Bass Octave", -4, 4, 0,
               juce::AudioParameterIntAttributes().withStringFromValueFunction ([] (int v, int)
               { return v == 0 ? juce::String ("0 oct") : (v > 0 ? "+" : "") + juce::String (v) + " oct"; })));
    l.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "bass_bend", 1 }, "Bass Bend Range", 0, 12, 2));
    addFloat (l, "bass_glide", "Glide Time", 10, 2000, 10, "ms", 200,
              [] (float v, int) { return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " s" : juce::String (v, v < 100.0f ? 1 : 0) + " ms"; });
    addFloat (l, "bass_level", "Level", -60, 6, 0, "dB", 0,
              [] (float v, int) { return v <= -59.95f ? juce::String ("-inf dB") : juce::String (v, 1) + " dB"; });

    // oscillator
    addChoice (l, "bass_phase", "Start Phase", { "Free", "0 deg", "180 deg" }, 1);
    addFloat (l, "bass_wave", "Waveform", 0, 3, 1, {}, 0, [] (float v, int) { return waveName (v); });
    addFloat (l, "bass_sub", "Sub-Octave", 0, 100, 0, "%");
    addFloat (l, "bass_fifth", "Fifth", 0, 100, 0, "%");
    addFloat (l, "bass_boost", "Boost", 0, 48, 0, "dB", 0, [] (float v, int) { return juce::String (v, 1) + " dB"; });
    addFloat (l, "bass_boostFreq", "Boost Freq", 1, 240, 4, "x", 16, [] (float v, int) { return "x " + juce::String (v, 1); });
    addFloat (l, "bass_boostEnvGain", "Boost Env Gain", 0, 100, 0, "%", 0,
              [] (float v, int) { return v < 0.5f ? juce::String ("Off") : juce::String (juce::roundToInt (v)) + "%"; });
    addFloat (l, "bass_boostEnvFreq", "Boost Env Freq", 0, 100, 0, "%");

    // filter
    auto hzText = [] (float v, int) { return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " kHz" : juce::String (v, v < 100.0f ? 1 : 0) + " Hz"; };
    addFloat (l, "bass_cutoff", "LP Cutoff", 20, 20000, 1200, "Hz", 1000, hzText);
    addFloat (l, "bass_reso", "Reso", 0, 100, 20, "%");
    addFloat (l, "bass_filterEnv", "Filter Env", -100, 100, 40, "%");
    addFloat (l, "bass_hp", "HP Cutoff", 10, 500, 10, "Hz", 80, hzText);

    // envelope
    addFloat (l, "bass_attack", "Amp Attack", -100, 100, 0, {}, 0,
              [] (float v, int) { const int a = juce::roundToInt (std::abs (v));
                                  return a == 0 ? juce::String ("0") : v < 0 ? "Soft " + juce::String (a) : "Hard " + juce::String (a) + "%"; });
    addFloat (l, "bass_ampDecay", "Amp Decay", 0, 100, 100, "%");
    addFloat (l, "bass_filterDecay", "Filter Decay", 0, 100, 40, "%");
    addFloat (l, "bass_pitchMod", "Pitch Mod", 0, 100, 0, "%");
    addBool (l, "bass_retrig", "Retrig", true);

    // drive
    addChoice (l, "bass_driveType", "Drive Type", { "Overdrive", "Clip" }, 0);
    addFloat (l, "bass_drive", "Drive", 0, 100, 0, "%");

    // effects
    addBool (l, "bass_chorusOn", "Chorus", false);
    addFloat (l, "bass_chorusRate", "Chorus Rate", 0.05f, 10, 0.6f, "Hz", 1, [] (float v, int) { return juce::String (v, 2) + " Hz"; });
    addFloat (l, "bass_chorusDepth", "Chorus Depth", 0, 100, 50, "%");
    addFloat (l, "bass_chorusMix", "Chorus Mix", -100, 100, 50, "%");

    addBool (l, "bass_delayOn", "Delay", false);
    addBool (l, "bass_delaySync", "Delay Sync", true);
    addFloat (l, "bass_delayTime", "Delay Time", 1, 2000, 375, "ms", 300,
              [] (float v, int) { return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " s" : juce::String (v, 0) + " ms"; });
    addChoice (l, "bass_delayNote", "Delay Note", delayNoteNames(), 6);
    addFloat (l, "bass_delayRatio", "Delay Ratio", -100, 100, 0, {}, 0,
              [] (float v, int) { const int a = juce::roundToInt (100.0f - std::abs (v) * 0.5f);
                                  return v < -0.5f ? "L " + juce::String (a) + ":100" : v > 0.5f ? "R 100:" + juce::String (a) : juce::String ("100:100"); });
    addFloat (l, "bass_delayHpf", "Delay HPF", 20, 1000, 100, "Hz", 200, hzText);
    addFloat (l, "bass_delayFeedback", "Delay Feedback", 0, 100, 35, "%");
    addFloat (l, "bass_delayDamp", "Delay Damp", 1000, 20000, 6000, "Hz", 5000, hzText);
    addFloat (l, "bass_delayReso", "Delay Reso", 0, 100, 0, "%");
    addFloat (l, "bass_delayResoFreq", "Delay Reso Freq", 100, 10000, 1000, "Hz", 1000, hzText);
    addFloat (l, "bass_delayWidth", "Delay Width", 0, 100, 60, "%");
    addFloat (l, "bass_delayMix", "Delay Mix", 0, 100, 25, "%");

    addBool (l, "bass_compOn", "Compressor", false);
    addFloat (l, "bass_compThresh", "Comp Threshold", -60, 0, -18, "dB", 0, [] (float v, int) { return juce::String (v, 1) + " dB"; });
    addFloat (l, "bass_compRatio", "Comp Ratio", 1, 100, 4, ":1", 8, [] (float v, int) { return juce::String (v, 1) + ":1"; });
    addFloat (l, "bass_compKnee", "Comp Knee", 0, 100, 50, "%");
    addFloat (l, "bass_compAttack", "Comp Attack", 0.1f, 300, 10, "ms", 10,
              [] (float v, int) { return v < 1.0f ? juce::String (juce::roundToInt (v * 1000.0f)) + " us" : juce::String (v, v < 10.0f ? 1 : 0) + " ms"; });
    addFloat (l, "bass_compRelease", "Comp Release", 10, 4000, 150, "ms", 300,
              [] (float v, int) { return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " s" : juce::String (v, 0) + " ms"; });
    addFloat (l, "bass_compOutput", "Comp Output", 0, 30, 0, "dB", 0, [] (float v, int) { return juce::String (v, 1) + " dB"; });
    addFloat (l, "bass_compMix", "Comp Mix", 0, 100, 100, "%");

    addBool (l, "bass_hypeOn", "Hype", false);
    addFloat (l, "bass_hypeHigh", "Hype High", -100, 100, 0, "%");
    addFloat (l, "bass_hypeLow", "Hype Low", -100, 100, 0, "%");

    // LFOs (LFO 1's ids have no number, so sets from before LFO 2 keep theirs)
    juce::StringArray targets { "None" };
    for (const auto& t : lfoTargets()) targets.add (t.name);
    for (int lfo = 0; lfo < numLfos; ++lfo)
    {
        const juce::String n = "LFO" + juce::String (lfo == 0 ? "" : " 2");
        auto id = [lfo] (const char* name) { return lfoParamId (lfo, name); };
        addChoice (l, id ("Shape"), n + " Shape", lfoShapeNames(), 0);
        addBool (l, id ("Sync"), n + " Sync", true);
        addFloat (l, id ("Rate"), n + " Rate", 0.01f, 40, 2, "Hz", 2,
                  [] (float v, int) { return juce::String (v, v < 1.0f ? 2 : 1) + " Hz"; });
        addChoice (l, id ("Note"), n + " Note", lfoNoteNames(), lfo == 0 ? 11 : 3);
        addFloat (l, id ("Depth"), n + " Depth", 0, 100, 100, "%");
        addFloat (l, id ("Phase"), n + " Phase", 0, 360, 0, "deg", 0,
                  [] (float v, int) { return juce::String (juce::roundToInt (v)) + juce::String::fromUTF8 ("\xc2\xb0"); });
        addBool (l, id ("Retrig"), n + " Retrig", false);
        addFloat (l, id ("Fade"), n + " Fade In", 0, 4000, 0, "ms", 500,
                  [] (float v, int) { return v < 0.5f ? juce::String ("Off") : v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " s" : juce::String (juce::roundToInt (v)) + " ms"; });
        for (int i = 0; i < lfoSlots; ++i)
        {
            addChoice (l, lfoSlotTargetId (lfo, i), n + " Target " + juce::String (i + 1), targets, 0);
            addFloat (l, lfoSlotAmountId (lfo, i), n + " Amount " + juce::String (i + 1), -100, 100, 50, "%");
        }
    }
}

const std::vector<BassSynth::LfoTarget>& BassSynth::lfoTargets()
{
    // append only: a session or preset stores a target as its place here
    static const std::vector<LfoTarget> t {
        { "bass_cutoff", "LP cutoff" }, { "bass_reso", "Reso" }, { "bass_filterEnv", "Filter env" }, { "bass_hp", "HP cutoff" },
        { "bass_wave", "Waveform" }, { "bass_sub", "Sub-octave" }, { "bass_fifth", "Fifth" }, { "bass_boost", "Boost" },
        { "bass_boostFreq", "Boost freq" }, { "bass_boostEnvGain", "Boost env gain" }, { "bass_boostEnvFreq", "Boost env freq" },
        { "bass_drive", "Drive" }, { "bass_level", "Level" }, { "bass_glide", "Glide time" }, { "bass_octave", "Octave" },
        { "bass_bend", "Bend range" }, { "bass_velAmp", "Vel amp" }, { "bass_velFilter", "Vel filter" }, { "bass_velBoost", "Vel boost" },
        { "bass_attack", "Amp attack" }, { "bass_ampDecay", "Amp decay" }, { "bass_filterDecay", "Filter decay" },
        { "bass_pitchMod", "Pitch mod" },
        { "bass_chorusRate", "Chorus rate" }, { "bass_chorusDepth", "Chorus depth" }, { "bass_chorusMix", "Chorus mix" },
        { "bass_delayTime", "Delay time" }, { "bass_delayNote", "Delay note" }, { "bass_delayRatio", "Delay ratio" },
        { "bass_delayHpf", "Delay HPF" }, { "bass_delayFeedback", "Delay feedback" }, { "bass_delayDamp", "Delay damp" },
        { "bass_delayReso", "Delay reso" }, { "bass_delayResoFreq", "Delay reso freq" }, { "bass_delayWidth", "Delay width" },
        { "bass_delayMix", "Delay mix" },
        { "bass_compThresh", "Comp threshold" }, { "bass_compRatio", "Comp ratio" }, { "bass_compKnee", "Comp knee" },
        { "bass_compAttack", "Comp attack" }, { "bass_compRelease", "Comp release" }, { "bass_compOutput", "Comp output" },
        { "bass_compMix", "Comp mix" }, { "bass_hypeHigh", "Hype high" }, { "bass_hypeLow", "Hype low" },
    };
    return t;
}

int BassSynth::lfoTargetIndex (const juce::String& id)
{
    const auto& t = lfoTargets();
    for (size_t i = 0; i < t.size(); ++i)
        if (id == t[i].id) return (int) i + 1;
    return 0;
}

const juce::StringArray& BassSynth::lfoShapeNames()
{
    static const juce::StringArray names { "Sine", "Triangle", "Saw up", "Saw down", "Square", "Random", "Wander" };
    return names;
}

const juce::StringArray& BassSynth::lfoNoteNames()
{
    static const juce::StringArray names { "8 bars", "4 bars", "2 bars", "1 bar", "1/2D", "1/2", "1/2T", "1/4D", "1/4", "1/4T",
                                           "1/8D", "1/8", "1/8T", "1/16D", "1/16", "1/16T", "1/32" };
    return names;
}

double BassSynth::lfoNoteBeats (int index)
{
    static const double beats[] { 32.0, 16.0, 8.0, 4.0, 3.0, 2.0, 4.0 / 3.0, 1.5, 1.0, 2.0 / 3.0,
                                  0.75, 0.5, 1.0 / 3.0, 0.375, 0.25, 1.0 / 6.0, 0.125 };
    return beats[juce::jlimit (0, 16, index)];
}

float BassSynth::lfoShapeAt (int shape, float t)
{
    t = (float) wrap (t);
    switch (shape)
    {
        case 0:  return std::sin (juce::MathConstants<float>::twoPi * t);
        case 1:  return t < 0.25f ? 4.0f * t : t < 0.75f ? 2.0f - 4.0f * t : 4.0f * t - 4.0f;
        case 2:  return 2.0f * t - 1.0f;
        case 3:  return 1.0f - 2.0f * t;
        case 4:  return t < 0.5f ? 1.0f : -1.0f;
        case 5:  { static const float steps[] { 0.6f, -0.3f, 0.9f, -0.8f }; return steps[juce::jlimit (0, 3, (int) (t * 4.0f))]; }
        default: { static const float pts[] { -0.2f, 0.7f, -0.6f, 0.4f, -0.2f };
                   const float x = t * 4.0f; const int i = juce::jlimit (0, 3, (int) x); const float f = x - (float) i;
                   const float e = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::pi * f);
                   return pts[i] + (pts[i + 1] - pts[i]) * e; }
    }
}

template <typename Get>
void BassSynth::bind (P& p, Get&& get)
{
    p.velAmp = get ("bass_velAmp"); p.velFilter = get ("bass_velFilter"); p.velBoost = get ("bass_velBoost");
    p.octave = get ("bass_octave");
    p.bend = get ("bass_bend"); p.glide = get ("bass_glide"); p.level = get ("bass_level");
    p.phase = get ("bass_phase"); p.wave = get ("bass_wave"); p.sub = get ("bass_sub"); p.fifth = get ("bass_fifth");
    p.boost = get ("bass_boost"); p.boostFreq = get ("bass_boostFreq");
    p.boostEnvGain = get ("bass_boostEnvGain"); p.boostEnvFreq = get ("bass_boostEnvFreq");
    p.cutoff = get ("bass_cutoff"); p.reso = get ("bass_reso"); p.filterEnv = get ("bass_filterEnv"); p.hp = get ("bass_hp");
    p.attack = get ("bass_attack"); p.ampDecay = get ("bass_ampDecay"); p.filterDecay = get ("bass_filterDecay");
    p.pitchMod = get ("bass_pitchMod"); p.retrig = get ("bass_retrig");
    p.driveType = get ("bass_driveType"); p.drive = get ("bass_drive");
    p.chorusOn = get ("bass_chorusOn"); p.chorusRate = get ("bass_chorusRate"); p.chorusDepth = get ("bass_chorusDepth");
    p.chorusMix = get ("bass_chorusMix");
    p.delayOn = get ("bass_delayOn"); p.delaySync = get ("bass_delaySync"); p.delayTime = get ("bass_delayTime");
    p.delayNote = get ("bass_delayNote"); p.delayRatio = get ("bass_delayRatio"); p.delayHpf = get ("bass_delayHpf");
    p.delayFeedback = get ("bass_delayFeedback"); p.delayDamp = get ("bass_delayDamp"); p.delayReso = get ("bass_delayReso");
    p.delayResoFreq = get ("bass_delayResoFreq"); p.delayWidth = get ("bass_delayWidth"); p.delayMix = get ("bass_delayMix");
    p.compOn = get ("bass_compOn"); p.compThresh = get ("bass_compThresh"); p.compRatio = get ("bass_compRatio");
    p.compKnee = get ("bass_compKnee"); p.compAttack = get ("bass_compAttack"); p.compRelease = get ("bass_compRelease");
    p.compOutput = get ("bass_compOutput"); p.compMix = get ("bass_compMix");
    p.hypeOn = get ("bass_hypeOn"); p.hypeHigh = get ("bass_hypeHigh"); p.hypeLow = get ("bass_hypeLow");
    for (int lfo = 0; lfo < numLfos; ++lfo)
    {
        auto& L = p.lfo[(size_t) lfo];
        auto id = [lfo, &get] (const char* name) { return get (lfoParamId (lfo, name).toRawUTF8()); };
        L.shape = id ("Shape"); L.sync = id ("Sync"); L.rate = id ("Rate"); L.note = id ("Note");
        L.depth = id ("Depth"); L.phase = id ("Phase"); L.retrig = id ("Retrig"); L.fade = id ("Fade");
        for (int i = 0; i < lfoSlots; ++i)
        {
            L.target[(size_t) i] = get (lfoSlotTargetId (lfo, i).toRawUTF8());
            L.amount[(size_t) i] = get (lfoSlotAmountId (lfo, i).toRawUTF8());
        }
    }
}

void BassSynth::attach (juce::AudioProcessorValueTreeState& s)
{
    bind (live, [&s] (const char* id)
    {
        auto* v = s.getRawParameterValue (id);
        jassert (v != nullptr);
        return v;
    });
    const auto& ids = soundIds();
    jassert (ids.size() <= maxSoundValues);
    liveValues.clear();
    for (int i = 0; i < ids.size(); ++i)
    {
        auto* v = s.getRawParameterValue (ids[i]);
        liveValues.push_back (v);
        if (v != nullptr) ownValues[(size_t) i].store (v->load());
    }
    bind (own, [this, &ids] (const char* id) { return &ownValues[(size_t) juce::jmax (0, ids.indexOf (id))]; });
    ownTargets.clear();
    for (const auto& t : lfoTargets())
    {
        const int i = ids.indexOf (t.id);
        ownTargets.push_back (i >= 0 ? &ownValues[(size_t) i] : nullptr);
    }
    pp = &live;
    targetInfo.clear();
    for (const auto& t : lfoTargets())
        targetInfo.push_back ({ s.getRawParameterValue (t.id), s.getParameter (t.id) });
}

//==============================================================================
float BassSynth::val (const std::atomic<float>* a) const noexcept
{
    const float base = a->load (std::memory_order_relaxed);
    juce::RangedAudioParameter* param = nullptr;
    float offset = 0.0f;
    for (int i = 0; i < numActiveMods; ++i)
        if (activeMods[(size_t) i].raw == a)
        {
            param = activeMods[(size_t) i].param;
            offset += activeMods[(size_t) i].offset;
        }
    if (param == nullptr) return base;
    return param->convertFrom0to1 (juce::jlimit (0.0f, 1.0f, param->convertTo0to1 (base) + offset));
}

float BassSynth::nextRandom() noexcept
{
    randomState ^= randomState << 13;
    randomState ^= randomState >> 17;
    randomState ^= randomState << 5;
    return (float) (randomState & 0xffffff) / (float) 0x7fffff - 1.0f;
}

void BassSynth::advanceLfos (int numSamples)
{
    numActiveMods = 0;
    for (int lfo = 0; lfo < numLfos; ++lfo)
    {
        const auto& L = pp->lfo[(size_t) lfo];
        auto& st = lfos[(size_t) lfo];
        const bool sync = L.sync->load() > 0.5f, retrig = L.retrig->load() > 0.5f;
        const double beats = lfoNoteBeats (juce::roundToInt (L.note->load()));
        const double hz = sync ? tempo / 60.0 / beats : (double) L.rate->load();
        const double offset = L.phase->load() / 360.0;

        // where in the cycle: locked to the song while Live plays (synced, free), else running on its own
        double ph;
        if (sync && ! retrig && songPlaying) ph = wrap (songPpq / beats + offset);
        else ph = wrap (st.cycle + offset);
        st.cycle = wrap (st.cycle + hz * numSamples / sr);

        const int shape = juce::roundToInt (L.shape->load());
        if (ph < st.lastPhase - 0.5 || (shape >= 5 && st.randomTo == st.randomFrom))   // a new cycle: next random value
        {
            st.randomFrom = st.randomTo;
            st.randomTo = nextRandom();
            st.held = st.randomTo;
        }
        st.lastPhase = ph;

        float out;
        if (shape == 5)      out = st.held;
        else if (shape == 6) out = st.randomFrom + (st.randomTo - st.randomFrom) * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::pi * (float) ph));
        else                 out = lfoShapeAt (shape, (float) ph);

        const float fadeMs = L.fade->load();
        if (fadeMs < 0.5f) st.fadeGain = 1.0f;
        else st.fadeGain = juce::jmin (1.0f, st.fadeGain + (float) (numSamples / (fadeMs * 0.001 * sr)));
        out *= L.depth->load() / 100.0f * st.fadeGain;

        st.shown.store (out, std::memory_order_relaxed);
        st.phaseShown.store ((float) ph, std::memory_order_relaxed);

        for (int i = 0; i < lfoSlots; ++i)
        {
            const int t = juce::roundToInt (L.target[(size_t) i]->load()) - 1;
            if (t < 0 || t >= (int) targetInfo.size() || targetInfo[(size_t) t].param == nullptr) continue;
            const auto* raw = pp == &live ? targetInfo[(size_t) t].raw : ownTargets[(size_t) t];
            if (raw == nullptr) continue;
            activeMods[(size_t) numActiveMods++] = { raw, targetInfo[(size_t) t].param,
                                                     out * lfoSwing (L.amount[(size_t) i]->load()) };
        }
    }
    if (songPlaying) songPpq += tempo / 60.0 * numSamples / sr;
}

juce::StringArray BassSynth::parameterIds (juce::AudioProcessorValueTreeState& s)
{
    juce::StringArray ids;
    for (auto* param : s.processor.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (param))
            if (withId->paramID.startsWith ("bass_"))
                ids.add (withId->paramID);
    return ids;
}

const juce::StringArray& BassSynth::delayNoteNames()
{
    static const juce::StringArray names { "1/32", "1/16T", "1/16", "1/16D", "1/8T", "1/8", "1/8D",
                                           "1/4T", "1/4", "1/4D", "2/4", "3/4", "4/4", "8/4" };
    return names;
}

double BassSynth::delayNoteBeats (int index)
{
    static const double beats[] { 0.125, 0.25 * 2.0 / 3.0, 0.25, 0.375, 0.5 * 2.0 / 3.0, 0.5, 0.75,
                                  2.0 / 3.0, 1.0, 1.5, 2.0, 3.0, 4.0, 8.0 };
    return beats[juce::jlimit (0, 13, index)];
}

float BassSynth::shapeAt (float m, float t)
{
    auto shape = [t] (int s)
    {
        switch (s)
        {
            case 0:  { const float a = 2.0f * t - 1.0f, b = 2.0f * (float) wrap (2.0 * t) - 1.0f; return 0.5f * (a + b); }
            case 1:  return 2.0f * t - 1.0f;
            case 2:  return t < 0.5f ? 1.0f : -1.0f;
            default: return std::sin (juce::MathConstants<float>::twoPi * t);
        }
    };
    m = juce::jlimit (0.0f, 3.0f, m);
    const int i = juce::jmin (2, (int) m);
    const float f = m - (float) i;
    return shape (i) * (1.0f - f) + shape (i + 1) * f;
}

juce::String BassSynth::waveName (float m)
{
    static const char* names[] { "Saw Octave", "Saw", "Square", "Sine" };
    m = juce::jlimit (0.0f, 3.0f, m);
    const int nearest = juce::roundToInt (m);
    if (std::abs (m - (float) nearest) < 0.04f) return names[nearest];
    const int i = juce::jmin (2, (int) m);
    return juce::String (names[i]) + " > " + names[i + 1] + " " + juce::String (juce::roundToInt ((m - (float) i) * 100.0f)) + "%";
}

//==============================================================================
void BassSynth::Biquad::setPeak (double fs, double f, double q, double gainDb) noexcept
{
    const double A = std::pow (10.0, gainDb / 40.0), w = twoPi * f / fs, alpha = std::sin (w) / (2.0 * q), c = std::cos (w);
    const double a0 = 1.0 + alpha / A;
    b0 = (float) ((1.0 + alpha * A) / a0); b1 = (float) (-2.0 * c / a0); b2 = (float) ((1.0 - alpha * A) / a0);
    a1 = (float) (-2.0 * c / a0); a2 = (float) ((1.0 - alpha / A) / a0);
}

void BassSynth::Biquad::setLowShelf (double fs, double f, double gainDb) noexcept
{
    const double A = std::pow (10.0, gainDb / 40.0), w = twoPi * f / fs, c = std::cos (w);
    const double alpha = std::sin (w) / 2.0 * std::sqrt (2.0), sq = 2.0 * std::sqrt (A) * alpha;
    const double a0 = (A + 1) + (A - 1) * c + sq;
    b0 = (float) (A * ((A + 1) - (A - 1) * c + sq) / a0);
    b1 = (float) (2 * A * ((A - 1) - (A + 1) * c) / a0);
    b2 = (float) (A * ((A + 1) - (A - 1) * c - sq) / a0);
    a1 = (float) (-2 * ((A - 1) + (A + 1) * c) / a0);
    a2 = (float) (((A + 1) + (A - 1) * c - sq) / a0);
}

void BassSynth::Biquad::setHighShelf (double fs, double f, double gainDb) noexcept
{
    const double A = std::pow (10.0, gainDb / 40.0), w = twoPi * f / fs, c = std::cos (w);
    const double alpha = std::sin (w) / 2.0 * std::sqrt (2.0), sq = 2.0 * std::sqrt (A) * alpha;
    const double a0 = (A + 1) - (A - 1) * c + sq;
    b0 = (float) (A * ((A + 1) + (A - 1) * c + sq) / a0);
    b1 = (float) (-2 * A * ((A - 1) + (A + 1) * c) / a0);
    b2 = (float) (A * ((A + 1) + (A - 1) * c - sq) / a0);
    a1 = (float) (2 * ((A - 1) - (A + 1) * c) / a0);
    a2 = (float) (((A + 1) - (A - 1) * c - sq) / a0);
}

void BassSynth::Biquad::setBandPass (double fs, double f, double q) noexcept
{
    const double w = twoPi * f / fs, alpha = std::sin (w) / (2.0 * q), c = std::cos (w), a0 = 1.0 + alpha;
    b0 = (float) (alpha / a0); b1 = 0.0f; b2 = (float) (-alpha / a0);
    a1 = (float) (-2.0 * c / a0); a2 = (float) ((1.0 - alpha) / a0);
}

//==============================================================================
void BassSynth::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 44100.0;
    for (auto& b : chorusBuf) b.assign ((size_t) (sr * 0.05) + 4, 0.0f);
    for (auto& b : delayBuf)  b.assign ((size_t) (sr * 10.0) + 4, 0.0f);
    lastHypeLow = lastHypeHigh = 1000.0f;
    lastResoFreq = -1.0f;
    reset();
}

void BassSynth::reset()
{
    numHeld = 0;
    voiceOn = false;
    ampStage = 0;
    ampEnv = modEnv = punch = 0.0f;
    phase = subPhase = fifthPhase = 0.0;
    for (auto& s : lp) s = 0.0f;
    hpState = 0.0f;
    boostEq.clear();
    for (auto& b : chorusBuf) std::fill (b.begin(), b.end(), 0.0f);
    for (auto& b : delayBuf)  std::fill (b.begin(), b.end(), 0.0f);
    for (int c = 0; c < 2; ++c)
    {
        delayHpState[c] = delayDampState[c] = 0.0f;
        delayResoBp[c].clear(); hypeLowShelf[c].clear(); hypeHighShelf[c].clear();
    }
    delayTimeL = delayTimeR = 0.0f;
    compEnvDb = 0.0f;
    compInEnergy = compOutEnergy = 0.0f;
    compMakeup = 1.0f;
    for (int c = 0; c < 2; ++c) compDcX[c] = compDcY[c] = 0.0f;
    tailLeft = 0;
}

//==============================================================================
void BassSynth::noteOn (int note, float vel)
{
    // move it to the top of the held stack
    for (int i = 0; i < numHeld; ++i)
        if (held[(size_t) i] == note)
        {
            for (int j = i; j < numHeld - 1; ++j) held[(size_t) j] = held[(size_t) j + 1];
            --numHeld;
            break;
        }
    if (numHeld == (int) held.size())
    {
        for (int j = 0; j < numHeld - 1; ++j) held[(size_t) j] = held[(size_t) j + 1];
        --numHeld;
    }
    held[(size_t) numHeld++] = note;
    startNote (note, vel, numHeld > 1 && ampStage != 0);
}

void BassSynth::noteOff (int note)
{
    bool found = false;
    for (int i = 0; i < numHeld; ++i)
        if (held[(size_t) i] == note)
        {
            for (int j = i; j < numHeld - 1; ++j) held[(size_t) j] = held[(size_t) j + 1];
            --numHeld;
            found = true;
            break;
        }
    if (! found || note != currentNote || ! voiceOn) return;

    if (numHeld > 0)
        startNote (held[(size_t) numHeld - 1], velocity, ampStage != 0);   // back to the key still held
    else
    {
        voiceOn = false;
        if (ampStage != 0) ampStage = 3;
    }
}

void BassSynth::allNotesOff()
{
    numHeld = 0;
    voiceOn = false;
    if (ampStage != 0) ampStage = 3;
}

void BassSynth::pitchBend (int value)
{
    bendSemis = (float) juce::jlimit (-1.0, 1.0, (value - 8192) / 8192.0);   // scaled by the bend range per sample
}

void BassSynth::startNote (int note, float vel, bool legato)
{
    currentNote = note;
    octaveShift = octaveShiftNow();
    targetPitch = juce::jlimit (0, 127, note + octaveShift);
    if (ampStage == 0) pitch = note;          // nothing sounding: no glide

    const bool retrigger = ! legato || val (pp->retrig) > 0.5f;
    if (retrigger)
    {
        velocity = vel;
        const int startPhase = juce::roundToInt (val (pp->phase));
        if (startPhase != 0)
        {
            const double ph = startPhase == 1 ? 0.0 : 0.5;
            phase = subPhase = fifthPhase = ph;
        }
        ampStage = 1;
        modEnv = 1.0f;
        punch = 1.0f;
        for (int lfo = 0; lfo < numLfos; ++lfo)
        {
            auto& st = lfos[(size_t) lfo];
            if (pp->lfo[(size_t) lfo].retrig->load() > 0.5f) { st.cycle = 0.0; st.lastPhase = 1.0; }
            if (! legato) st.fadeGain = 0.0f;
        }
    }
    voiceOn = true;
}

//==============================================================================
void BassSynth::updateBlockSettings()
{
    // the Octave dial moves a held note too (it glides there)
    octaveShift = octaveShiftNow();
    if (voiceOn) targetPitch = juce::jlimit (0, 127, currentNote + octaveShift);

    velAmp = val (pp->velAmp) / 100.0f;
    velFilter = val (pp->velFilter) / 100.0f;
    velBoost = val (pp->velBoost) / 100.0f;
    morph = val (pp->wave);
    subAmt = val (pp->sub) / 100.0f;
    fifthAmt = val (pp->fifth) / 100.0f;
    boostDb = val (pp->boost);
    boostFreqMul = val (pp->boostFreq);
    boostEnvGain = val (pp->boostEnvGain) / 100.0f;
    boostEnvFreq = val (pp->boostEnvFreq) / 100.0f;
    cutoffHz = val (pp->cutoff);
    resoK = val (pp->reso) / 100.0f * 3.9f;
    filterEnvAmt = val (pp->filterEnv) / 100.0f;
    hpG = onePoleCoef (val (pp->hp), sr);
    pitchModSt = val (pp->pitchMod) / 100.0f * 24.0f;

    glideCoef = (float) (1.0 - std::exp (-4.6 / (val (pp->glide) * 0.001 * sr)));

    const float lvl = val (pp->level);
    levelGain = lvl <= -59.95f ? 0.0f : juce::Decibels::decibelsToGain (lvl);

    const float drv = val (pp->drive) / 100.0f;
    driveAmt = drv;
    driveGain = juce::Decibels::decibelsToGain (drv * 36.0f);
    clipDrive = val (pp->driveType) > 0.5f;

    // amp envelope
    const float a = val (pp->attack) / 100.0f;
    const float soft = juce::jmax (0.0f, -a), hard = juce::jmax (0.0f, a);
    const double attackSeconds = 0.0008 + (double) (soft * soft) * 0.6;
    attackCoef = (float) (1.0 / (attackSeconds * sr));
    punchAmt = hard * 1.5f;
    punchCoef = decayCoefFor (0.03, sr);

    const float d = val (pp->ampDecay) / 100.0f;
    holdSustain = d >= 0.999f;
    decayCoef = decayCoefFor (0.03 * std::pow (10.0 / 0.03, (double) d), sr);
    releaseCoef = decayCoefFor (0.025, sr);

    const float fd = val (pp->filterDecay) / 100.0f;
    modDecayCoef = decayCoefFor (0.02 * std::pow (4.0 / 0.02, (double) fd), sr);
}

float BassSynth::oscillator (double& ph, double dt) const noexcept
{
    const float m = juce::jlimit (0.0f, 3.0f, morph);
    const int i = juce::jmin (2, (int) m);
    const float f = m - (float) i;
    float out = shapeBl (i, ph, dt);
    if (f > 0.0001f) out += (shapeBl (i + 1, ph, dt) - out) * f;
    ph += dt;
    if (ph >= 1.0) ph -= 1.0;
    return out;
}

float BassSynth::renderVoiceSample()
{
    pitch += (targetPitch - pitch) * glideCoef;
    const double semis = pitch + bendSemis * val (pp->bend) + pitchModSt * modEnv;
    const double freq = 440.0 * std::exp2 ((semis - 69.0) / 12.0);
    const double dt = juce::jlimit (1.0e-6, 0.45, freq / sr);

    float x = oscillator (phase, dt);
    if (subAmt > 0.0f)
    {
        x += subAmt * squareBl (subPhase, dt * 0.5);
    }
    subPhase += dt * 0.5;
    if (subPhase >= 1.0) subPhase -= 1.0;
    if (fifthAmt > 0.0f)
        x += fifthAmt * 0.8f * oscillator (fifthPhase, juce::jmin (0.45, dt * 1.4983));
    else
        fifthPhase = wrap (fifthPhase + dt * 1.4983);
    x /= 1.0f + 0.5f * (subAmt + fifthAmt);

    // Boost: a peak that follows the note
    if (--boostCountdown <= 0)
    {
        boostCountdown = 32;
        const float velF = 1.0f - velBoost + velBoost * velocity;
        float gain = boostDb * velF;
        if (boostEnvGain > 0.0f) gain *= (1.0f - boostEnvGain) + boostEnvGain * modEnv;
        const double f = freq * boostFreqMul * (1.0 + boostEnvFreq * 3.0 * modEnv);
        boostEq.setPeak (sr, juce::jlimit (20.0, sr * 0.45, f), 1.4, gain);
    }
    x = boostEq.process (x);

    // 24 dB low-pass (ladder style, saturating input)
    const float velF = 1.0f - velFilter + velFilter * velocity;
    const double cut = juce::jlimit (20.0, sr * 0.42, (double) cutoffHz * std::exp2 ((double) (filterEnvAmt * velF * 7.0f * modEnv)));
    const float g = (float) (1.0 - std::exp (-twoPi * cut / sr));
    const float in = std::tanh (0.8f * x - resoK * lp[3]);
    lp[0] += g * (in - lp[0]);
    lp[1] += g * (lp[0] - lp[1]);
    lp[2] += g * (lp[1] - lp[2]);
    lp[3] += g * (lp[2] - lp[3]);
    x = lp[3] * (1.0f + resoK * 0.35f);

    // high-pass
    hpState += hpG * (x - hpState);
    x -= hpState;

    // drive
    if (driveAmt > 0.0f)
    {
        const float driven = x * driveGain;
        x = clipDrive ? juce::jlimit (-0.9f, 0.9f, driven) : std::tanh (driven);
    }

    // envelopes
    switch (ampStage)
    {
        case 1:
            ampEnv += attackCoef;
            if (ampEnv >= 1.0f) { ampEnv = 1.0f; ampStage = 2; }
            break;
        case 2:
            if (! holdSustain)
            {
                ampEnv *= decayCoef;
                if (ampEnv < 1.0e-4f) { ampEnv = 0.0f; ampStage = 0; }
            }
            break;
        case 3:
            ampEnv *= releaseCoef;
            if (ampEnv < 1.0e-4f) { ampEnv = 0.0f; ampStage = 0; }
            break;
        default: break;
    }
    modEnv *= modDecayCoef;
    punch *= punchCoef;

    const float vel = 1.0f - velAmp + velAmp * velocity;
    return x * ampEnv * (1.0f + punchAmt * punch) * vel;
}

//==============================================================================
void BassSynth::render (float* left, float* right, int numSamples)
{
    if (chorusBuf[0].empty()) return;   // not prepared
    // in short chunks, so the LFO moves its targets smoothly whatever the host's block size
    constexpr int chunk = 32;
    for (int done = 0; done < numSamples; done += chunk)
    {
        const int n = juce::jmin (chunk, numSamples - done);
        advanceLfos (n);
        renderChunk (left + done, right + done, n);
    }
}

void BassSynth::renderChunk (float* left, float* right, int numSamples)
{
    updateBlockSettings();

    const bool chorusOn = val (pp->chorusOn) > 0.5f, delayOn = val (pp->delayOn) > 0.5f,
               compOn = val (pp->compOn) > 0.5f, hypeOn = val (pp->hypeOn) > 0.5f;

    // chorus
    const double lfoInc = val (pp->chorusRate) / sr;
    const float chDepth = val (pp->chorusDepth) / 100.0f, chMix = val (pp->chorusMix) / 100.0f;
    const int chSize = (int) chorusBuf[0].size();

    // delay
    const int dSize = (int) delayBuf[0].size();
    double delaySeconds = val (pp->delaySync) > 0.5f ? delayNoteBeats (juce::roundToInt (val (pp->delayNote))) * 60.0 / tempo
                                                      : val (pp->delayTime) * 0.001;
    const float ratio = val (pp->delayRatio) / 100.0f;
    const double baseSamples = juce::jlimit (1.0, (double) dSize - 4.0, delaySeconds * sr);
    const float targetL = (float) (baseSamples * (ratio < 0.0f ? 1.0f + ratio * 0.5f : 1.0f));
    const float targetR = (float) (baseSamples * (ratio > 0.0f ? 1.0f - ratio * 0.5f : 1.0f));
    if (delayTimeL <= 0.0f) { delayTimeL = targetL; delayTimeR = targetR; }
    const float dHp = onePoleCoef (val (pp->delayHpf), sr), dDamp = onePoleCoef (val (pp->delayDamp), sr);
    const float dFb = val (pp->delayFeedback) / 100.0f * 0.97f, dReso = val (pp->delayReso) / 100.0f;
    const float dWidth = val (pp->delayWidth) / 100.0f, dMix = val (pp->delayMix) / 100.0f;
    if (const float rf = val (pp->delayResoFreq); std::abs (rf - lastResoFreq) > 0.5f)
    {
        lastResoFreq = rf;
        for (auto& b : delayResoBp) b.setBandPass (sr, juce::jmin ((double) rf, sr * 0.45), 4.0);
    }

    // compressor
    const float thresh = val (pp->compThresh), cRatio = juce::jmax (1.0f, val (pp->compRatio));
    const float knee = juce::jmax (0.01f, (1.0f - val (pp->compKnee) / 100.0f) * 24.0f);
    const float attC = (float) std::exp (-1.0 / (val (pp->compAttack) * 0.001 * sr));
    const float relC = (float) std::exp (-1.0 / (val (pp->compRelease) * 0.001 * sr));
    const float cOut = juce::Decibels::decibelsToGain (val (pp->compOutput)), cMix = val (pp->compMix) / 100.0f;
    // grit: a soft, slightly lopsided saturation set around the threshold, so what goes over it gets
    // rounded and thickened (more so the harder it compresses); even harmonics from the lopsidedness
    const float satRef = juce::Decibels::decibelsToGain (thresh);
    const float satBias = 0.25f, satBiasT = std::tanh (satBias), satSlope = 1.0f - satBiasT * satBiasT;
    // loudness: it matches what came in, then lifts it a little; the match moves slowly (about 300 ms),
    // so each hit is squashed fast while the body comes back up: punch
    const float energyC = (float) std::exp (-1.0 / (0.3 * sr));
    const float makeupC = (float) std::exp (-1.0 / (0.05 * sr));
    constexpr float lift = 1.33f;   // +2.5 dB
    const float dcC = 1.0f - (float) (twoPi * 10.0 / sr);

    // hype
    if (hypeOn)
    {
        const float lo = val (pp->hypeLow), hi = val (pp->hypeHigh);
        if (std::abs (lo - lastHypeLow) > 0.01f)
        {
            lastHypeLow = lo;
            for (auto& b : hypeLowShelf) b.setLowShelf (sr, 120.0, lo / 100.0 * 12.0);
        }
        if (std::abs (hi - lastHypeHigh) > 0.01f)
        {
            lastHypeHigh = hi;
            for (auto& b : hypeHighShelf) b.setHighShelf (sr, juce::jmin (5000.0, sr * 0.4), hi / 100.0 * 12.0);
        }
    }

    for (int i = 0; i < numSamples; ++i)
    {
        smoothedLevel += (levelGain - smoothedLevel) * 0.002f;
        const float v = (ampStage != 0 ? renderVoiceSample() : 0.0f) * smoothedLevel;
        float l = v, r = v;

        if (chorusOn)
        {
            chorusBuf[0][(size_t) chorusWrite] = v;
            chorusLfo += lfoInc;
            if (chorusLfo >= 1.0) chorusLfo -= 1.0;
            auto tap = [&] (double mod)
            {
                const double delay = (0.007 + chDepth * 0.005 * (0.5 + 0.5 * mod)) * sr;
                double rp = chorusWrite - delay;
                while (rp < 0) rp += chSize;
                const int i0 = (int) rp, i1 = (i0 + 1) % chSize;
                const float fr = (float) (rp - i0);
                return chorusBuf[0][(size_t) i0] * (1.0f - fr) + chorusBuf[0][(size_t) i1] * fr;
            };
            const float wl = tap (std::sin (twoPi * chorusLfo)), wr = tap (std::cos (twoPi * chorusLfo));
            chorusWrite = (chorusWrite + 1) % chSize;
            const float dry = 1.0f - std::abs (chMix);
            l = v * dry + wl * chMix;
            r = v * dry + wr * chMix;
        }

        if (delayOn)
        {
            delayTimeL += (targetL - delayTimeL) * 0.0005f;
            delayTimeR += (targetR - delayTimeR) * 0.0005f;
            float wet[2];
            const float t[2] { delayTimeL, delayTimeR }, in[2] { l, r };
            for (int c = 0; c < 2; ++c)
            {
                auto& buf = delayBuf[c];
                double rp = delayWrite - (double) t[c];
                while (rp < 0) rp += dSize;
                const int i0 = (int) rp, i1 = (i0 + 1) % dSize;
                const float fr = (float) (rp - i0);
                float y = buf[(size_t) i0] * (1.0f - fr) + buf[(size_t) i1] * fr;
                wet[c] = y;
                delayHpState[c] += dHp * (y - delayHpState[c]);
                y -= delayHpState[c];
                delayDampState[c] += dDamp * (y - delayDampState[c]);
                y = delayDampState[c];
                if (dReso > 0.0f) y = std::tanh (y + dReso * 3.0f * delayResoBp[c].process (y));
                buf[(size_t) delayWrite] = in[c] + y * dFb;
            }
            delayWrite = (delayWrite + 1) % dSize;
            const float mid = 0.5f * (wet[0] + wet[1]), side = 0.5f * (wet[0] - wet[1]) * dWidth;
            l = l * (1.0f - dMix) + (mid + side) * dMix;
            r = r * (1.0f - dMix) + (mid - side) * dMix;
        }

        if (compOn)
        {
            const float peak = juce::jmax (std::abs (l), std::abs (r));
            const float inDb = 20.0f * std::log10 (peak + 1.0e-9f);
            const float over = inDb - thresh;
            float gr = 0.0f;
            if (2.0f * over >= -knee)
            {
                if (2.0f * std::abs (over) <= knee) gr = (1.0f / cRatio - 1.0f) * (over + knee * 0.5f) * (over + knee * 0.5f) / (2.0f * knee);
                else gr = (1.0f / cRatio - 1.0f) * over;
            }
            const float c = gr < compEnvDb ? attC : relC;
            compEnvDb = c * compEnvDb + (1.0f - c) * gr;
            const float gain = juce::Decibels::decibelsToGain (compEnvDb);
            // the deeper it's compressing, the harder the grit is driven
            const float drive = 0.9f + 0.06f * juce::jmin (20.0f, -compEnvDb);
            float wet[2];
            const float in[2] { l, r };
            for (int ch = 0; ch < 2; ++ch)
            {
                const float z = in[ch] * gain / satRef * drive;
                const float sat = (std::tanh (z + satBias) - satBiasT) / satSlope;   // slope 1 at 0
                const float y = sat * satRef / drive;
                // block the DC the lopsided curve leaves
                compDcY[ch] = y - compDcX[ch] + dcC * compDcY[ch];
                compDcX[ch] = y;
                wet[ch] = compDcY[ch];
            }
            const float inE = 0.5f * (l * l + r * r), outE = 0.5f * (wet[0] * wet[0] + wet[1] * wet[1]);
            compInEnergy = energyC * compInEnergy + (1.0f - energyC) * inE;
            compOutEnergy = energyC * compOutEnergy + (1.0f - energyC) * outE;
            if (compInEnergy > 1.0e-8f)   // above about -80 dB; in silence it holds
            {
                const float target = juce::jlimit (0.5f, 48.0f, std::sqrt (compInEnergy / juce::jmax (1.0e-12f, compOutEnergy)));
                compMakeup = makeupC * compMakeup + (1.0f - makeupC) * target;
            }
            const float g = compMakeup * lift * cOut;
            l = l * (1.0f - cMix) + wet[0] * g * cMix;
            r = r * (1.0f - cMix) + wet[1] * g * cMix;
        }

        if (hypeOn)
        {
            l = hypeHighShelf[0].process (hypeLowShelf[0].process (l));
            r = hypeHighShelf[1].process (hypeLowShelf[1].process (r));
        }

        left[i] += l;
        right[i] += r;
    }
}

//==============================================================================
// Sounds a pattern carries

const juce::StringArray& BassSynth::soundIds()
{
    static const juce::StringArray ids = []
    {
        juce::StringArray out;
        static std::atomic<float> dummy;
        P scratch;
        bind (scratch, [&out] (const char* id) { out.addIfNotAlreadyThere (id); return &dummy; });
        return out;
    }();
    return ids;
}

BassSynth::Sound BassSynth::captureSound (const juce::AudioProcessorValueTreeState& s, const juce::String& preset)
{
    Sound sound;
    sound.preset = preset;
    for (const auto& id : soundIds())
    {
        const auto* v = s.getRawParameterValue (id);
        sound.values.push_back (v != nullptr ? v->load() : std::numeric_limits<float>::quiet_NaN());
    }
    return sound;
}

void BassSynth::applySound (const Sound& sound, juce::AudioProcessorValueTreeState& s)
{
    const auto& ids = soundIds();
    for (int i = 0; i < ids.size() && i < (int) sound.values.size(); ++i)
    {
        const float v = sound.values[(size_t) i];
        if (std::isnan (v)) continue;
        if (auto* param = s.getParameter (ids[i]))
            param->setValueNotifyingHost (param->convertTo0to1 (v));
    }
}

int BassSynth::octaveShiftNow() const noexcept
{
    return 12 * (fixedOctaves != followDial ? fixedOctaves : juce::roundToInt (val (pp->octave)));
}

void BassSynth::useSound (const Sound* sound, int octaves) noexcept
{
    fixedOctaves = octaves;
    if (sound == nullptr) { pp = &live; return; }
    const auto& ids = soundIds();
    for (int i = 0; i < ids.size(); ++i)
    {
        // what it didn't save plays as the knob is
        const float v = i < (int) sound->values.size() ? sound->values[(size_t) i] : std::numeric_limits<float>::quiet_NaN();
        const auto* knob = i < (int) liveValues.size() ? liveValues[(size_t) i] : nullptr;
        ownValues[(size_t) i].store (std::isnan (v) ? (knob != nullptr ? knob->load (std::memory_order_relaxed) : 0.0f) : v,
                                     std::memory_order_relaxed);
    }
    pp = &own;
}

juce::ValueTree BassSynth::Sound::toTree() const
{
    juce::ValueTree t ("BASS_SOUND");
    if (preset.isNotEmpty()) t.setProperty ("preset", preset, nullptr);
    const auto& ids = soundIds();
    for (int i = 0; i < ids.size() && i < (int) values.size(); ++i)
        if (! std::isnan (values[(size_t) i])) t.setProperty (ids[i], values[(size_t) i], nullptr);
    return t;
}

std::optional<BassSynth::Sound> BassSynth::Sound::fromTree (const juce::ValueTree& t)
{
    if (! t.hasType ("BASS_SOUND")) return std::nullopt;
    Sound sound;
    sound.preset = t.getProperty ("preset").toString();
    for (const auto& id : soundIds())
        sound.values.push_back (t.hasProperty (id) ? (float) t.getProperty (id) : std::numeric_limits<float>::quiet_NaN());
    return sound;
}
