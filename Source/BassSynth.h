#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <vector>

/** The Bass page's mono synth, modelled on the MPC's Bassline: one oscillator that morphs
    Saw octave -> Saw -> Square -> Sine, plus sub-octave and fifth, a Boost (peaking EQ that
    follows the note), a 24 dB low-pass and a high-pass, amp / filter / pitch envelopes, drive
    (Overdrive or Clip) and four effects: Chorus, Delay, Compressor and Hype.

    It plays one note at a time (last note wins; letting go of it goes back to a key still held)
    and glides between notes. All of its settings are "bass_*" parameters in the plugin's
    parameter tree, so the host can automate them. Everything here runs on the audio thread
    except the static helpers. */
class BassSynth
{
public:
    /** Adds every bass_* parameter. */
    static void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout&);
    /** Finds the parameters (call once, after the tree exists). */
    void attach (juce::AudioProcessorValueTreeState&);

    void prepare (double sampleRate);
    void reset();

    void noteOn (int note, float velocity);
    void noteOff (int note);
    void pitchBend (int value14bit);
    void allNotesOff();
    void setTempo (double bpm) noexcept { if (bpm > 0.0) tempo = bpm; }

    /** Adds the synth (with its effects) into the two channels. */
    void render (float* left, float* right, int numSamples);

    bool isSounding() const noexcept { return voiceOn || tailLeft > 0; }
    /** The note sounding (after the Octave dial), -1 = none. */
    int getCurrentNote() const noexcept { return voiceOn ? juce::jlimit (0, 127, currentNote + octaveShift) : -1; }

    //==============================================================================
    /** The oscillator's shape at a phase (0..1) for a morph position (0 Saw oct .. 3 Sine), no
        anti-aliasing: used to draw the waveform. */
    static float shapeAt (float morph, float phase);
    static juce::String waveName (float morph);
    static const juce::StringArray& delayNoteNames();
    /** Delay note lengths in quarter notes. */
    static double delayNoteBeats (int index);

    static juce::StringArray parameterIds (juce::AudioProcessorValueTreeState&);

private:
    struct P
    {
        std::atomic<float>* velAmp {}, * velFilter {}, * velBoost {}, * bend {}, * octave {}, * glide {}, * level {};
        std::atomic<float>* phase {}, * wave {}, * sub {}, * fifth {}, * boost {}, * boostFreq {}, * boostEnvGain {}, * boostEnvFreq {};
        std::atomic<float>* cutoff {}, * reso {}, * filterEnv {}, * hp {};
        std::atomic<float>* attack {}, * ampDecay {}, * filterDecay {}, * pitchMod {}, * retrig {};
        std::atomic<float>* driveType {}, * drive {};
        std::atomic<float>* chorusOn {}, * chorusRate {}, * chorusDepth {}, * chorusMix {};
        std::atomic<float>* delayOn {}, * delaySync {}, * delayTime {}, * delayNote {}, * delayRatio {}, * delayHpf {},
                          * delayFeedback {}, * delayDamp {}, * delayReso {}, * delayResoFreq {}, * delayWidth {}, * delayMix {};
        std::atomic<float>* compOn {}, * compThresh {}, * compRatio {}, * compKnee {}, * compAttack {}, * compRelease {},
                          * compOutput {}, * compMix {};
        std::atomic<float>* hypeOn {}, * hypeHigh {}, * hypeLow {};
    } p;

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
        void setPeak (double sr, double f, double q, double gainDb) noexcept;
        void setLowShelf (double sr, double f, double gainDb) noexcept;
        void setHighShelf (double sr, double f, double gainDb) noexcept;
        void setBandPass (double sr, double f, double q) noexcept;
    };

    void startNote (int note, float velocity, bool legato);
    float renderVoiceSample();
    void updateBlockSettings();
    float oscillator (double& ph, double dt) const noexcept;

    double sr = 44100.0, tempo = 120.0;

    // notes
    std::array<int, 16> held {};
    int numHeld = 0;
    bool voiceOn = false;
    int currentNote = 36;      // the key played (before the Octave dial)
    int octaveShift = 0;       // semitones
    float velocity = 1.0f;
    double pitch = 36.0, targetPitch = 36.0;   // in semitones (MIDI note numbers)
    float bendSemis = 0.0f;
    int tailLeft = 0;

    // oscillators
    double phase = 0.0, subPhase = 0.0, fifthPhase = 0.0;
    float morph = 1.0f, subAmt = 0.0f, fifthAmt = 0.0f;

    // envelopes
    float ampEnv = 0.0f;
    int ampStage = 0;                 // 0 off, 1 attack, 2 decay/sustain, 3 release
    float attackCoef = 1.0f, decayCoef = 0.0f, releaseCoef = 0.0f;
    bool holdSustain = false;
    float punch = 0.0f, punchCoef = 0.0f, punchAmt = 0.0f;
    float modEnv = 0.0f, modDecayCoef = 0.0f;   // filter / boost / pitch envelope

    // filters
    Biquad boostEq;
    int boostCountdown = 0;
    float lp[4] {};
    float hpState = 0.0f;
    float hpG = 0.0f;

    // per-block settings
    float cutoffHz = 1000.0f, resoK = 0.0f, filterEnvAmt = 0.0f, boostDb = 0.0f, boostFreqMul = 1.0f,
          boostEnvGain = 0.0f, boostEnvFreq = 0.0f, pitchModSt = 0.0f, glideCoef = 1.0f, levelGain = 1.0f,
          driveGain = 1.0f, driveAmt = 0.0f, velAmp = 0.0f, velFilter = 0.0f, velBoost = 0.0f;
    bool clipDrive = false;
    float smoothedLevel = 1.0f;

    // effects
    std::vector<float> chorusBuf[2], delayBuf[2];
    int chorusWrite = 0, delayWrite = 0;
    double chorusLfo = 0.0;
    float delayHpState[2] {}, delayDampState[2] {};
    Biquad delayResoBp[2];
    float delayTimeL = 0.0f, delayTimeR = 0.0f;   // smoothed, in samples
    float compEnvDb = 0.0f;
    Biquad hypeLowShelf[2], hypeHighShelf[2];
    float lastHypeLow = 1000.0f, lastHypeHigh = 1000.0f, lastResoFreq = -1.0f;
};
