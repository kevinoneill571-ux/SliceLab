#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "SampleModel.h"
#include "Chopper.h"
#include "Analysis.h"
#include "BassSynth.h"
#include "DrumSynth.h"
#include "Sequencer.h"
#include "LatestValue.h"
#include "TransportState.h"
#include <array>
#include <mutex>
#include <atomic>
#include <deque>
#include <functional>
#include <limits>
#include <memory>

namespace stems { class LiveRecording; struct Result; }

class SliceLabProcessor : public juce::AudioProcessor,
                          private juce::Timer
{
public:
    static constexpr int kMaxVoices = 32;
    static constexpr int kMaxSlices = 128;
    static constexpr int kMaxTracks = 16;
    static constexpr float kMasterMinDb = -60.0f;       // Master's bottom: silence (shown as Off)
    static constexpr float kMasterDefaultDb = -12.0f;   // Master at power-on and when reset: a safe level
    static constexpr float kClickMinDb = -24.0f;        // Click level: the metronome's loudness, after Master
    static constexpr float kClickMaxDb = 12.0f;
    /** The output limiter's lowest gain since the last call (then starts again): 1 = it didn't limit (or it's off). */
    float takeLimiterGain() noexcept { return limiterGainShown.exchange (1.0f, std::memory_order_relaxed); }

    /** "Source" ids: -1 is the sample editor, 0..kMaxTracks-1 are tracks. */
    static constexpr int kEditorSource = -1;

    /** MIDI channel 1 (pads and clips on SliceLab's own track) plays what's on screen: the program
        on the Edit page, the track shown on the Tracks page, the bass or drums on their pages.
        Tracks use channels 2-16, for separate MIDI tracks in Live. */
    static constexpr int kScreenChannel = 1;
    static constexpr int kFirstTrackChannel = 2;

    SliceLabProcessor();
    ~SliceLabProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "SliceLab"; }
    bool acceptsMidi() const override  { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    /** Takes out of a saved state (as getStateInformation writes it) what only says what was on
        screen: the page, the selected chop, pad bank, track and pattern, and whether the Grid page
        was last showing. Two states the same after this hold the same work (a host uses it so that
        looking around isn't mistaken for work). */
    static void removeViewState (juce::ValueTree& stateRoot);
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==============================================================================
    // Message-thread API used by the editor. The message thread is the only writer of
    // `data` and `tracks`, so it may read them freely; every write is published under `dataLock`.

    const slicelab::SampleData& getData() const noexcept { return data; }
    int getDataVersion() const noexcept { return dataVersion.load(); }

    bool loadFile (const juce::File& file, juce::String& error);
    bool importCrateSample (const juce::File& folder, juce::String& error);

    /** e.g. "*.wav;*.aiff;*.flac;*.mp3;*.m4a..." - every format this Mac can decode. */
    juce::String getAudioWildcard() const { return formatManager.getWildcardForAllFormats(); }
    bool isAudioFileExtension (const juce::File& f) const
    {
        return f.hasFileExtension (getAudioWildcard().removeCharacters ("*.").replaceCharacter (',', ';'));
    }

    /** Runs an edit on a copy of the sample, pushes undo, then swaps it in. */
    void applyEdit (const std::function<void (slicelab::SampleData&)>& edit, bool killVoices = false);

    /** Tweaks a slice's playback parameters in place. */
    void setSliceParams (int index, const std::function<void (slicelab::Slice&)>& fn);

    // A transaction may contain several edits. Nested operations belong to the outer action.
    // A drag owns only the parameter it names. Scoped commands may change a whole preset.
    void beginHistoryEdit (std::optional<juce::String> parameter = juce::String{});
    void endHistoryEdit();
    void finishHistoryEdit();
    struct HistoryEdit
    {
        explicit HistoryEdit (SliceLabProcessor& p) : processor (p), lock (p.recordingQueues) { processor.beginHistoryEdit (std::nullopt); }
        ~HistoryEdit() { processor.endHistoryEdit(); }
        HistoryEdit (const HistoryEdit&) = delete;
        HistoryEdit& operator= (const HistoryEdit&) = delete;
    private:
        SliceLabProcessor& processor;
        const std::lock_guard<std::recursive_mutex> lock;
    };

    /** Updates a live drag inside its history transaction. */
    void setSlicesLive (const std::vector<slicelab::Slice>& slices);

    /** Changes whenever the audio buffer may have changed (not on slice tweaks). */
    int getAudioRevision() const noexcept { return audioRevision.load(); }

    bool canUndo() const noexcept { return ! undoHistory.empty(); }
    bool canRedo() const noexcept { return ! redoHistory.empty(); }
    void undo();
    void redo();
    /** Where the set is in its undo history: changes with every undoable edit, goes back with
        Undo (and forward with Redo) to the mark it had, and is new after setStateInformation. A
        host compares it with the mark it saved at to know there are unsaved changes, without
        writing the whole set out. Page and selection changes, which aren't undo steps, leave it
        alone. (Parameter moves outside an undo step, as host automation, don't change it.) */
    uint64_t getEditMark() const noexcept { return editMark; }
    /** Ends what is being recorded into patterns, keeping it: a pattern take (its last hits
        written), drum hits being recorded (one undo step) and an erase pass. Not the audio input's
        take, which needs Keep or Discard. A host calls it before it saves or swaps the set. */
    void finishRecording();

    /** Recorded input (pattern hits, Drums overdub hits, Erase) waits in queues the audio thread
        fills. The processor services them itself, on the message thread, every 20 ms (its own
        timer, with or without an editor), and before anything that reads or changes recorded work.
        Every reader of those queues holds one lock the audio thread never takes, so there is one
        consumer at a time. Message thread: takes in everything waiting (applied to the patterns
        and their undo steps), and gives back an empty Overdub's room (see startRecordingTake).

        A save samples all three queue lengths at one audio block boundary. The message thread
        drains that prefix. Other threads apply a copy to a private sequencer. Both write ordinary
        patterns, including the bound slots, without requiring an editor or replay on load. */
    void serviceRecording();
    /** Non-audio preference edits which must not overlap a project snapshot. */
    [[nodiscard]] std::unique_lock<std::recursive_mutex> lockSettings() { return std::unique_lock (recordingQueues); }
    /** A host about to note a save point (SliceBox's Save): an edit still being dragged closes its
        undo step here and carries on, so the edit mark says exactly what the save holds. (Not done
        in getStateInformation itself: a host that asks for the state often would cut a drag into
        many steps.) Message thread. */
    void closeOpenEdit();
    /** Recorded events the audio thread had to drop because a queue was full (the message thread
        didn't take them in for a long while). Counts up from 0. */
    uint32_t getDroppedRecordedInput() const noexcept { return droppedRecordedInput.load (std::memory_order_relaxed); }
    /** What the audio thread last said about itself, for display (Phase 2.2b; see TransportState.h).
        MESSAGE THREAD ONLY: it is the one reader of the audio thread's mailbox (the processor's
        timer, on the same thread, reads it too). Before any callback has published it returns the
        initial state (`published` false, every count 0). While the audio is stalled it returns the
        last state again, `fresh` false, with `ticksUnchanged` counting the timer's ticks. It can be
        a callback or more old and can skip states: never decide from it what is in the project. */
    slicelab::TransportSnapshot transportSnapshot() noexcept;

    void chop (const slicelab::ChopSettings& settings);

    int  getSelectedSlice() const noexcept { return selectedSlice; }
    void setSelectedSlice (int i);

    /** Lowest note that triggers slice / pad 1 (MPC pad A01). Default 36 = C1 in Live. */
    int getRootNote() const noexcept { return rootNote.load (std::memory_order_relaxed); }

    /** Moves the whole pad layout so `note` plays pad A01 (pad n = note + n - 1, across all banks). */
    void setRootNote (int note);

    /** Low-key learn: the next MIDI note-on (any channel) becomes pad A01 instead of playing. */
    void startLowKeyLearn() noexcept  { learningLowKey = true; }
    void cancelLowKeyLearn() noexcept { learningLowKey = false; }
    bool isLearningLowKey() const noexcept { return learningLowKey.load(); }

    //==============================================================================
    // Key, tempo and pitch of the sample (non-destructive, like Ableton's warp / the MPC's
    // warp and semitone controls). The audio you edit stays as loaded; what you hear is a
    // version rendered in the background with these settings. Slices keep their places.

    struct Tune
    {
        double originalBpm = 0.0;       // 0 = unknown (no steady beat found)
        slicelab::KeyId originalKey = -1;
        double targetBpm = 0.0;         // the tempo it plays at: 10% to 200% of originalBpm
        int semitones = 0;              // -48..+48 (4 octaves each way)
        bool preserveKey = true;        // tempo changes keep the pitch (else tape-style speed change)
    };

    const Tune& getTune() const noexcept { return tune; }
    void setOriginalBpm (double bpm);   // also moves the target tempo by the same amount
    void setOriginalKey (slicelab::KeyId key);
    void setTargetBpm (double bpm);
    void setSemitones (int semitones);
    void setPreserveKey (bool on);
    void resetTune();                   // back to the original tempo and pitch

    static constexpr int kMaxSemitones = 48;
    static constexpr double kMinTempoRatio = 0.1, kMaxTempoRatio = 2.0;
    double getMinTargetBpm() const;     // 10% of the original (or slower renders would get too long)
    double getMaxTargetBpm() const;     // 200% of the original

    /** The key you hear: original + semitones (+ the speed change when Preserve key is off). */
    slicelab::KeyId getCurrentKey() const;
    /** How far the sound you hear is pitched from the original, in semitones (can be fractional). */
    double getPitchShiftSemis() const;

    bool isTuneActive() const noexcept;
    bool isRenderPending() const noexcept { return renderDone.load() != renderGen.load(); }
    bool waitForRender (int timeoutMs) const;

    /** The tempo / pitch processing itself, exposed for tests. */
    static juce::AudioBuffer<float> renderTune (const juce::AudioBuffer<float>& source, double sampleRate, const Tune&);

    //==============================================================================
    // Tracks ("Slice to New Track")

    int getNumTracks() const noexcept { return (int) tracks.size(); }
    const slicelab::Track& getTrack (int i) const { return *tracks[(size_t) i]; }

    /** Copies the current sample and its chops into a new track on the next free MIDI channel.
        Returns the new track's index, or -1 (with `error` set). */
    int sliceToNewTrack (juce::String& error);
    /** The track that plays the sample on screen as it is: one with the same sound, or a new one (with Undo).
        Its index, or -1 with error set. */
    int trackOfSampleOnScreen (juce::String& error);

    //==============================================================================
    // Pull from project: one instrument's part of a pattern from another set, with what it needs
    // to sound the same. Load the other set into a second processor (setStateInformation), list
    // its parts there, and pull one into this one.

    struct PullablePart
    {
        int pattern = 0;          // a slot, or one of the pages' working patterns (pullPatternName names it)
        seq::RowKind kind = seq::RowKind::drums;
        int trackUid = 0;         // a track part: the source's track
        int machine = 0;          // a drums part: 0 Analog, 1 Hybrid
        juce::String from;        // "Pattern 3", "Drums page" ...
        juce::String instrument;  // "Drums (Analog)", "Bass", "Chops: Break", "Track: Keys"
        int bars = 1, hits = 0;
    };
    /** Every part of every pattern here that has steps: the 16 slots, then the Drums, Bass and
        Tracks pages' working patterns (what was on those pages, saved or not). */
    std::vector<PullablePart> pullableParts() const;
    /** Copies `part` of `source`'s pattern into the first empty pattern slot here and places it at
        the end of its Grid row. A drums part brings its kit (the knobs it was made with). A track
        part brings its track (audio, chops, pads), unless a track here already has the same sound;
        a chops part, which plays the program on screen, comes as a track of that program, so it
        sounds as it did there. A bass part brings its bass sound: it plays that, and the knobs here stay as they are (loading it on the Bass page turns them to it). One step of Undo. Returns
        the pattern slot, or -1 with `error` (no empty slot, 16 tracks already ...). */
    int pullPart (const SliceLabProcessor& source, const PullablePart& part, juce::String& error);
    void deleteTrack (int index);
    void renameTrack (int index, const juce::String& name);
    void setTrackChannel (int index, int channel);
    void setTrackPadsCut (int index, slicelab::Track::PadsCut);
    /** Rec: makes the first empty pattern (the one on screen if it's empty) ready for a take of the
        chosen length and starts the count-in. Returns the pattern, or -1 with `error` if none is empty. */
    int startRecordingTake (juce::String& error, std::optional<seq::RecordingSource> source = std::nullopt);
    /** Saves the current pattern's drum part in a free slot. The source stays selected and playing. */
    /** Drums page Rec: saves the working pattern, with the knobs as they are, as the next empty pattern
        (returns it, or -1 with `error`). Nothing starts or stops playing. */
    int captureDrumPattern (juce::String& error);
    /** Copies a saved pattern's drums into the working pattern and sets the knobs to its saved positions. */
    bool loadDrumWork (int index);
    /** Clears the working pattern's steps (keeps its length and step size). */
    void clearDrumWork();
    /** The editor: on while the Drums page is open. */
    void setDrumWorkMode (bool on);
    /** The Bass page's working pattern, as the Drums page's: Shift+Rec saves a copy as the next empty
        pattern (returns it, or -1 with `error`), Load copies a saved bass pattern into it, Clear
        empties it, and the editor turns it on while the Bass page is open. Rec there records a take
        into it. */
    int captureBassPattern (juce::String& error);
    bool loadBassWork (int index);
    void clearBassWork();
    void setBassWorkMode (bool on);
    /** The Tracks page's working pattern (one per track: the selected track's is in front), the same
        way: Shift+Rec saves it, Load copies the track's part of a saved pattern into it, Clear empties
        it, and Rec there records a take of the track's pads into it. */
    int captureTrackPattern (juce::String& error);
    bool loadTrackWork (int index);
    void clearTrackWork();
    void setTrackWorkMode (bool on);
    /** Brings the selected track's working pattern forward if it isn't already (the timer does too). */
    void syncTrackWork();
    /** Rec on the Drums page: an empty pattern takes the Rec menu's take length, a shorter one with
        steps grows to it (repeating). The Grid loop never sets its length. */
    void fitDrumWorkToTake();
    /** Brings the selected drum machine's working pattern forward, if it isn't already (message
        thread; also done by the timer and by every sequencer edit). */
    void syncDrumWorkMachine();
    bool syncTrackWorkLocked();
    /** The Tracks and Bass pages' working pattern isn't a copy you save: it stands for a real pattern
        slot (trackWorkFrom / bassWorkFrom), and every edit, recorded hit and Clear goes into that slot
        at once, so the Seq and Grid pages always show it. A new one takes the next empty slot with its
        first step. Coming to the page (or a track) loads it from its slot again, so what the Seq page
        did to it (a delete, say) shows here too. */
    void mirrorWorkLocked();
    void reloadTrackWorkLocked();
    void reloadBassWorkLocked();
    void reloadDrumWorkLocked();
    /** Start new pattern (Drums, Tracks or Bass): an empty working pattern, bound to no slot until something
        goes into it. The pattern it was stays as it is. */
    void startNewWorkPattern (bool recordHistory = true);
    /** The pattern the open page shows: on Drums, Bass and Tracks the one their pattern bar is on
        (-1 while it's still a new, empty one), elsewhere the current pattern. */
    int pagePatternIndex() const noexcept;
    /** Changes that pattern in place (fn gets its index), and the page's working copy follows. One
        step of Undo. False if the page has no pattern yet. */
    bool editPagePattern (const std::function<void (seq::Sequencer&, int)>& fn);
    /** Quantize (for good) and Delete, from the pattern bar's menu, on the pattern editPagePattern
        uses. Quantize returns how many hits moved (-1: no pattern). */
    int quantizePagePattern();
    bool deletePagePattern();
    /** Rec on the Tracks or Bass page: a new pattern for that track (or the bass), recorded as it loops
        until Rec again. The pattern you were on stays as it is (if it's still empty, Rec records into
        it). One Undo takes the recording back to the pattern you were on. Overdub (Shift+Rec) is
        startRecordingTake, which adds to the pattern you're on. Returns as startRecordingTake. */
    int recordNewPattern (juce::String& error, seq::RecordingSource source);
    /** Delete take: ends a take in progress and clears the pattern of the last take (and its Grid
        blocks), staying on it so the next Rec reuses the slot. Returns the pattern, or -1 if none. */
    int deleteLastTake();
    void setEditorPadsCut (slicelab::Track::PadsCut);   // the Edit page's program (saved with its chop settings)
    slicelab::Track::PadsCut getEditorPadsCut() const noexcept { return (slicelab::Track::PadsCut) juce::jlimit (0, 2, chopSettings.padsCut); }
    void assignChopToPad (int track, int pad, int chop);
    void resetTrackPads (int track);
    void setTrackPadParams (int track, int pad, const std::function<void (slicelab::Slice&)>& fn);
    /** The MIDI channel a new track gets: the first of 2-16 that no track, the Drums or the Bass
        listens on, else 0 (no channel of its own: it plays from its pads, the screen and its
        patterns, and MIDI never reaches it, so it never takes the drums' or the bass's notes). */
    int  nextFreeChannel() const;
    /** "MIDI ch 5", or "no MIDI channel" for a track with none. */
    juce::String trackChannelText (int track) const;
    /** Every MIDI channel clash, in words, for the screen: tracks sharing a channel (MIDI plays them
        all), a track on the Drums' or the Bass's channel (the track gets those notes), Drums and
        Bass on one channel, and tracks with no channel. Empty when every channel is its own. */
    juce::StringArray midiChannelConflicts() const;
    /** What a track's channel clashes with, in words ("the Drums' channel too: …"), or empty: said
        when the channel is chosen. */
    juce::String trackChannelClash (int track) const;
    /** A new track of the program on screen, as Slice to New Track makes it (nullptr with `error`). */
    std::unique_ptr<slicelab::Track> trackOfProgramOnScreen (juce::String& error) const;
    /** A set from before chops were tracks: its chop lanes (which played whatever sample was on the
        Edit page) become a new track of the sample on screen, the sound they played, with the Grid's
        Chops row as its row. Left as they were if there's no chopped sample or no room for a track. */
    void chopsToTrack();
    const seq::Pattern* pullSource (int pattern, juce::String* name = nullptr, int* machine = nullptr) const;

    bool saveTrackToFile (int index, const juce::File& file, juce::String& error);
    int  loadTrackFromFile (const juce::File& file, juce::String& error);
    static constexpr const char* kTrackFileExtension = ".slicetrack";

    //==============================================================================
    // Sample library (like MPC programs). Each program is one sample with its own chops,
    // pad settings, key / tempo / pitch, and chop settings. The program on
    // screen is the sample editor: it's what the pads show and what MIDI plays (on channels
    // no track uses). Switching is instant; notes still sounding from the old program ring out.

    static constexpr int kMaxLibraryPrograms = 128;
    static constexpr const char* kLibraryFileExtension = ".slicelib";

    struct ProgramInfo
    {
        juce::String name;
        slicelab::KeyId key = -1;   // original key
        double bpm = 0.0;           // original BPM (0 = unknown)
        int chops = 0;
        double seconds = 0.0;
        bool hasAudio = false;
    };

    int getNumLibraryPrograms() const noexcept { return (int) library.size(); }
    /** Changes every time a different program comes on screen (even at the same index). */
    int getProgramSwitchCount() const noexcept { return programSwitches; }
    int getCurrentProgramIndex() const noexcept { return currentProgram; }
    ProgramInfo getProgramInfo (int index) const;

    void selectProgram (int index);
    /** Appends an empty program and shows it. Returns its index, or -1 when the library is full. */
    int  addEmptyProgram();
    /** Each file becomes a new program (the first one fills the current program if it's empty).
        Shows the first one added. Returns how many loaded; problems go in `errors`. */
    int  addProgramsFromFiles (const juce::Array<juce::File>& files, juce::StringArray& errors);
    /** Copies a program (without its undo history) right after it and shows the copy. */
    int  duplicateProgram (int index);
    /** Removes a program. The last one left is emptied instead. */
    void deleteProgram (int index);
    void renameProgram (int index, const juce::String& name);
    /** Shows the program a MIDI program change asked for (called by a timer every 20 ms). */
    void applyPendingProgramChange();

    /** The whole library in one file, to reuse in other Live sets. Opening one adds its programs. */
    bool saveLibraryToFile (const juce::File& file, juce::String& error);
    int  loadLibraryFromFile (const juce::File& file, juce::String& error);

    /** Adds a program made from audio you already have (a recording, a range, a slice) and shows it.
        If `d` has slices they're kept, otherwise it starts as one slice. Fills the current program
        instead when it's empty. Returns its index, or -1 when the library is full. */
    int addProgramFromAudio (slicelab::SampleData d, const juce::String& name);
    /** Trim: cuts the sample on screen down to slice `index`'s start and end, in place (the
        untrimmed audio is replaced; Undo brings it back). Chops inside the range are kept and
        the trimmed slice is selected. Returns false when there's nothing to cut. */
    bool trimToSlice (int index);
    /** Copies [a, b) of the program on screen into a new program (the original isn't changed). */
    int extractToNewProgram (int a, int b);
    /** Flip to mono: one channel of the program on screen (0 = left, 1 = right, 2 = both mixed)
        becomes a new mono program with the same chops, shown in its place. The original isn't
        changed. Returns the new program's index, or -1 (not stereo, or the library is full). */
    int monoToNewProgram (int source);
    /** Every slice of the program on screen becomes its own program, keeping its pad settings.
        Returns how many were made. */
    int slicesToPrograms();

    //==============================================================================
    // Sampler (MPC "Sampler" mode): records Live's sidechain input, or SliceLab's own output
    // ("resample"), into a new program. Armed, it starts by itself when the level goes over the
    // threshold. Slice marks can be dropped while it records.

    enum class RecState { idle = 0, armed = 1, recording = 2, done = 3 };
    enum class RecSource { sidechain = 0, resample = 1 };

    struct SamplerSettings
    {
        RecSource source = RecSource::sidechain;   // sidechain = the audio interface's inputs in the standalone app
        bool mono = false;
        int inputFirst = 0;           // standalone app: first interface input recorded (0 = In 1)
        bool inputPair = true;        // standalone app: that input and the next (stereo), else that one alone (mono)
        float thresholdDb = -30.0f;   // -60 .. 0
        int maxSeconds = 60;          // 5 .. 300
        bool sliceMethod = true;      // pads and MIDI keys drop slice marks while recording
    };
    SamplerSettings sampler;

    /** True in the standalone app (no Live: the interface's inputs feed the Sampler and the Tempo
        field sets the tempo). */
    bool isStandaloneApp() const noexcept { return standaloneApp; }
    /** Standalone app: how many inputs the audio interface has open (0 when none). */
    int getNumAudioInputs() const noexcept { return numAudioInputs.load (std::memory_order_relaxed); }
    /** SliceLab's own tempo (the Tempo field in the top bar). The sequencer, Grid, bass, count-in
        and click run at it whenever Live isn't playing; while Live plays, Live's tempo takes over.
        Until you set it, it follows Live's tempo. The standalone app always uses it. Saved. */
    double getOwnTempo() const noexcept { return ownTempo.load (std::memory_order_relaxed); }
    void setOwnTempo (double bpm) noexcept { ownTempo.store (juce::jlimit (20.0, 300.0, bpm), std::memory_order_relaxed); }
    /** The Tempo field: sets SliceLab's tempo, which stops it following Live's. */
    void chooseOwnTempo (double bpm) noexcept { setOwnTempo (bpm); ownTempoChosen.store (true, std::memory_order_relaxed); }
    bool isOwnTempoChosen() const noexcept { return ownTempoChosen.load (std::memory_order_relaxed); }
    /** Is Live playing (so its tempo is in charge)? Always false in the standalone app. */
    bool isLivePlaying() const noexcept { return livePlaying.load (std::memory_order_relaxed); }
    /** The tempo SliceLab plays at right now: Live's while Live plays, else its own. */
    double getPlayingBpm() const noexcept { return playingBpm.load (std::memory_order_relaxed); }
    /** Does a take record one channel (Channels set to Mono, or a single interface input)? */
    bool recordsMono() const noexcept
    { return sampler.mono || (standaloneApp && sampler.source == RecSource::sidechain && ! sampler.inputPair); }

    RecState getRecState() const noexcept { return (RecState) recState.load(); }
    /** Allocates the take and waits for sound over the threshold. */
    void armRecording();
    /** Starts recording straight away (armed or not). */
    void startRecording();
    void stopRecording();
    /** Message thread: an armed take that hasn't started is disarmed, synchronised with the audio
        thread (which starts a take under the same lock). True if it was disarmed, or nothing was
        armed; false if the input crossed the threshold first (the take is recording: keep or
        discard it). */
    bool disarmIfNotStarted();
    /** Message thread: a take still recording ends now, synchronised with the audio thread (no
        waiting for the next audio block, so it works with the audio device stopped). Afterwards
        the take is waiting for Keep or Discard (or there was none). */
    void endTakeNow();
    /** Changes each time the audio input is armed: which take a question about it was about. */
    uint32_t getTakeSerial() const noexcept { return takeSerial.load(); }
    void addRecordingMark() noexcept { if (recState.load() == (int) RecState::recording) ++markRequests; }
    void discardRecording();
    /** Keeps the take as a new program (with its slice marks). Returns the program index or -1. */
    int  keepRecording (const juce::String& name);

    int getRecLength() const noexcept { return recLength.load(); }
    int getRecCapacity() const noexcept { return recBuffer.getNumSamples(); }
    double getRecSampleRate() const noexcept { return recRate; }
    std::vector<int> getRecMarks() const;
    /** Peak input level since the last call (linear), for the meter. */
    float takeInputPeak() noexcept { return inputPeak.exchange (0.0f); }
    /** The take so far (the audio thread writes past getRecLength(); read only below it). */
    const juce::AudioBuffer<float>& getRecBuffer() const noexcept { return recBuffer; }
    bool hasSidechainInput() const;
    int getRecordingCount() const noexcept { return recordingCount; }

    //==============================================================================
    // On-screen pads and buttons trigger sounds through this queue (not MIDI), so they always
    // play exactly the source they show, whatever the MIDI channel routing is.
    void uiNoteOn (int source, int index, float velocity);
    void uiNoteOff (int source, int index);
    void uiTypingPad (int trackUid, int pad, bool down);

    /** Hit counters for pad lights. */
    uint32_t getTriggerCount (int source, int index) const noexcept
    {
        const int i = (source + 1) * kMaxSlices + index;
        return i >= 0 && i < (int) triggerCounts.size() ? triggerCounts[(size_t) i].load (std::memory_order_relaxed) : 0;
    }

    /** Visual feedback: per voice, the source sample position (-1 = idle) and its source. */
    std::array<std::atomic<int>, kMaxVoices> voicePlayheads;
    std::array<std::atomic<int>, kMaxVoices> voiceSources;

    // remembered UI state
    slicelab::ChopSettings chopSettings;
    std::atomic<int> padBank { 0 };
    std::atomic<int> viewMode { 2 };   // 0 = sample edit (Chop, Trim, Pad, Process), 1 = tracks, 2 = the Edit page's Sample tab (a fresh start opens here), 3 = bass, 4 = drums, 5 = sequencer, 6 = grid, 7 = patterns
    std::atomic<int> currentTrack { 0 };   // read by the audio thread: channel 1 plays the track on screen
    int selectedTrackPad = 0;

    juce::AudioProcessorValueTreeState apvts;

    //==============================================================================
    // Bass page
    static constexpr int kBassPage = 3;
    /** MIDI channel the bass always listens on (1..16, 0 = off). */
    std::atomic<int> bassChannel { 16 };
    juce::String bassPresetName { "Init Bass" };
    /** Bass note on screen (for the page's display), -1 = none. */
    int getBassNote() const noexcept { return bassNoteShown.load (std::memory_order_relaxed); }
    /** The note the second bass synth (the Grid's Bass 2 row) is sounding, -1 = none. */
    int getBass2Note() const noexcept { return bass2NoteShown.load (std::memory_order_relaxed); }
    /** The bass synth, for its page's screens (LFO position); read only. */
    const BassSynth& getBassSynth() const noexcept { return bass; }
    /** Plays the bass from the UI (no pads on the Bass page, but handy for tests). */
    void bassUiNote (int note, float velocity) { bassUiEvent.store (velocity > 0.0f ? note + 1 : -(note + 1)); }
    /** Counts bass notes started by a key, pad or the UI (not the sequencer); `note` gets the
        last one. The Bass page's step row uses it to set the pitch of the step selected. */
    uint32_t getBassKeyPresses (int& note) const noexcept
    {
        note = bassKeyNote.load (std::memory_order_acquire);
        return bassKeyPresses.load (std::memory_order_acquire);
    }

    //==============================================================================
    // Drums page
    static constexpr int kDrumPage = 4;
    /** MIDI channel the drums always listen on, with the SliceLab drum map (1..16, 0 = off). */
    std::atomic<int> drumChannel { 10 };
    /** Plays a drum voice from the page (clicking its name). */
    void drumUiHit (int voice) noexcept { if (voice >= 0 && voice < DrumSynth::numVoices) drumUiHits.fetch_or (1u << voice); }

    /** The Drums page's Step mode: there, pads 1-16 program the selected voice's steps instead of
        playing the voices (bank A: steps 1-16, B: 17-32, C: 33-48, D: 49-64). */
    std::atomic<bool> drumStepMode { false };
    /** The pads (bit 0 = pad 1) pressed in Step mode since the last call; the Drums page reads them. */
    uint32_t takeDrumStepPads() noexcept { return drumStepPads.exchange (0); }
    /** The Seq page's Step mode (a host's Seq page, SliceLabHostOptions::seqPageWithPatterns): there,
        pads 1-16 program the steps of the selected lane, in the pad bank on show, instead of playing. */
    std::atomic<bool> seqStepMode { false };
    /** The pads (bit 0 = pad 1) pressed in the Seq page's Step mode since the last call. */
    uint32_t takeSeqStepPads() noexcept { return seqStepPads.exchange (0); }

    /** The Drums page's Rec: records the pads into the working pattern as it loops (an overdub, from a
        stop after a count-in), until stopDrumRecording, Stop or leaving the page. One Undo takes back
        one pass. */
    void startDrumRecording();
    /** Rec on the Drums page: a new pattern for the machine selected, recorded as it loops until Rec
        again (as recordNewPattern on Tracks and Bass). The pattern you were on stays as it is (if it's
        still empty, Rec records into it); one Undo takes the recording back to it. Overdub (Shift+Rec)
        is startDrumRecording, which adds to the pattern you're on. */
    void recordNewDrumPattern();
    void stopDrumRecording();
    bool isDrumRecording() const noexcept { return sequencer.isDrumOverdub(); }
    /** Message thread: writes the hits recorded so far into the working pattern (serviceRecording
        does this every 20 ms). */
    void drainDrumRecording() { drainDrumRecording (-1); }
    uint32_t getDrumHitCount (int voice) const noexcept { return drums.getHitCount (voice); }
    bool isDrumAlt (int voice) const noexcept { return drums.isAlt (voice); }
    /** The drum voice's name for the machine (Analog / Hybrid) and switch in use. */
    juce::String drumVoiceName (int voice) const { return drums.nameOf (voice); }
    bool isDrumHybrid() const noexcept { return drums.isHybrid(); }

    //==============================================================================
    // Sequencer (Drums and Sequencer pages). The message thread changes it only through
    // editSequencer, which holds the lock the audio thread plays it under.
    static constexpr int kSeqPage = 5;
    /** The Grid page: the song, one row per instrument. */
    static constexpr int kGridPage = 6;
    static constexpr int kPatternsPage = 7;   // gone: sets saved on it open on the Seq page
    static constexpr int kLastPage = kPatternsPage;
    /** Voices the sequencer starts use this channel (past MIDI's 16) so their note-offs stay apart. */
    static constexpr int kSeqChannel = 17;
    const seq::Sequencer& getSequencer() const noexcept { return sequencer; }
    seq::Sequencer& getSequencerUnlocked() noexcept { return sequencer; }   // atomics only (transport, groove)
    void editSequencer (const std::function<void (seq::Sequencer&)>& fn, bool recordHistory = true);
    /** Selects a pattern, optionally loading its saved kit into the live drum controls. */
    void openPattern (int index, bool recallDrumKit = true);
    /** Selects and auditions a pattern. Resuming it preserves the working knob settings. */
    void auditionPattern (int index);
    void setToolbarPlayback (int target, bool play);
    int getSequencerVersion() const noexcept { return seqVersion.load(); }
    /** Writes what Rec caught into the pattern (the processor's timer does this every 20 ms). */
    void drainRecordedHits() { drainRecordedHits (-1); }

    /** Erase (as on an MPC): while it is held and the sequencer plays a pattern, each pad or key you
        hold clears its own steps from that pattern as the playhead passes them (a pad clicked on
        screen clears the step it lands on). Pads still sound, and nothing is recorded. One hold is
        one undo step. Message thread; SliceBox's panel holds it with Shift + Tap Tempo. */
    void setErase (bool held);
    bool isErasing() const noexcept { return eraseHeld.load (std::memory_order_relaxed); }
    /** Clears what Erase asked for (the timer does this too). */
    void drainErased() { drainErased (-1); }
    /** Track index for a uid, -1 = gone. */
    int trackIndexForUid (int uid) const noexcept;

    //==============================================================================
    // Stems (the Export panel). While the stem tap is on, each block also writes every sound on
    // its own into a stem buffer (two channels per stem, after the master volume), so the stems
    // add up to the mix. Stems 0..stemDrums plus stemHybridDrums sum to the mix; the drum voice
    // stems are each machine's drums again, split up.
    enum Stem
    {
        stemSampler = 0,                                 // chops of the sample editor (any program)
        stemTrack0 = 1,                                  // tracks 0..15
        stemBass = stemTrack0 + kMaxTracks,
        stemDrums,                                       // the Analog machine's drums together
        stemDrumVoice0,                                  // each Analog drum voice on its own
        stemHybridDrums = stemDrumVoice0 + DrumSynth::numVoices,   // the Hybrid machine's drums together
        stemHybridVoice0,                                // each Hybrid drum voice on its own
        numStems = stemHybridVoice0 + DrumSynth::numVoices
    };
    /** "Kick", "Bass", the track's or program's name ... (message thread). */
    juce::String getStemName (int stem) const;

    /** For a host that works on each instrument's sound before the mix (SliceBox's effects). With
        no hook, or one that isn't active, SliceLab mixes as always and does no extra work. */
    struct ChannelHook
    {
        enum class Kind { chops, track, bass, drums, hybridDrums };
        /** Chops: the Edit page's program. A track's `trackUid` is its Track::uid. */
        struct Channel { Kind kind = Kind::chops; int trackUid = 0; };

        virtual ~ChannelHook() = default;
        /** Audio thread, once a block, before the others. */
        virtual bool isActive() noexcept = 0;
        /** Audio thread: changes the channel's sound in place (stereo, before Master), or returns
            false to leave it alone. The result is what's mixed (and what a stem export records). */
        virtual bool process (const Channel&, float* left, float* right, int numSamples) noexcept = 0;
        /** Message thread: the host's own settings, saved with the project and part of the undo
            history (written into every undo step), and read back after a project has loaded and
            after an undo or redo (a project without them: none). readState must leave settings
            that are the same as `root`'s alone, so an unrelated undo doesn't disturb them. */
        virtual void writeState (juce::ValueTree& root) = 0;
        virtual void readState (const juce::ValueTree& root) = 0;
    };
    /** Plugs a hook in (nullptr: none) for blocks of up to `maxBlock` samples. Message thread,
        with the audio running or not. The hook must outlive its use: unplug it first. */
    void setChannelHook (ChannelHook*, int maxBlock);

    /** Turns the tap on (allocating room for blocks of up to `maxBlock`) or off (message thread). */
    void setStemTap (bool on, int maxBlock = 0);
    bool isStemTapOn() const noexcept { return stemTapOn.load(); }
    /** The last block's stems (stem s is channels 2s and 2s+1). Read it on the thread that ran
        processBlock, right after it. */
    const juce::AudioBuffer<float>& getStemBlock() const noexcept { return stemBuf; }

    /** Records stems while Live plays: armed, it starts when Live starts and stops when Live
        stops. Writers for the stems wanted are set up on the message thread before attaching. */
    struct StemCapture
    {
        static constexpr int mixIndex = numStems;   // the full mix
        std::array<std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter>, numStems + 1> writers;
        std::array<float, numStems + 1> peak {};    // audio thread; read once detached
        enum { armed = 0, recording, finished };
        std::atomic<int> state { armed };
        std::atomic<bool> overflow { false };       // the disk couldn't keep up (or a block was too long)
        std::atomic<int64_t> samples { 0 };         // written so far (after the bar-start padding)
        std::atomic<int> startBar { 0 };            // bar Live started at (1 = the first)
        int padSamples = 0;                         // silence written first so files start on the bar line
    };
    /** Attaches a capture (it starts armed), or detaches with nullptr: after that the audio
        thread no longer touches it. Message thread. */
    void setStemCapture (StemCapture*);
    StemCapture* getStemCapture() const noexcept { return capture.load(); }

    /** Live's tempo and sample rate, as last seen. */
    double getHostBpm() const noexcept { return lastHostBpm.load(); }
    double getHostSampleRate() const noexcept { return hostRate; }

    /** A second SliceLab with the same sounds (program on screen, tracks, bass, drums, sequencer)
        to render stems offline with, away from the one playing in Live. Message thread. */
    std::unique_ptr<SliceLabProcessor> createRenderCopy();
    /** The play head given to this processor is its clock, even in the standalone app (which
        otherwise plays by its own clock and ignores one): set on a render copy, so an offline
        render's position and tempo drive it wherever it runs. */
    void usePlayHeadAsClock (bool on) noexcept { playHeadIsClock = on; }

    /** Record from Live, owned here so it keeps going with the window closed. When Live stops,
        the processor's timer closes the files and leaves the result for the Export panel. */
    std::unique_ptr<stems::LiveRecording> stemRecording;
    std::unique_ptr<stems::Result> stemRecordingResult;
    int stemRecordingResults = 0;   // bumped for each new result
    /** The Export panel's choices (folder, sample rate ...), saved with the set. */
    juce::ValueTree exportPrefs { "EXPORT" };

private:
    struct Voice
    {
        bool active = false;
        int source = kEditorSource;    // editor or track index
        int channel = 0;               // MIDI channel that started it, 0 = on-screen
        int note = -1;
        int slice = -1;
        int start = 0, end = 0;        // slice range in source samples
        double posScale = 1.0;         // played-buffer samples per edited-sample sample (tempo changes)
        double pos = 0.0, inc = 1.0;   // read position / step in source samples
        bool reverse = false;
        bool oneShot = true;
        bool released = false;
        int muteGroup = 0;
        float gainL = 1.0f, gainR = 1.0f;
        float env = 0.0f, attackStep = 1.0f, releaseStep = 1.0f;
        int envStage = 0;              // 0 attack, 1 hold, 2 decay, 3 sustain
        int holdLeft = 0;              // hold stage, in output samples
        float decayStep = 0.0f, sustainLevel = 1.0f;
        // pad filter (state-variable, per channel)
        int filterType = 0;
        float fA1 = 0.0f, fA2 = 0.0f, fA3 = 0.0f, fK = 1.0f;
        float ic1[2] {}, ic2[2] {};
        // loop (Trim mode), in played-buffer samples
        bool loopOn = false;
        int loopMode = 0;
        double loopStart = 0.0, loopEnd = 0.0;
        double xfade = 0.0;            // crossfade length at the loop seam
        bool equalPower = true;
        int dir = 1, playDir = 1;      // current direction / the slice's own direction
        float tailSamples = 0.0f;      // one-shot end fade length (in output samples)
        float choke = 1.0f;            // fast fade when choked / stolen
        bool choking = false;
        uint64_t age = 0;
        int program = -1;              // editor voices: library program it plays from after a switch (-1 = the one on screen)
    };

    /** A library program that isn't on screen. The one on screen keeps only its name here:
        its sample, tune, render and undo live in the processor's own fields. */
    struct ProgramSlot
    {
        juce::String name;
        slicelab::SampleData data;
        Tune tune;
        slicelab::ChopSettings chop;
        std::unique_ptr<juce::AudioBuffer<float>> rendered;
        double renderedRatio = 1.0;
        bool renderStale = false;               // tune changed while its render was still running
        int selectedSlice = 0;
        juce::MemoryBlock encoded;              // compressed audio cache for saving
    };

    struct UiEvent
    {
        int source = -1, index = 0;
        float velocity = 0.0f;
        bool on = true;
        int trackUid = 0;  // typing keys keep the track identity across edits
        bool typing = false;
    };

    void handleMidi (const juce::MidiMessage&);
    void handleUiEvents();
    void startVoice (int source, int index, int note, int channel, float velocity);
    void releaseVoices (int source, int note, int channel);
    void renderVoices (juce::AudioBuffer<float>& out, int startSample, int numSamples, juce::AudioBuffer<float>* stems = nullptr);
    void captureBlock (StemCapture&, const juce::AudioBuffer<float>& mix, int numSamples, bool hostPlaying,
                       double hostPpq, double barStartPpq, double beatsPerBar, double bpm);
    const slicelab::SampleData* sourceData (int source) const noexcept;
    const juce::AudioBuffer<float>* sourceAudio (int source) const noexcept;
    const juce::AudioBuffer<float>* voiceAudio (const Voice&) const noexcept;
    void timerCallback() override;
    bool syncDrumWorkLocked();   // syncDrumWorkMachine, with dataLock held
    void switchProgram (int index);
    void clearCurrentProgram();
    juce::ValueTree programToTree (const juce::String& name, const slicelab::SampleData&, const Tune&,
                                   const slicelab::ChopSettings&, int selected, juce::MemoryBlock* audioCache, bool history = false) const;
    std::unique_ptr<ProgramSlot> programFromTree (const juce::ValueTree&);
    static juce::ValueTree tuneToTree (const Tune&);
    static Tune tuneFromTree (const juce::ValueTree&);
    static juce::ValueTree chopToTree (const slicelab::ChopSettings&);
    static slicelab::ChopSettings chopFromTree (const juce::ValueTree&);
    void requestRender (bool audioChanged);
    bool readSampleFile (const juce::File&, slicelab::SampleData&, juce::String& error);
    void installSample (slicelab::SampleData&& d, const juce::String& programName,
                        double sourceBpm = 0.0, slicelab::KeyId sourceKey = -1);
    void recordBlock (const float* l, const float* r, int n);
    void analyseSample (const juce::String& fileName);
    void publish (slicelab::SampleData&& newData, bool killVoices);
    void addTrack (std::unique_ptr<slicelab::Track>);
    juce::ValueTree trackToTree (const slicelab::Track&, bool history = false) const;
    std::unique_ptr<slicelab::Track> trackFromTree (const juce::ValueTree&);
    bool decodeAudio (const juce::MemoryBlock&, slicelab::SampleData&);
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    slicelab::SampleData data;
    std::vector<std::unique_ptr<slicelab::Track>> tracks;
    std::vector<std::unique_ptr<ProgramSlot>> library;   // changed under dataLock (voices read old programs)
    int currentProgram = 0;
    int programSwitches = 0;
    std::atomic<int> pendingProgramChange { -1 };        // MIDI program change, applied on the message thread
    juce::SpinLock dataLock;
    std::atomic<int> dataVersion { 0 };
    std::atomic<int> audioRevision { 0 };
    std::atomic<bool> killAllVoices { false };
    int nextTrackUid = 1;

    /** An undo step. takeId: 0 an edit, > 0 a pattern take's hits (Tracks, Bass, Seq), -1 a Drums
        or Erase recording pass. */
    struct HistoryEntry { juce::ValueTree before, after; int takeId = 0; uint64_t beforeMark = 0, afterMark = 0; };
    std::deque<HistoryEntry> undoHistory, redoHistory;
    /** Adds an undo step (the redo steps go). The set moves on to a new edit mark, or to
        entry.afterMark if given (a recording pass that moved the mark as its hits landed).
        Recorded changes stay in the newest step, so the mark always follows them: an edit (takeId 0)
        first makes what a Drums or Erase pass has recorded so far a step of its own, and the passes
        (and a take waiting for its first hit) then start again from after the edit. */
    void pushUndo (HistoryEntry);
    bool canApplyCapture (const HistoryEntry&) const;
    /** After Undo or Redo: recording passes still going on start again from where the set is now. */
    void restartRecordingSteps();
    uint64_t editMark = 1, lastEditMark = 1;
    juce::ValueTree historyStart, takeHistoryStart;
    int takeHistoryId = 0;
    mutable juce::var capturedTakeAudio;
    int historyDepth = 0;
    std::optional<juce::String> gestureParameter;
    void excludeAutomation (const juce::ValueTree& after);
    bool restoringHistory = false;
    juce::ValueTree makeStateTree (bool history);
    void restoreStateTree (const juce::ValueTree&, bool history);
    void applyHistoryState (const juce::ValueTree& target, const juce::ValueTree& counterpart);
    void trimHistory();
    bool readTreeAudio (const juce::var&, slicelab::SampleData&);
    static constexpr size_t kUndoLimit = 16;

    std::array<Voice, kMaxVoices> voices;
    uint64_t voiceCounter = 0;
    double hostRate = 44100.0;
    std::atomic<int> rootNote { 36 };
    std::atomic<bool> learningLowKey { false };
    std::atomic<int> learnedPreviousRoot { -1 };
    void addLearnedRootToHistory();
    int selectedSlice = 0;

    juce::AbstractFifo uiFifo { 256 };
    std::array<UiEvent, 256> uiEvents;
    std::array<std::atomic<uint32_t>, (kMaxTracks + 1) * kMaxSlices> triggerCounts {};

    std::atomic<float>* masterParam = nullptr;
    std::atomic<float>* limitParam = nullptr;              // Master Limiter on (1) or off (0)
    std::atomic<float> limiterGainShown { 1.0f };           // the limiter's lowest gain since the screen last looked

    BassSynth bass;
    /** The Grid's Bass 2 row plays here, on the same knobs, so two basslines can stack. It runs only
        once that row has played a note (audio thread), so a set without one costs nothing more. */
    BassSynth bass2;
    bool bass2Running = false;
    BassSynth& bassVoice (int voice) noexcept { return voice > 0 ? bass2 : bass; }
    DrumSynth drums;
    std::atomic<float>* fltAutoParam = nullptr;   // drum filter automation on
    juce::NormalisableRange<float> cutoffRange;   // the drum filter cutoff knob's range
    std::atomic<uint32_t> drumUiHits { 0 };
    std::atomic<uint32_t> drumStepPads { 0 };
    std::atomic<uint32_t> seqStepPads { 0 };
    struct OverdubHit { int voice = 0, step = 0; bool accent = false; int machine = 0; };
    juce::AbstractFifo overdubFifo { 256 };
    /** Serializes project mutations, queue consumers and snapshot construction. If both
        locks are needed, take this before dataLock. Never acquired by processBlock. */
    std::recursive_mutex recordingQueues;
    std::mutex loadLock;
    juce::ValueTree loadingState;
    std::atomic<uint32_t> droppedRecordedInput { 0 };
    std::atomic<uint32_t> takeSerial { 0 };
    void drainRecordedHits (int limit);
    void drainErased (int limit);
    void drainDrumRecording (int limit);
    struct RecordingBatch
    {
        std::vector<seq::RecordedHit> hits;
        std::vector<seq::EraseRequest> erases;
        std::vector<OverdubHit> drums;
        seq::Sequencer::HeldNote held;
        double endBeat = 0;
    };
    // Projects the queue prefix onto a private sequencer. Also reads the short-lived 1.1M format.
    void projectRecording (juce::ValueTree&, const RecordingBatch&);
    void applyPendingRecording (juce::ValueTree&);
    static void mirrorRecordedWork (seq::Sequencer&, int index);
    static void applyHits (seq::Sequencer&, const std::vector<seq::RecordedHit>&);
    static bool applyErases (seq::Sequencer&, const std::vector<seq::EraseRequest>&);
    static bool applyOverdubHits (seq::Sequencer&, const std::vector<OverdubHit>&);
    /** An edit being dragged (beginHistoryEdit .. endHistoryEdit) when recorded input lands: the
        notes are moved under the drag (its "before" takes them in), so the drag's undo step holds
        only the drag and Undo never takes a recorded note back with it. A drag that changed the
        patterns itself is closed as its own step first. */
    void splitOpenHistoryEdit();
    void rebaseOpenHistoryEdit();
    /** A recorded step's "before": `after` with `start`'s patterns. Recording changes only the
        patterns, so Undo of recorded notes leaves everything else as it is now (a knob turned, or
        automated, while they were recorded). */
    static juce::ValueTree recordedBefore (const juce::ValueTree& start, const juce::ValueTree& after);
    /** A take or Drums overdub whose length grew to the Rec menu's take length at its start: the
        pattern as it was, and the edit marks before and after, so a pass that records nothing gives
        the pattern back as it was (and isn't a change). */
    struct WorkFit
    {
        bool active = false;
        int workIndex = -1;          // drumWorkIndex(), bassWorkIndex() or trackWorkIndex()
        int trackUid = 0;            // Tracks: whose working pattern
        seq::Pattern original;
        uint64_t markBefore = 0, mark = 0;
    } workFit;
    /** Grows the working pattern at `workIndex` for a take (fitWorkToTake), noting a WorkFit. */
    void fitWorkForTake (int workIndex);
    /** The take or overdub ended: a WorkFit nothing was recorded into goes back as it was. */
    void settleWorkFit();
    void stopPatternInput();

    std::array<OverdubHit, 256> overdubHits;
    juce::ValueTree overdubHistoryStart;
    /** A recording pass that changed the set before its undo step: the edit mark it started at
        (0: none), so its undo step goes back to it. The marks move as hits land, so unsaved work
        (and a recovery copy) includes a pass still going on. */
    uint64_t overdubStartMark = 0, eraseStartMark = 0;
    void markPassChanged (uint64_t& startMark) noexcept
    {
        if (startMark == 0) startMark = editMark;
        editMark = ++lastEditMark;
        redoHistory.clear();   // new recorded content: what was undone can't come back over it
    }
    void endDrumRecordingHistory();
    /** setStateInformation: nothing being recorded carries into the new set. */
    void abandonRecording();
    seq::Sequencer sequencer;
    std::atomic<int> seqVersion { 0 };
    std::array<seq::Event, 256> seqEvents;
    std::atomic<bool> releaseToolbarNotes { false };
    struct PendingOff { int64_t due = 0; int source = 0, note = 0; bool used = false; };
    std::array<PendingOff, 128> pendingOffs;
    int64_t sampleClock = 0;
    std::atomic<bool> stemTapOn { false };
    juce::AudioBuffer<float> stemBuf;
    std::atomic<ChannelHook*> channelHook { nullptr };
    juce::AudioBuffer<float> hookDry;          // a channel's sound before the hook (2 channels)
    /** Room in stemBuf (and hookDry) for blocks of up to `maxBlock`, swapped in under dataLock. */
    void ensureStemBuffer (int maxBlock);
    void runChannelHook (ChannelHook&, juce::AudioBuffer<float>& out, int numSamples, bool monoOut);
    std::atomic<StemCapture*> capture { nullptr };
    std::atomic<double> lastHostBpm { 120.0 };
    /** Live: main input (off) and a stereo sidechain. The standalone app: one input bus, as many
        channels as the audio interface opens. */
    static BusesProperties makeBuses();
    const bool standaloneApp;
    bool playHeadIsClock = false;   // usePlayHeadAsClock
    std::atomic<int> numAudioInputs { 0 };
    std::atomic<double> ownTempo { 120.0 }, playingBpm { 120.0 };
    std::atomic<bool> ownTempoChosen { false }, livePlaying { false };
    void fireSequencerEvent (const seq::Event&);
    /** Rec: queues a hit for the message thread to write into the pattern (audio thread). */
    void recordHit (seq::LaneKind, int index, int trackUid, int note = 0, bool off = false, float velocity = 1.0f);
    static constexpr int kBassSource = -50;                // pendingOffs for sequencer bass notes
    static constexpr int kBass2Source = -51;               // ... on the second bass synth (Bass 2 row)
    juce::AbstractFifo recFifo { 512 };
    std::array<seq::RecordedHit, 512> recHits;

    // Erase. The pads held down (audio thread), each erasing its lane's step as the playhead reaches it.
    struct ErasePad { seq::LaneKind kind = seq::LaneKind::drum; int index = 0, trackUid = 0, channel = 0, note = -1, lastStep = -1; };
    std::array<ErasePad, 16> erasePads;
    int numErasePads = 0;
    int eraseChannel = 0, eraseNote = -1;      // the note being handled, to match its note-off (-1: a one-off)
    std::atomic<bool> eraseHeld { false };
    juce::AbstractFifo eraseFifo { 512 };
    std::array<seq::EraseRequest, 512> eraseRequests;
    juce::ValueTree eraseHistoryStart;
    void holdErasePad (seq::LaneKind, int index, int trackUid);
    void releaseErasePad (int channel, int note);
    bool queueErase (ErasePad&);
    void endEraseHistory();
    // Audio thread only. A missed block can still carry the only release for a live note.
    std::array<std::array<bool, 128>, 16> deferredOffs {};
    bool hasDeferredOffs = false, deferredPanic = false;
    std::atomic<unsigned> inputGeneration { 0 };
    unsigned deferredGeneration = 0;

    // Phase 2.2b: what each callback says about itself (TransportState.h). Observation only.
    // Audio thread: its one copy of the state, changed in place and published whole at each of
    // processBlock's two ways out. Nothing else touches audioPub or the two flags.
    slicelab::AudioState audioPub;
    bool captureTriedNow = false, captureMissedNow = false;   // this callback's capture (recordBlock)
    void publishAudioState (bool ran, int numSamples, bool hostPlaying, double bpm, unsigned generation) noexcept;
    slicelab::LatestValue<slicelab::AudioState> audioStateBox;   // audio thread writes, message thread reads
    // Message thread: the reader's own copy, and the timer's count of ticks with no new callback.
    slicelab::AudioState audioSeen;
    uint64_t audioSeenAtTick = 0, audioSeenAtSnapshot = 0;
    uint32_t audioTicksUnchanged = 0;
    bool refreshAudioSeen() noexcept;
    int midiOffset = 0;                                    // sample of the MIDI event being handled
    std::atomic<float>* clickLevelParam = nullptr;         // the click's level in dB (0 dB: as it always was)
    int clickLeft = 0;                                     // Rec's metronome click (audio thread)
    double clickPhase = 0.0, clickInc = 0.0;
    float clickGain = 0.0f, clickDecay = 1.0f;
    float lastMasterGain = -1.0f;                          // Master's gain at the end of the last block (-1 = none yet)
    float limiterGain = 1.0f;                              // the output safety limiter's gain (audio thread)
    std::array<std::array<uint8_t, 128>, 17> bassMap {};   // per channel and key: bass note + 1 it started (0 = none)
    std::array<uint8_t, 128> bassKeysDown {};               // per bass note: how many keys hold it right now
    std::atomic<float>* bassOctaveParam = nullptr;          // the Bass page's Octave dial
    int bassDialShift() const noexcept;                     // the dial's turn, in semitones
    std::array<uint8_t, 128> bassRecordedAs {};              // per key: the pitch its recorded note-on took (audio thread)
    void releaseSequencedBass (int note, int voice = 0);     // a sequenced note's end: lets go unless a key holds it
    std::atomic<int> bassNoteShown { -1 }, bass2NoteShown { -1 }, bassUiEvent { 0 };
    std::atomic<int> bassKeyNote { -1 };
    std::atomic<uint32_t> bassKeyPresses { 0 };
    void noteBassKey (int note) noexcept { bassKeyNote.store (note, std::memory_order_release); bassKeyPresses.fetch_add (1, std::memory_order_acq_rel); }
    juce::AudioFormatManager formatManager;

    // sampler (written by the audio thread while recording; the take buffer is only resized when idle)
    juce::AudioBuffer<float> recBuffer;
    juce::SpinLock recBufferLock;
    std::atomic<int> recState { 0 }, recLength { 0 }, markRequests { 0 }, numMarks { 0 };
    std::atomic<bool> startRequested { false }, stopRequested { false };
    std::array<std::atomic<int>, 128> recMarks {};
    std::atomic<float> inputPeak { 0.0f };
    double recRate = 44100.0;
    int recordingCount = 0;

    Tune tune;
    std::unique_ptr<juce::AudioBuffer<float>> rendered;   // guarded by dataLock; null = play `data` as is
    double renderedRatio = 1.0;                           // rendered length / edited length
    std::atomic<int> renderGen { 0 }, renderDone { 0 };
    std::atomic<bool> chokeEditorVoices { false };
    juce::ThreadPool renderPool { juce::ThreadPoolOptions{}.withThreadName ("SliceLab render").withNumberOfThreads (1) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SliceLabProcessor)
};
