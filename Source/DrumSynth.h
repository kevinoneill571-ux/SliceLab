#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>

/** The Drums page's analog-style drum machine, modelled on the RD-8 manual: 11 voices
    (kick, snare, three toms / congas, rim shot / claves, clap / maracas, cowbell, cymbal,
    open hat and closed hat) plus a global Accent, and an FX bus (Wave Designer, then a
    12 dB low/high-pass filter) that each voice can be sent to.

    The sounds are synthesised (oscillators, noise and filters), not samples. All controls
    are "drum_*" parameters so the host can automate them. Audio thread only, except the
    static helpers. */
class DrumSynth
{
public:
    enum Voice { kick, snare, lowTom, midTom, hiTom, rim, clap, cowbell, cymbal, openHat, closedHat, numVoices };

    static void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout&);
    void attach (juce::AudioProcessorValueTreeState&);

    void prepare (double sampleRate);
    void reset();

    /** Starts a hit. Accented hits are louder by the Accent level; `gain` scales it (flams). */
    void trigger (int voice, bool accent, float gain = 1.0f);
    /** Adds the drums (mono, on both channels) into the buffer. For stems, `voiceOut` (numVoices
        mono buffers, null entries skipped) also gets each voice on its own, through its own copy
        of the FX bus, so a voice sounds as it does in the mix. */
    void render (float* left, float* right, int numSamples, float* const* voiceOut = nullptr);

    //==============================================================================
    /** Short id used in parameter names: "bd", "sd", "lt" ... */
    static juce::String voiceId (int voice);
    /** Name as shown on the page; `alt` = the switch's second sound (conga, claves, maracas). */
    static juce::String voiceName (int voice, bool alt = false);
    /** Does this voice have a second sound on a switch? */
    static bool hasAltSound (int voice) noexcept;
    /** The RD-8's MIDI note map (kick 36, snare 40 ...). */
    static int midiNote (int voice) noexcept;
    /** Voice for a mapped MIDI note, -1 = none. */
    static int voiceForNote (int note) noexcept;
    /** Is the voice's switch on its second sound right now? */
    bool isAlt (int voice) const noexcept;

    /** Hit counters for the page's voice lights. */
    uint32_t getHitCount (int voice) const noexcept { return hits[(size_t) voice].load (std::memory_order_relaxed); }

private:
    struct Biquad
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        float process (float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void clear() noexcept { z1 = z2 = 0; }
        void set (int type, double sr, double f, double q) noexcept;   // 0 LP, 1 HP, 2 BP
    };

    struct VoiceState
    {
        bool active = false;
        bool alt = false;
        float gain = 1.0f;
        double t = 0.0;                    // seconds since the hit
        float amp = 0.0f, amp2 = 0.0f, pitchEnv = 0.0f;
        float ampCoef = 0.0f, amp2Coef = 0.0f, pitchCoef = 0.0f;
        double ph1 = 0.0, ph2 = 0.0;
        float lp = 0.0f, hp = 0.0f;
        Biquad f1, f2;
    };

    struct P
    {
        std::atomic<float>* level[numVoices] {};
        std::atomic<float>* tune[numVoices] {};
        std::atomic<float>* tone[numVoices] {};
        std::atomic<float>* decay[numVoices] {};
        std::atomic<float>* alt[numVoices] {};
        std::atomic<float>* send[numVoices] {};
        std::atomic<float>* snappy {}, * clapLength {}, * accent {}, * volume {};
        std::atomic<float>* wdAttack {}, * wdSustain {}, * fltOn {}, * fltHp {}, * fltCutoff {}, * fltReso {};
    } p;

    float renderVoice (int v, VoiceState&) noexcept;
    float noise() noexcept;
    float metal (VoiceState&) noexcept;
    float param (std::atomic<float>* a, float def) const noexcept { return a != nullptr ? a->load() : def; }

    double sr = 44100.0;
    std::array<VoiceState, numVoices> vs;
    std::array<std::atomic<uint32_t>, numVoices> hits {};
    uint32_t seed = 22222;
    std::array<double, 6> metalPh {};

    // FX bus: Wave Designer then the filter. The mix has one; stems give each voice its own.
    struct FxBus
    {
        float envFast = 0.0f, envSlow = 0.0f, envSusFast = 0.0f, envSusSlow = 0.0f;
        float ic1 = 0.0f, ic2 = 0.0f;
        float cut = 1000.0f;
        bool settled() const noexcept { return std::abs (ic1) + std::abs (ic2) < 1.0e-6f && envSusSlow < 1.0e-6f; }
    };
    struct FxCoefs
    {
        bool wdOn = false, fltOn = false, fltHp = false;
        float att = 0, sus = 0, cutTarget = 1000, reso = 0;
        float cFastA = 0, cFastR = 0, cSlowA = 0, cSusFR = 0, cSusSR = 0, cAtt1 = 0;
    };
    float processFx (FxBus&, float x, const FxCoefs&) const noexcept;
    FxBus bus;
    std::array<FxBus, numVoices> voiceBus;
};
