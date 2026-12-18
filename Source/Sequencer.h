#pragma once

#include <juce_data_structures/juce_data_structures.h>
#include "DrumSynth.h"
#include "BassSynth.h"
#include <array>
#include <atomic>
#include <functional>
#include <optional>
#include <span>
#include <vector>

/** SliceLab's step sequencer: patterns (16 to start, more as you make them) of up to 256 steps (16 bars of 16ths). Each
    pattern has lanes, and a lane plays a drum voice, a chop of the program on screen or a
    pad of a track. The Accent lane makes every hit on its steps accented.

    Steps can be flagged for probability (play only some of the time), flam (a quieter grace
    hit just before), repeat (2, 4 or 8 quick hits in the step) and random (of the voices with
    Rand on a step, one plays, picked at random each time). Each lane may have its own
    length (polymeter). Each pattern has its own swing; the probability and flam amounts
    apply to the whole sequencer.

    Data is written on the message thread (under the processor's lock) and read by the audio
    thread in process(). Timing follows Live's song position when Live plays; otherwise the
    sequencer's own Play button runs it at the host tempo. */
namespace seq
{
    struct StepHit
    {
        int step = 0;
        double phase = 0.0;      // played position within the displayed sequencer step
        double holdBeats = 0.0;  // bass; zero uses the normal step gate
        float velocity = 1.0f;
        uint8_t note = 36;
    };

    struct Step
    {
        bool on = false, prob = false, flam = false;
        uint8_t repeat = 1;          // 1, 2, 4 or 8 hits in the step
        uint8_t note = 36;           // bass lanes: the MIDI note (36 = C1 in Live)
        uint8_t ties = 1;            // bass lanes: how many steps the note lasts (1..16)
        bool rand = false;           // one of the voices with Rand on this step plays, picked at random
        bool operator== (const Step& o) const noexcept
        {
            return on == o.on && prob == o.prob && flam == o.flam && rand == o.rand && repeat == o.repeat
                && note == o.note && ties == o.ties;
        }
    };

    enum class LaneKind { accent = 0, drum = 1, chop = 2, trackPad = 3, bass = 4 };
    constexpr int kNumLaneKinds = 5;
    constexpr int kMaxTies = 16;

    constexpr int kMaxSteps = 256;           // 16 bars of 16th notes
    constexpr int kNumPatterns = 16;         // the patterns a new set starts with; more are added as needed
    constexpr int kMaxPatterns = 999;        // the most a set can have
    constexpr int kMaxLanes = 24;

    struct Lane
    {
        LaneKind kind = LaneKind::drum;
        int index = 0;               // drum voice, chop index or pad index
        int trackUid = 0;            // trackPad lanes
        int length = 0;              // 0 = the pattern's length
        bool mute = false, solo = false;
        std::array<Step, kMaxSteps> steps {};
        std::vector<StepHit> hits;     // ordered by step, retaining the notes within each step

        std::span<const StepHit> hitsAt (int step) const noexcept;
        std::span<StepHit> hitsAt (int step) noexcept;
        size_t addHit (StepHit hit);

        bool isSound() const noexcept { return kind != LaneKind::accent; }
        int lengthIn (int patternLength) const noexcept { return length > 0 ? length : patternLength; }
        void clear() noexcept { steps.fill (Step{}); hits.clear(); }
    };

    enum StepSize { eighth = 0, eighthTriplet, sixteenth, sixteenthTriplet, thirtySecond, numStepSizes };
    double stepBeats (int stepSize) noexcept;
    juce::String stepSizeName (int stepSize);
    constexpr int kSwingMin = 50, kSwingMax = 75;

    enum class RowKind { drums = 0, chops = 1, bass = 2, track = 3 };

    struct Instrument
    {
        RowKind kind;
        int trackUid = 0;
        bool operator== (const Instrument&) const noexcept = default;
    };
    Instrument instrumentOf (LaneKind, int trackUid = 0) noexcept;

    struct Pattern
    {
        Pattern() { cutoff.fill (-1); }
        int length = 16;             // 1..kMaxSteps
        int stepSize = sixteenth;
        /** Swing, applied on playback (after Quantize) to everything the pattern plays: on each
            pair of swingDivision notes the second lands this % of the way through the pair.
            50 = straight, 66 = triplet shuffle, up to 75. The first note of a pair never moves. */
        int swing = 50;
        int swingDivision = 16;      // 16 = swing the 16ths, 8 = swing the 8ths
        std::vector<Lane> lanes;
        bool drumDraft = false;      // first save of a drum part made alongside another instrument
        /** Drum patterns: the machine they play on (0 Analog, 1 Hybrid). They play that machine's
            knobs as they are: the sound belongs to the drums, not to the pattern. */
        int drumMachine = 0;
        /** The bass sound its notes play (a bassline pulled from another set brings its own); none = the
            Bass page's knobs, as they are. */
        std::optional<BassSynth::Sound> bassSound;
        /** Filter automation: the drum filter's cutoff on each step, 0..255 of the
            knob's turn, -1 = none. The value holds until the next step that has one. */
        std::array<int16_t, kMaxSteps> cutoff;
        bool hasCutoff() const noexcept { for (auto c : cutoff) if (c >= 0) return true; return false; }
    };

    /** Where a note `beat` beats after the pattern's start plays, with the pattern's swing:
        on each pair of swing notes the first stays, the second moves later, and anything in
        between (played loosely, Quantize off) is moved in proportion. */
    double swungBeat (const Pattern&, double beat) noexcept;

    //==============================================================================
    /** The Grid page's song. Each row is one instrument: the drums, the chops of the program on
        screen, the bass or one track. A block on a row plays that row's lanes of one pattern, from
        its start bar for its length (the pattern repeats to fill it). 4 beats to the bar. */
    struct Block
    {
        int pattern = 0;
        int start = 0;               // bar, from 0
        int bars = 1;
        int end() const noexcept { return start + bars; }
    };

    struct SongRow
    {
        RowKind kind = RowKind::drums;
        int trackUid = 0;            // track rows
        int machine = 0;             // drums rows: 0 = Analog, 1 = Hybrid
        /** Drums and Bass rows: 0 = the instrument's own row (made for it), 1.. = rows you add under
            it (Drums Analog 2 ..., Bass 2), so more than one of its patterns can play at once. The Bass
            2 row plays on a second bass synth (one at most: kMaxBassRows). */
        int layer = 0;
        std::vector<Block> blocks;
        bool mute = false, solo = false;

        bool owns (const Lane&) const noexcept;
        bool sameAs (RowKind k, int uid) const noexcept { return kind == k && (k != RowKind::track || trackUid == uid); }
        /** The block covering `bar`, or -1. */
        int blockAt (int bar) const noexcept;
        bool fits (int start, int bars, int ignore = -1) const noexcept;
    };

    struct Song
    {
        std::vector<SongRow> rows;
        int loopStart = 0, loopEnd = 3;   // bars, inclusive
        bool loop = false;

        /** Bars up to the end of the last block. */
        int lengthBars() const noexcept;
        bool empty() const noexcept { return lengthBars() == 0; }
    };

    /** One instrument's part of a pattern, for the pattern lists: its lanes and how many hits
        they have. The drums part includes the Accent lane and the filter automation. */
    struct PatternPart
    {
        RowKind kind = RowKind::drums;
        int trackUid = 0;            // track parts
        int hits = 0;                // steps on (bass: notes)
        int steps = 0;               // how long it plays before repeating: its longest lane, in steps
    };
    /** Bars as the pattern lists show them: "1 bar", "2 bars", "0.75 bar". */
    juce::String barsText (double bars);

    /** The parts of a pattern that have steps, in order: drums, chops, bass, then tracks as
        their lanes first appear. Empty (no parts) means nothing was recorded or entered. */
    std::vector<PatternPart> partsOf (const Pattern&, bool includeHidden = false);
    /** Which steps of the pattern have a hit on any lane (pattern length long). */
    std::vector<bool> stepsWithHits (const Pattern&);

    constexpr double kBeatsPerBar = 4.0;
    constexpr int kMaxSongBars = 999;
    constexpr int kMaxBassRows = 2;          // the bass synth and a second one

    /** How many bars a pattern takes (at least 1). */
    int patternBars (const Pattern&) noexcept;
    /** Sets a pattern's length in steps. Growing by a whole multiple repeats what's there (a 1-bar
        beat lengthened to 4 bars sounds the same); otherwise the new steps are empty. */
    void resizeRepeating (Pattern&, int steps);
    /** An empty pattern with `p`'s length, step size and swing (no lanes). */
    Pattern emptyLike (const Pattern& p);
    /** Moves every bass note of the pattern by `semitones` (kept within MIDI's 0..127). */
    void shiftBassNotes (Pattern&, int semitones);
    /** Lengthens a pattern so it reaches `step`: to the next whole repeat of what it has
        (4 bars, a step in bar 6: 8 bars), else to that step's 16. Never shortens it. */
    void extendToStep (Pattern&, int step);
    /** Does this pattern have any steps for this row's instrument? */
    bool patternHasRow (const Pattern&, const SongRow&) noexcept;
    /** The drum machine a pattern plays on: 0 Analog, 1 Hybrid. Its blocks go on that machine's Drums row. */
    int drumMachineOf (const Pattern&) noexcept;

    struct RecordingSource
    {
        LaneKind kind = LaneKind::trackPad;
        int trackUid = 0;
    };

    /** A hit on a pad or key while recording, for the message thread to write into the pattern. */
    struct RecordedHit
    {
        LaneKind kind = LaneKind::drum;
        int index = 0, trackUid = 0;
        int note = 0;                // bass
        bool off = false;            // bass note-off
        double beat = 0.0;           // beats from the take's start when it was played
        int pattern = 0;             // the pattern the take records into
        float velocity = 1.0f;
    };

    /** Erase: one lane's step in a pattern, for the message thread to clear. */
    struct EraseRequest
    {
        LaneKind kind = LaneKind::drum;
        int index = 0, trackUid = 0;  // as a RecordedHit names its lane (bass: the bass lane)
        int pattern = 0;              // a pattern slot, or drumWorkIndex() / bassWorkIndex() for a working pattern
        int step = 0;                 // getStep() when it was asked for: wrapped by the lane's length
        int machine = 0;              // for the Drums working pattern
    };

    /** A metronome click in the block being played. */
    struct Click { int offset = 0; bool downbeat = false; };

    /** Recording a take: a count-in, then `takeBars` bars recorded into one pattern, then it stops. */
    enum class TakeState { idle = 0, armed, countIn, recording };

    /** A hit for the processor to play. */
    struct Event
    {
        int offset = 0;              // sample in the block
        int lane = 0;
        int pattern = -1;            // source pattern for arrangement playback and saved drum settings
        LaneKind kind = LaneKind::drum;
        int index = 0, trackUid = 0;
        bool accent = false;
        float level = 1.0f;          // 1 = full, lower for flam grace hits
        int lengthSamples = 0;       // for chops, pads and bass notes: when to let go
        int note = 0;                // bass
        float playedVelocity = -1.0f; // negative for a programmed step
        int machine = -1;            // drums: the Grid row's or working pattern's machine (0 Analog, 1 Hybrid), -1 = the pattern's own
        int voice = 0;               // bass: 0 the bass synth, 1 the second one (the Grid's Bass 2 row)
    };

    /** The patterns and the engine that plays them. */
    class Sequencer
    {
    public:
        Sequencer();

        std::vector<Pattern> patterns;
        int patternCount() const noexcept { return (int) patterns.size(); }
        int patternIndex (int index) const noexcept { return juce::jlimit (0, patternCount() - 1, index); }
        std::atomic<int> current { 0 };        // pattern playing and on screen
        std::atomic<int> probability { 50 };   // % chance for steps flagged Prob
        std::atomic<int> flam { 8 };           // grace-hit spacing, 0..24 (x 2 ms)
        /** Audio thread: the filter automation's value now (0..255), -1 = none (stopped, or the
            pattern playing has no automation). */
        std::atomic<int> cutoffNow { -1 };
        /** Message thread, under the lock: with Rec on while running, writes a cutoff value
            (0..255) into the pattern at the step playing. Returns true if it wrote one. */
        bool recordCutoff (int value);

        /** The Grid page's arrangement. With songMode on (and something in the song) it plays
            instead of the pattern on screen. */
        Song song;
        std::atomic<bool> songMode { false };
        /** Rec (Tracks, Drums and Sequencer pages): on while a take counts in or records. */
        std::atomic<bool> recording { false };
        /** Rec settings (saved): count-in bars (1, 2 or 4), take length in bars (1, 2, 4, 8 or 16),
            and whether the click plays while recording (it always plays during the count-in). */
        std::atomic<int> countInBars { 1 }, takeBars { 4 };   // defaults: 1 bar in, 4-bar takes
        // Playback quantization for recorded hits. Their stored positions remain editable.
        std::atomic<bool> quantizeOn { true };
        std::atomic<int> quantizeDivision { 16 };
        std::atomic<bool> clickWhileRecording { true };   // on unless you turn it off

        /** Message thread: starts a take into pattern `index` (made ready by the caller). From a stop
            it starts the sequencer `countInBars` bars before the pattern's first step; while running,
            the count-in starts at the next bar line. */
        void startTake (int index, std::optional<RecordingSource> source = std::nullopt);
        std::optional<RecordingSource> getRecordingSource() const noexcept;
        /** Message thread: ends the take now (what was recorded stays). */
        void stopTake();
        /** The pattern the last take went into (-1 = none yet this session), for Delete take. */
        std::atomic<int> lastTake { -1 };
        TakeState getTakeState() const noexcept { return (TakeState) takeState.load (std::memory_order_relaxed); }
        /** Count-in beats still to come (0 when not counting in), for the Rec button. */
        int countInBeatsLeft() const noexcept;
        /** Audio thread: may a hit played at `beat` go into the take? (a hit just before the first
            step, within half a step, lands on it) */
        bool takeAccepts (double beat, int quantize = 16) const noexcept;
        /** Audio thread: where the take's first step is (beats), to make a hit's beat relative to it. */
        /** The take records into the Bass or Tracks working pattern, overdubbing it until it's stopped. */
        bool takeIsOverdub() const noexcept { return takeLoops.load(); }
        double takeOrigin() const noexcept { return takeStart.load() - takeShift.load(); }   // in Live's beats
        // End of the last processed take block. Read under the processor's data lock.
        double recordedThrough() const noexcept { return takeThrough; }
        int takePattern() const noexcept { return takePat.load (std::memory_order_relaxed); }
        /** Audio thread, after process(): the clicks in this block. */
        int getClicks (const Click*& out) const noexcept { out = clicks.data(); return numClicks; }

        static constexpr int toolbarGrid = -1;
        static constexpr int toolbarStopped = -2;
        // A positive target is a track UID. Zero follows the normal page and host transport.
        int toolbarTarget() const noexcept { return toolbarRoute.load(); }
        bool playsSong() const noexcept
        {
            const int route = toolbarTarget();
            return ! getRecordingSource().has_value()
                   && (route == toolbarGrid || (route == 0 && songMode.load())) && ! song.empty();
        }
        /** Where the song is, in beats (-1 = stopped), for the Grid page's playhead. */
        double getSongBeat() const noexcept { return songBeat.load (std::memory_order_relaxed); }
        /** The beat at a sample of the block being played (for recording). */
        double beatAt (int sampleOffset) const noexcept { return blockStart + sampleOffset * blockBeatsPerSample; }
        /** Adds rows for instruments that have steps and aren't in the song yet (in the order they
            first appear), and removes rows of tracks that are gone. Returns true if it changed. */
        bool syncRows (const std::function<bool (int)>& trackExists, const std::vector<int>& trackUidsInOrder);
        /** The Grid's "+" on a Drums or Bass row: another, empty row for the same instrument (drums:
            the same machine), below its last row. Returns its index, or -1 if `row` can't have one
            (not Drums or Bass, or the bass already has kMaxBassRows). */
        int addRow (int row);
        bool canAddRow (int row) const noexcept;
        /** Removes a row added with addRow, blocks and all (the instrument's own row stays). */
        bool removeAddedRow (int row);
        /** Is pattern `index` used in the song (on any row)? */
        bool patternInSong (int index) const noexcept;
        /** An unused pattern that is also free of Grid blocks; when every pattern is in use,
            patternCount() (a new one, which claim() adds); -1 only with kMaxPatterns in use. */
        int emptyPatternSlot (int preferred = -1, int excluded = -1) const;
        /** The pattern at `index` to write into, adding it (empty, with the default lanes) if it's
            the next new one (index == patternCount()). Call under the lock; `index` must be valid. */
        Pattern& claim (int index);
        /** Select a compatible editing slot, keeping the previous instrument available for audition. */
        bool selectInstrumentPattern (Instrument);
        bool isLayered (int pattern) const noexcept;
        void auditionAlongside (int index, int previous) noexcept;
        void splitLegacyPatterns();
        /** Delete: clears pattern `index` back to a new one (default lanes, no steps,
            16 steps of 1/16) and removes its blocks from the song. */
        void deletePattern (int index);
        /** Deletes one instrument's part of pattern `index` (drum lanes are
            cleared, other lanes removed) and removes that instrument's blocks of it from the song. */
        void deletePart (int index, RowKind kind, int trackUid);

        /** Quantize (the pattern bar's menu): snaps the recorded hits of pattern `index` to a grid of 1/`division` notes
            for good (their played timing is replaced). Steps entered by clicking aren't touched; a
            hit that rounds past the end of its lane moves to its first step. Two hits of the same
            pad (or bass note) landing on one spot become one, the louder. Returns how many hits
            moved. */
        int quantizePattern (int index, int division);

        /** Moves every note on step `from` of pattern `index` to step `to`, on the
            grid (played timing dropped), on each instrument lane long enough for both. A note
            already on `to` stays, and the moved ones join it. Returns true if anything moved. */
        bool moveStep (int index, int from, int to);

        /** Erase: clears one lane's step (its on/off and every hit in it). False if there was
            nothing there, or no such pattern or lane. Call under the lock (editSequencer). */
        bool eraseStep (const EraseRequest&);
        /** Writes a recorded hit into its take pattern at its played position. */
        void applyRecordedHit (const RecordedHit&);
        /** A bass note-on a take recorded whose note-off hasn't come yet (note -1: none). A save
            made while that note-off is still queued keeps it, so the note's length survives. */
        struct HeldNote { int note = -1; int pattern = -1; int step = 0; size_t hit = 0; double beat = 0.0; };
        HeldNote heldNote() const noexcept { return held; }
        void setHeldNote (const HeldNote& h) noexcept { held = h; }

        /** The pattern on screen: the Drums page's working pattern while that page is open, else the current one. */
        Pattern& pattern() noexcept { if (auto* w = workPattern()) return *w; return patterns[(size_t) patternIndex (current.load())]; }
        const Pattern& pattern() const noexcept { if (auto* w = workPattern()) return *w; return patterns[(size_t) patternIndex (current.load())]; }
        /** The working pattern of the page open (Drums or Bass), or nullptr. */
        Pattern* workPattern() noexcept
        { return drumWorkMode.load() ? &drumWork : bassWorkMode.load() ? &bassWork : trackWorkMode.load() ? &trackWork : nullptr; }
        const Pattern* workPattern() const noexcept
        { return drumWorkMode.load() ? &drumWork : bassWorkMode.load() ? &bassWork : trackWorkMode.load() ? &trackWork : nullptr; }
        /** Its index in events and requests (-1 = none open). */
        int workIndex() const noexcept
        { return drumWorkMode.load() ? drumWorkIndex() : bassWorkMode.load() ? bassWorkIndex() : trackWorkMode.load() ? trackWorkIndex() : -1; }
        bool isWorkIndex (int index) const noexcept { return index >= drumWorkIndex() && index <= trackWorkIndex(); }
        /** A pattern by index: a slot or a working pattern (nullptr for neither). */
        Pattern* patternAt (int index) noexcept
        {
            if (index == drumWorkIndex()) return &drumWork;
            if (index == bassWorkIndex()) return &bassWork;
            if (index == trackWorkIndex()) return &trackWork;
            return index >= 0 && index < patternCount() ? &patterns[(size_t) index] : nullptr;
        }

        /** The Bass page's working pattern, as the Drums page has: what you build, record and hear
            there. Shift+Rec (or its menu) saves a copy as a new pattern; Rec records a take into it.
            bassWorkMode is on while the Bass page is open. */
        Pattern bassWork;
        std::atomic<bool> bassWorkMode { false };
        std::atomic<int> bassWorkFrom { -1 };
        int bassWorkIndex() const noexcept { return kMaxPatterns + 1; }

        /** The Tracks page's working pattern, one per track, as the Drums page has one per machine:
            `trackWork` is the selected track's (trackWorkUid), the others wait in trackWorkParked.
            Rec records a take of the track's pads into it; Shift+Rec saves a copy as a new pattern. */
        Pattern trackWork;
        std::atomic<bool> trackWorkMode { false };
        std::atomic<int> trackWorkFrom { -1 }, trackWorkUid { 0 };
        struct ParkedTrackWork { int uid = 0; Pattern pattern; int from = -1; };
        std::vector<ParkedTrackWork> trackWorkParked;
        /** Brings track `uid`'s working pattern forward (call under the lock). True if it changed. */
        bool selectTrackWork (int uid);
        int trackWorkIndex() const noexcept { return kMaxPatterns + 2; }

        /** The Drums page's working pattern: what you build and hear there, always with the knobs as they
            are now. It isn't one of the patterns: Rec saves a copy of it (with the knobs) as a new one.
            drumWorkMode is on while the Drums page is open (set under the lock); then pattern() is this,
            it plays instead of the current pattern, and nothing else plays alongside it. */
        Pattern drumWork;
        std::atomic<bool> drumWorkMode { false };
        /** The machine the working pattern belongs to (0 Analog, 1 Hybrid). Each machine has its own
            working pattern, like two tracks on one page: `drumWork` is the one for this machine, and
            the other machine's waits in `drumWorkOther`. It always plays on its own machine, and while
            it plays along with the Grid it replaces only that machine's Drums row. */
        std::atomic<int> drumWorkMachine { 0 };
        /** The pattern it was last saved as or loaded from (-1 = none), for its label. */
        std::atomic<int> drumWorkFrom { -1 };
        /** The other machine's working pattern, and what it was saved as or loaded from. */
        Pattern drumWorkOther;
        int drumWorkOtherFrom = -1;
        /** Brings `machine`'s working pattern forward (call under the lock). Returns true if it changed. */
        bool selectDrumWork (int machine);
        /** Events from the working pattern carry this as their pattern (it isn't in `patterns`). The
            working patterns' indices sit past the most patterns there can be, so they stay the same
            as patterns are added. */
        int drumWorkIndex() const noexcept { return kMaxPatterns; }

        /** The Drums page's Rec: an overdub on the working pattern. Pads played while it loops go into
            it, on the nearest step, until it stops (Rec again, Stop, or leaving the page). From a stop
            it starts the loop, after a count-in of countInBars, with the click. Message thread. */
        void startDrumOverdub() noexcept;
        void stopDrumOverdub() noexcept { drumOverdub = false; }
        bool isDrumOverdub() const noexcept { return drumOverdub.load(); }
        /** Audio thread, after process(): the working pattern's step nearest sample `sampleOffset` of
            this block while overdubbing; -1 when not, or still counting in. */
        int drumOverdubStepAt (int sampleOffset) const noexcept;

        /** The default lanes: Accent then the 11 drum voices. */
        static std::vector<Lane> defaultLanes();

        //==============================================================================
        // Transport (UI)
        void setInternalPlay (bool on) noexcept;
        void playFromToolbar (int target) noexcept;
        void stopFromToolbar (int target) noexcept;
        void clearToolbarStop() noexcept;

        /** Play pattern `index` on its own (from where it was paused, if it was), pause it
            (it holds its place), or stop it (back to the start). Only when Live isn't playing. */
        void auditionPlay (int index) noexcept;
        void auditionPause() noexcept;
        void auditionStop() noexcept;
        /** The paused pattern (-1 = none), and the step it holds at. */
        int getPausedPattern() const noexcept { return paused.load() ? pausedPattern.load() : -1; }
        int getPausedStep() const noexcept { return pausedStep.load(); }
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
        /** After fromTree: false if the set is from before bass notes were saved at the pitch you heard
            (they played moved by the Octave dial; the processor moves them by its turn once). */
        bool bassNotesAsHeard = true;

        static juce::String encodeSteps (const Lane&);
        static void decodeSteps (Lane&, const juce::String&);

    private:
        /** Hits of `pat` (only `row`'s lanes; nullptr = all) between beats [lo, hi), with the
            pattern's step 0 at `origin`. Beat `w0` is sample `sampleBase`. */
        void emit (const Pattern& pat, int patIndex, const SongRow* row, double origin, double lo, double hi,
                   double w0, int sampleBase, double beatsPerSample, int numSamples, double bpm, Event* out, int maxEvents, int& count,
                   bool trackPreview = false, bool updateCutoff = true);
        std::atomic<double> songBeat { -1.0 };
        void runTake (double start, double end, double bps, int numSamples, double sr);
        std::atomic<int> takeState { 0 }, takePat { 0 }, takeSourceKind { -1 }, takeSourceUid { 0 };
        std::atomic<int> takeMonitorPattern { -1 }, takeMonitorTrack { 0 };
        double takeMonitorOrigin = 0.0;
        std::array<std::atomic<int>, kMaxLanes> auditionLayers;
        void clearAuditionLayers() noexcept;
        void layerPrevious (int previous, int next, std::optional<Instrument> nextInstrument = {}) noexcept;
        std::atomic<double> takeStart { 0.0 }, countStart { 0.0 }, takeEnd { 0.0 }, nowBeat { 0.0 };
        /** A take into the Bass or Tracks working pattern: it loops (overdubbing) until it's stopped. */
        std::atomic<bool> takeLoops { false };
        static constexpr double kEndlessTake = 1.0e12;
        /** A take keeps its own count of beats played: Live's position plus this. When Live jumps (its loop
            wrapping back, say) mid-take, this takes up the jump, so the take carries on for all its bars. */
        std::atomic<double> takeShift { 0.0 };
        std::atomic<bool> takeFromStop { false };
        std::atomic<bool> drumOverdub { false }, overdubFromStop { false };
        std::atomic<double> overdubStart { -1.0e9 };   // the beat its recording starts (after a count-in)
        double workOriginNow = 0.0;                     // audio thread: where the working pattern's step 1 is
        void addOverdubClicks (double start, double end, double bps, int numSamples) noexcept;
        double patternOrigin = 0.0;            // beat of the pattern's step 0 (a take started mid-song moves it)
        double lastEnd = 0.0;                  // where the last block ended, to notice Live jumping
        std::array<Click, 32> clicks {};
        int numClicks = 0;
        double blockStart = 0.0, blockBeatsPerSample = 0.0, takeThrough = 0.0;
        HeldNote held;
        std::atomic<int> toolbarRoute { 0 };
        std::atomic<bool> internalPlay { false }, restartRequested { false }, paused { false };
        std::atomic<int> pausedPattern { -1 }, pausedStep { -1 };
        std::atomic<bool> running { false }, hostDriven { false };
        std::atomic<int> shownStep { -1 };
        double internalPpq = 0.0;
        bool wasHostPlaying = false;
        uint32_t salt = 1;
    };
}
