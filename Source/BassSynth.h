#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <optional>
#include <vector>

/** The Bass page's mono synth, modelled on the MPC's Bassline: one oscillator that morphs
    Saw octave -> Saw -> Square -> Sine, plus sub-octave and fifth, a Boost (peaking EQ that
    follows the note), a 24 dB low-pass and a high-pass, amp / filter / pitch envelopes, drive
    (Overdrive or Clip) and four effects: Chorus, Delay, Compressor and Hype.

    It plays one note at a time (last note wins; letting go of it goes back to a key still held)
    and glides between notes. Two LFOs can each move up to four of the other settings (lfoSlots): each
    slot names a target and a bipolar amount, and the target's knob stays where you left it while
    the sound moves around it. All of its settings are "bass_*" parameters in the plugin's
    parameter tree, so the host can automate them. Everything here runs on the audio thread
    except the static helpers. */
class BassSynth
{
public:
    /** A bass sound: every setting the synth plays from (soundIds() order; NaN = not saved, the knob
        plays). A pattern can carry one, so it sounds as it did where it was made. */
    struct Sound
    {
        std::vector<float> values;
        juce::String preset;          // the preset it was, for its name
        juce::ValueTree toTree() const;
        static std::optional<Sound> fromTree (const juce::ValueTree&);
    };
    /** The ids of the settings a Sound holds, in its order. */
    static const juce::StringArray& soundIds();
    /** The knobs as they are now. */
    static Sound captureSound (const juce::AudioProcessorValueTreeState&, const juce::String& preset);
    /** Turns the knobs to `sound`. */
    static void applySound (const Sound&, juce::AudioProcessorValueTreeState&);
    /** Audio thread: the notes from now on play `sound` (nullptr: the knobs), moved by the Octave
        dial (`octaves` = followDial) or by a fixed number of octaves instead. Patterns play with 0:
        their notes were recorded at the pitch you heard, so the dial moves only what you play. */
    static constexpr int followDial = -100;
    void useSound (const Sound*, int octaves = followDial) noexcept;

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
    /** Where Live is (in quarter notes) while it plays: a synced LFO follows the song. */
    void setSongPosition (double ppq, bool playing) noexcept { songPpq = ppq; songPlaying = playing; }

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

    //==============================================================================
    // LFO
    static constexpr int numLfos = 2, lfoSlots = 4;
    /** An LFO's own setting: LFO 1's are bass_lfo<name>, LFO 2's bass_lfo2<name> (Shape, Sync, Rate,
        Note, Depth, Phase, Retrig, Fade). */
    static juce::String lfoParamId (int lfo, const juce::String& name) { return (lfo == 0 ? "bass_lfo" : "bass_lfo2") + name; }
    struct LfoTarget { const char* id; const char* name; };
    /** Everything the LFO can move, in a fixed order (only ever add to the end: sessions and
        presets store a target as its place in this list, 0 = none). */
    static const std::vector<LfoTarget>& lfoTargets();
    /** 1-based place of a parameter in lfoTargets(), 0 if the LFO can't move it. */
    static int lfoTargetIndex (const juce::String& paramId);
    static juce::String lfoSlotTargetId (int lfo, int slot)  { return lfoParamId (lfo, "Target" + juce::String (slot + 1)); }
    static juce::String lfoSlotAmountId (int lfo, int slot)  { return lfoParamId (lfo, "Amount" + juce::String (slot + 1)); }
    static const juce::StringArray& lfoShapeNames();
    static const juce::StringArray& lfoNoteNames();
    /** Note lengths of one LFO cycle, in quarter notes. */
    static double lfoNoteBeats (int index);
    /** An LFO shape at a phase (0..1), -1..1 (the random shapes draw a fixed example). */
    static float lfoShapeAt (int shape, float phase);

    /** The LFO's output right now, -1..1 after Depth and Fade in (for the screen and the knobs). */
    float getLfoOutput (int lfo) const noexcept { return lfos[(size_t) lfo].shown.load (std::memory_order_relaxed); }
    float getLfoPhase (int lfo) const noexcept  { return lfos[(size_t) lfo].phaseShown.load (std::memory_order_relaxed); }
    /** How far, in 0..1 of a target's range, an LFO amount moves it at full swing. */
    static float lfoSwing (float amountPercent) noexcept { return amountPercent / 100.0f * 0.5f; }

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
        struct Lfo
        {
            std::atomic<float>* shape {}, * sync {}, * rate {}, * note {}, * depth {}, * phase {}, * retrig {}, * fade {};
            std::array<std::atomic<float>*, lfoSlots> target {}, amount {};
        };
        std::array<Lfo, numLfos> lfo {};
    };
    /** Points `out` at each setting, as `get (id)` gives it. */
    template <typename Get> static void bind (P& out, Get&& get);
    P live, own;                 // the knobs; and a sound a pattern carries, copied into ownValues
    const P* pp = &live;         // what plays now
    static constexpr int maxSoundValues = 128;
    std::array<std::atomic<float>, maxSoundValues> ownValues {};
    std::vector<std::atomic<float>*> ownTargets;   // lfoTargets() in ownValues
    std::vector<std::atomic<float>*> liveValues;   // the knobs, in soundIds() order

    /** A setting, moved by the LFO if it is one of its targets. */
    float val (const std::atomic<float>* a) const noexcept;
    void renderChunk (float* left, float* right, int numSamples);
    void advanceLfos (int numSamples);
    float nextRandom() noexcept;

    struct TargetInfo { std::atomic<float>* raw = nullptr; juce::RangedAudioParameter* param = nullptr; };
    std::vector<TargetInfo> targetInfo;          // by lfoTargets() order (the knobs)
    struct ActiveMod { const std::atomic<float>* raw = nullptr; juce::RangedAudioParameter* param = nullptr; float offset = 0.0f; };
    std::array<ActiveMod, numLfos * lfoSlots> activeMods {};
    int numActiveMods = 0;

    double songPpq = 0.0;
    bool songPlaying = false;
    struct LfoState
    {
        double cycle = 0.0;                  // free-running / note-relative phase, 0..1
        float randomFrom = 0.0f, randomTo = 0.0f, held = 0.0f;
        double lastPhase = 0.0;
        float fadeGain = 1.0f;
        std::atomic<float> shown { 0.0f }, phaseShown { 0.0f };
    };
    std::array<LfoState, numLfos> lfos;
    uint32_t randomState = 0x2545F491u;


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
    int fixedOctaves = followDial;   // useSound's octaves: the dial's turn, unless a pattern plays
    int octaveShiftNow() const noexcept;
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
    // the compressor's loudness match (energy in and out, slow) and its grit's DC blocker
    float compInEnergy = 0.0f, compOutEnergy = 0.0f, compMakeup = 1.0f;
    float compDcX[2] {}, compDcY[2] {};
    Biquad hypeLowShelf[2], hypeHighShelf[2];
    float lastHypeLow = 1000.0f, lastHypeHigh = 1000.0f, lastResoFreq = -1.0f;
};
