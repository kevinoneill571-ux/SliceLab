#pragma once

#include <juce_data_structures/juce_data_structures.h>
#include <array>
#include <atomic>
#include <functional>
#include <vector>

/** SliceLab's step sequencer (the RD-8's, extended): 16 patterns of up to 64 steps. Each
    pattern has lanes, and a lane plays a drum voice, a chop of the program on screen or a
    pad of a track. The Accent lane makes every hit on its steps accented.

    Steps can be flagged for probability (play only some of the time), flam (a quieter grace
    hit just before) and repeat (2, 4 or 8 quick hits in the step). Each lane may have its own
    length (polymeter). Global swing, probability and flam amounts apply to the whole
    sequencer.

    Data is written on the message thread (under the processor's lock) and read by the audio
    thread in process(). Timing follows Live's song position when Live plays; otherwise the
    sequencer's own Play button runs it at the host tempo. */
namespace seq
{
    struct Step
    {
        bool on = false, prob = false, flam = false;
        uint8_t repeat = 1;          // 1, 2, 4 or 8 hits in the step
        bool operator== (const Step& o) const noexcept
        {
            return on == o.on && prob == o.prob && flam == o.flam && repeat == o.repeat;
        }
    };

    enum class LaneKind { accent = 0, drum = 1, chop = 2, trackPad = 3 };

    constexpr int kMaxSteps = 64;
    constexpr int kNumPatterns = 16;
    constexpr int kMaxLanes = 24;

    struct Lane
    {
        LaneKind kind = LaneKind::drum;
        int index = 0;               // drum voice, chop index or pad index
        int trackUid = 0;            // trackPad lanes
        int length = 0;              // 0 = the pattern's length
        bool mute = false, solo = false;
        std::array<Step, kMaxSteps> steps {};

        bool isSound() const noexcept { return kind != LaneKind::accent; }
        int lengthIn (int patternLength) const noexcept { return length > 0 ? length : patternLength; }
        void clear() noexcept { steps.fill (Step{}); }
    };

    enum StepSize { eighth = 0, eighthTriplet, sixteenth, sixteenthTriplet, thirtySecond, numStepSizes };
    double stepBeats (int stepSize) noexcept;
    juce::String stepSizeName (int stepSize);

    struct Pattern
    {
        int length = 16;             // 1..64
        int stepSize = sixteenth;
        std::vector<Lane> lanes;
    };

    /** A hit for the processor to play. */
    struct Event
    {
        int offset = 0;              // sample in the block
        int lane = 0;
        LaneKind kind = LaneKind::drum;
        int index = 0, trackUid = 0;
        bool accent = false;
        float level = 1.0f;          // 1 = full, lower for flam grace hits
        int lengthSamples = 0;       // for chops and pads: when to let go
    };

    /** The patterns and the engine that plays them. */
    class Sequencer
    {
    public:
        Sequencer();

        std::array<Pattern, kNumPatterns> patterns;
        std::atomic<int> current { 0 };        // pattern playing and on screen
        std::atomic<int> swing { 50 };         // 50 = straight, 25..75
        std::atomic<int> probability { 50 };   // % chance for steps flagged Prob
        std::atomic<int> flam { 8 };           // grace-hit spacing, 0..24 (x 2 ms)

        Pattern& pattern() noexcept { return patterns[(size_t) juce::jlimit (0, kNumPatterns - 1, current.load())]; }
        const Pattern& pattern() const noexcept { return patterns[(size_t) juce::jlimit (0, kNumPatterns - 1, current.load())]; }

        /** The default lanes: Accent then the 11 drum voices. */
        static std::vector<Lane> defaultLanes();

        //==============================================================================
        // Transport (UI)
        void setInternalPlay (bool on) noexcept { internalPlay.store (on); if (on) restartRequested.store (true); }
        bool isInternalPlay() const noexcept { return internalPlay.load(); }
        bool isRunning() const noexcept { return running.load (std::memory_order_relaxed); }
        bool isHostDriven() const noexcept { return hostDriven.load (std::memory_order_relaxed); }
        /** Absolute step count since the start (wrap it with the lane's length), -1 = stopped. */
        int getStep() const noexcept { return shownStep.load (std::memory_order_relaxed); }

        //==============================================================================
        /** Audio thread: writes this block's hits into `out` (in no particular order) and returns
            how many. When the host is playing, `hostPpq` is its position in beats at the block's start. */
        int process (int numSamples, double sampleRate, double bpm, bool hostPlaying, double hostPpq,
                     Event* out, int maxEvents);
        void stop() noexcept;

        //==============================================================================
        /** Saves / loads everything. `uidToIndex` / `indexToUid` translate track lanes, whose
            uids change between sessions. */
        juce::ValueTree toTree (const std::function<int (int)>& uidToIndex) const;
        void fromTree (const juce::ValueTree&, const std::function<int (int)>& indexToUid);

        static juce::String encodeSteps (const Lane&);
        static void decodeSteps (Lane&, const juce::String&);

    private:
        std::atomic<bool> internalPlay { false }, restartRequested { false };
        std::atomic<bool> running { false }, hostDriven { false };
        std::atomic<int> shownStep { -1 };
        double internalPpq = 0.0;
        bool wasHostPlaying = false;
        uint32_t salt = 1;
    };
}
