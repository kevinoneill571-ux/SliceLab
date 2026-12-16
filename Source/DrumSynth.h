#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include "HybridDrums.h"

/** The Drums page's analog drum machine: 11 voices (kick, snare, three toms / congas, rim shot /
    claves, clap / maracas, cowbell, cymbal, open hat and closed hat) plus a global Accent, and an
    FX bus (Wave Designer, then a 12 dB low/high-pass filter) that each voice can be sent to.

    The voices are models of the TR-808's voice circuits, built from the parts values in its
    service manual (June 1981) and checked against the manual's tuning table: each drum's
    resonant "bridged-T" filters, trigger pulse networks, envelopes and output filters. The kick
    follows Werner, Abel & Smith, "A Physically-Informed, Circuit-Bendable, Digital Model of the
    Roland TR-808 Bass Drum Circuit" (DAFx-14): its circuit is simulated, including the pitch
    jump on the attack and the pitch "sigh" on loud hits. Accent makes the trigger pulse taller,
    as on the hardware. See DrumSynth.cpp for the parts.

    A second machine, "Hybrid" (HybridDrums: analog drums with digital hats and cymbals), takes
    the same 11 voice slots when "drum_hybrid" is on, so patterns, MIDI, stems and the FX bus work
    the same with either. Each machine keeps its own knobs ("drum_*" and "drumh_*").

    All controls are "drum_*" parameters so the host can automate them. Audio thread only, except
    the static helpers. */
class DrumSynth
{
public:
    enum Voice { kick, snare, lowTom, midTom, hiTom, rim, clap, cowbell, cymbal, openHat, closedHat, numVoices };

    struct VoiceSettings
    {
        float level = 75.0f, tune = 50.0f, tone = 50.0f, decay = 50.0f;
        float hatDecay = 100.0f, snappy = 50.0f, attack = 50.0f, length = 40.0f;
        bool alt = false;
    };

    struct Kit
    {
        std::array<VoiceSettings, numVoices> voices {};
        float accent = 50.0f;
        bool hybrid = false;

        void applyTo (juce::AudioProcessorValueTreeState&) const;
        juce::ValueTree toTree() const;
        static Kit fromTree (const juce::ValueTree&);
    };

    /** The knobs as they are now: of the machine selected (-1), or of `machine` (0 Analog, 1 Hybrid). */
    Kit captureKit (int machine = -1) const noexcept;
    static void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout&);
    void attach (juce::AudioProcessorValueTreeState&);

    void prepare (double sampleRate);
    void reset();

    /** Starts a hit. Accented hits are louder by the Accent level; `gain` scales it (flams).
        `machine` picks the machine (0 Analog, 1 Hybrid; -1 = the saved kit's, else the one
        selected now). A saved kit for another machine is ignored: that machine's knobs play. */
    void trigger (int voice, bool accent, float gain = 1.0f, const Kit* savedKit = nullptr, int machine = -1);
    /** Adds the drums (mono, on both channels) into the buffer. Each machine has its own copy of
        the FX bus. Given `hybridLeft` / `hybridRight`, the Hybrid machine goes there instead (its
        own stem), the Analog one to `left` / `right`. For stems, `voiceOut` (numVoices mono
        buffers, null entries skipped) also gets each voice on its own, through its own copy of
        the FX bus, so a voice sounds as it does in the mix; given `hybridVoiceOut`, the Hybrid
        voices go there and `voiceOut` gets the Analog ones only. */
    void render (float* left, float* right, int numSamples, float* const* voiceOut = nullptr,
                 float* hybridLeft = nullptr, float* hybridRight = nullptr, float* const* hybridVoiceOut = nullptr);

    //==============================================================================
    /** Short id used in parameter names: "bd", "sd", "lt" ... */
    static juce::String voiceId (int voice);
    /** Name as shown on the page; `alt` = the switch's second sound (conga, claves, maracas). */
    static juce::String voiceName (int voice, bool alt = false);
    /** Does this voice have a second sound on a switch? */
    static bool hasAltSound (int voice) noexcept;
    /** Default note for a voice in the shared SliceLab map or the General MIDI map. */
    static int midiNote (int voice, bool gm = false) noexcept;
    /** Voice for a mapped MIDI note, -1 = none. */
    static int voiceForNote (int note, bool gm = false) noexcept;
    bool usesGmMidiMap() const noexcept
    {
        return isHybrid() && p.gmMidiMap != nullptr && p.gmMidiMap->load() > 0.5f;
    }
    /** Is the voice's switch on its second sound right now? (Never on the Hybrid machine.) */
    bool isAlt (int voice) const noexcept;
    /** The voice's name on one machine (0 Analog, with its switch as set; 1 Hybrid). */
    juce::String nameOn (int voice, int machine) const;
    /** The filter cutoff from the sequencer's automation (Hz), or -1 to follow the knob. Audio thread. */
    void setCutoffOverride (float hz) noexcept { cutoffOverride = hz; }
    /** Is the Hybrid machine playing? */
    bool isHybrid() const noexcept { return p.hybrid != nullptr && p.hybrid->load() > 0.5f; }
    /** The voice's name for the machine and switch in use right now. */
    juce::String nameOf (int voice) const;
    /** Hybrid parameter id for a voice's knob: "drumh_bd_tune" ... */
    static juce::String hybridParamId (int voice, const juce::String& knob);
    static bool isHat (int voice) noexcept { return voice == openHat || voice == closedHat; }
    static juce::String hatDecayParamId (int voice, bool hybrid);

    /** Hit counters for the page's voice lights. */
    uint32_t getHitCount (int voice) const noexcept { return hits[(size_t) voice].load (std::memory_order_relaxed); }

private:
    /** An analog filter given as H(s) = num(s) / den(s) (coefficients in rising powers of s, up
        to s^4), turned into a digital one with the bilinear transform. Double precision. The
        voices' filters are written straight from the circuit's parts values this way. */
    struct Analog
    {
        int n = 0;
        double b[5] {}, a[5] {}, z[5] {};
        void design (const std::array<double, 5>& num, const std::array<double, 5>& den, int order,
                     double fs, double warpHz = 0.0) noexcept;
        double process (double x) noexcept
        {
            if (n == 0) return b[0] * x;
            const double y = b[0] * x + z[0];
            for (int i = 0; i < n - 1; ++i) z[i] = b[i + 1] * x - a[i + 1] * y + z[i + 1];
            z[n - 1] = b[n] * x - a[n] * y;
            return y;
        }
        void clear() noexcept { for (auto& v : z) v = 0.0; }
    };

    /** The 1 ms trigger pulse through a voice's input network: a coupling capacitor (time
        constant `tau`, 0 = none), a divider (`ratio`) and, where the circuit has one, a diode
        that stops the far side of the capacitor swinging below -0.6 V. */
    struct PulseIn
    {
        double sampleOverTau = 0.0, ratio = 1.0, vc = 0.0, k = 0.0, mean = 1.0;
        bool clamp = false;
        void set (double tauSeconds, double divider, bool diode, double fs) noexcept;
        double step (double vTrig) noexcept;
        // The fraction can extend past the sample. Integrate both sides if the gate falls within it.
        double stepPulse (double vTrig, double highFraction) noexcept;

    private:
        double integrate (double vTrig, double decay, double average) noexcept;
    };

    struct VoiceState
    {
        bool active = false;
        bool alt = false;
        bool hasSavedSettings = false;
        float savedTone = 50.0f, savedSnappy = 50.0f, savedClapLength = 40.0f;
        float gain = 1.0f;                 // output scale: level, accent (for voices without a trigger circuit), flam
        double t = 0.0;                    // seconds since the hit
        double vTrig = 4.0;                // trigger pulse height in volts (accent makes it taller)
        double env1 = 0.0, env2 = 0.0, env3 = 0.0, c1 = 0.0, c2 = 0.0, c3 = 0.0;
        PulseIn in1, in2;
        Analog core1, core2, post1, post2, post3, post4;
        double x[6] {};                    // kick: circuit state (capacitor voltages)
        double lp = 0.0;                   // kick: tone filter
        double lpA = 0.0, toneR = 0.0, decayR = 0.0, capScale = 1.0;
        double metalOut = 0.0;             // cymbal / hats: worked out at the metal section's rate
        double metalGateSamples = 0.0;     // remaining trigger pulse at the metal section's rate
        // hats: their own copy of the six oscillators and the high band, so Tune can move them
        // (at 12 o'clock they run in step with the shared ones and sound the same)
        std::array<double, 6> ph {};
        double pitch = 1.0;
        Analog band;
        Analog dec[2];                     //   and brought down to the host rate through these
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
        // the Hybrid machine
        std::atomic<float>* hybrid {};
        std::atomic<float>* gmMidiMap {};
        std::atomic<float>* hLevel[numVoices] {};
        std::atomic<float>* hTune[numVoices] {};
        std::atomic<float>* hDecay[numVoices] {};
        std::atomic<float>* hTone {}, * hSnappy {}, * hAttack {};
        std::atomic<float>* hatDecay[2][2] {};   // machine, then open / closed
    } p;
    HybridDrums hybridDrums;

    struct HatTail
    {
        float multiplier = 1.0f, gain = 1.0f;
        int attackSamples = 0;

        void start (double amount, double sampleRate) noexcept;
        float apply (float sample) noexcept;
    };
    std::array<std::array<HatTail, 2>, 2> hatTails;  // independent tails for Analog and Hybrid

    VoiceSettings voiceSettings (int voice, bool hybrid) const noexcept;
    float renderVoice (int v, VoiceState&) noexcept;
    double renderKick (VoiceState&) noexcept;
    double renderMetal (int v, VoiceState&, double high, double low) noexcept;
    float noise() noexcept;
    float param (std::atomic<float>* a, float def) const noexcept { return a != nullptr ? a->load() : def; }
    void designMetal();
    void designBandHigh (Analog&, double pitch) const;
    static void designBand (Analog&, double Cin, double Rin, double C, double Rleg, double Rfb, double fs);

    double sr = 44100.0;
    float cutoffOverride = -1.0f;
    int kickSteps = 4;                     // kick circuit runs this many steps per sample
    std::array<VoiceState, numVoices> vs;
    std::array<std::atomic<uint32_t>, numVoices> hits {};
    uint32_t seed = 22222;

    // The six square-wave oscillators shared by the cymbal, hi-hats and (two of them) cowbell,
    // free-running as on the hardware, and the two band-pass filters the metal voices share.
    std::array<double, 6> metalPh {};
    Analog bandHigh, bandLow;
    // One white noise source, shared by the voices that use it (as on the hardware). Above 48 kHz
    // the noise and the oscillators are kept to the audible band, so the voices match at any rate.
    double noiseNow = 0.0;
    Analog noiseLp[2];
    bool bandLimit = false;
    // The oscillators, band filters and the cymbal and hats run at ~192 kHz (this many steps per
    // sample), then come down through a 22 kHz low-pass: their top octave is the same at any rate.
    int metalOver = 1;
    Analog decimate[2];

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
    FxBus bus, hybridBus;                                 // the mix: one per machine
    std::array<FxBus, numVoices> voiceBus, hybridVoiceBus; // voice stems
};
