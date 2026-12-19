// Transport characterization (Phase 2.1): what Play, Stop and Rec do today, on the real processor
// and through the real editor's toolbar, with synthetic MIDI and audio and a fake host play head.
//
// Two kinds of check live here:
//  - plain checks protect behaviour that is right and must stay (Phase 1.1's guarantees included);
//  - checks whose text starts with "today:" pin a known defect, so a change to it is seen. They are
//    not expected behaviour: each is flipped or removed by the Phase 2 step that fixes it.
// Lines starting "  note " report measurements (lock misses, timings); they are not checks.
// SLICELAB_TRANSPORT_SOAK=<seconds> lengthens the paced recording at the end (default 2 s a run).
#include "TestCommon.h"
#include <chrono>
#include <limits>
#include <map>
#include <thread>
#include <tuple>

namespace
{
    constexpr double kRate = 48000.0;
    constexpr int kBlock = 512;
    constexpr double kBeatsPerBlock = kBlock / kRate * 2.0;   // at 120 BPM
    constexpr int kSamplesPerBeat = 24000;                    // at 120 BPM and 48 kHz

    void note (const juce::String& text) { std::cout << "  note " << text << "\n"; }

    /** A host's play head (Live). It also counts how often it was asked for the position:
        processBlock asks once in every block it runs, after it has the data lock, so a callback
        that never asked is one that missed the lock. */
    struct FakeHost : juce::AudioPlayHead
    {
        double bpm = 120.0, ppq = 0.0;
        bool playing = false, giveBpm = true, givePpq = true;
        mutable std::atomic<int> asked { 0 };
        juce::Optional<PositionInfo> getPosition() const override
        {
            asked.fetch_add (1, std::memory_order_relaxed);
            PositionInfo info;
            if (giveBpm) info.setBpm (bpm);
            info.setIsPlaying (playing);
            if (givePpq) info.setPpqPosition (ppq);
            return info;
        }
    };

    /** 2.2b: every callback a Rig makes on the thread that owns it is followed by a look at the
        processor's snapshot, checked against the look before it and against what the test can see
        for itself (Rig::checkSnapshot). The faults are added up here, by kind, and checked once at
        the end of the area (snapshotsThroughout). */
    struct SnapshotWatch
    {
        int64_t looked = 0, ranSeen = 0, missedSeen = 0, takeCallbacks = 0;
        std::map<juce::String, int> faults;
        void fault (const char* kind) { ++faults[kind]; }
        juce::String listed() const
        {
            juce::StringArray all;
            for (const auto& [kind, n] : faults) all.add (kind + " x" + juce::String (n));
            return all.joinIntoString ("; ");
        }
    };
    inline SnapshotWatch snapshotWatch;
    /** Every field of the sequencer part the same (field by field: the struct's padding is not compared). */
    bool sameSequencer (const slicelab::SequencerSeen& a, const slicelab::SequencerSeen& b)
    {
        return juce::exactlyEqual (a.blockStartBeat, b.blockStartBeat) && juce::exactlyEqual (a.bpm, b.bpm)
            && a.missedSamplesBefore == b.missedSamplesBefore && a.missedBefore == b.missedBefore && a.projectGeneration == b.projectGeneration
            && a.step == b.step && a.takeState == b.takeState && a.takePattern == b.takePattern && a.takeSourceKind == b.takeSourceKind
            && a.takeSourceUid == b.takeSourceUid && a.running == b.running && a.hostDriven == b.hostDriven && a.hostPlaying == b.hostPlaying
            && a.playsSong == b.playsSong && a.recordFlag == b.recordFlag && a.drumOverdub == b.drumOverdub;
    }

    /** How SliceLab was loaded, for the processors made while this is alive (a plug-in follows a
        host's play head; the standalone app and SliceBox never do). */
    struct LoadedAs
    {
        explicit LoadedAs (bool standalone) : before (juce::PluginHostType::jucePlugInClientCurrentWrapperType)
        {
            juce::PluginHostType::jucePlugInClientCurrentWrapperType
                = standalone ? juce::AudioProcessor::wrapperType_Standalone : juce::AudioProcessor::wrapperType_VST3;
        }
        ~LoadedAs() { juce::PluginHostType::jucePlugInClientCurrentWrapperType = before; }
        const juce::AudioProcessor::WrapperType before;
    };

    struct Rig
    {
        LoadedAs loadedAs;
        SliceLabProcessor p;
        seq::Sequencer& sq;
        FakeHost host;
        juce::AudioBuffer<float> io { 2, kBlock };
        std::unique_ptr<juce::AudioProcessorEditor> ed;
        SegmentedControl* pages = nullptr;
        juce::Button* rec = nullptr;
        juce::Button* play = nullptr;
        juce::Button* stop = nullptr;
        int64_t samples = 0;          // audio time so far, callbacks that missed the lock included
        int callbacks = 0, missed = 0;
        int clicks = 0;               // metronome clicks since resetHeard()
        float drumsPeak = 0.0f, bassPeak = 0.0f, trackPeak = 0.0f;
        int64_t firstDrums = -1;      // the sample the drums were first heard at since resetHeard()
        float missedPeak = 0.0f;      // the loudest output of a callback that missed the lock
        std::function<float (int64_t)> input;   // the audio coming in (the sidechain), by sample; none = silence
        // 2.2b: the snapshot after the last callback made on the owning thread (see checkSnapshot)
        const std::thread::id owner = std::this_thread::get_id();
        slicelab::TransportSnapshot seen;
        std::atomic<bool> seenIsOld { false };   // callbacks ran on another thread since (the paced runs)

        explicit Rig (bool standalone = false) : loadedAs (standalone), sq (p.getSequencerUnlocked())
        {
            p.setPlayConfigDetails (2, 2, kRate, kBlock);
            p.prepareToPlay (kRate, kBlock);
            p.setOwnTempo (120.0);
            p.setStemTap (true, kBlock);
            if (! standalone) p.setPlayHead (&host);
        }
        ~Rig()
        {
            ed.reset();
            p.setPlayHead (nullptr);
        }

        void resetHeard() { clicks = 0; drumsPeak = bassPeak = trackPeak = 0.0f; firstDrums = -1; }

        /** One audio callback of `size` samples (at most kBlock). False if it missed the data lock (see FakeHost). */
        bool block (const juce::MidiBuffer& midi = {}, int size = kBlock)
        {
            io.clear();
            if (input)
                for (int i = 0; i < size; ++i)
                    for (int c = 0; c < 2; ++c) io.setSample (c, i, input (samples + i));
            juce::AudioBuffer<float> view (io.getArrayOfWritePointers(), 2, size);
            juce::MidiBuffer m (midi);
            const int before = host.asked.load();
            p.processBlock (view, m);
            const bool ran = p.isStandaloneApp() || host.asked.load() != before;
            if (std::this_thread::get_id() == owner) checkSnapshot (ran, size);
            else seenIsOld.store (true, std::memory_order_relaxed);
            if (! ran) missedPeak = juce::jmax (missedPeak, io.getMagnitude (0, size));
            if (ran)
            {
                const auto& stems = p.getStemBlock();
                const float d = stems.getMagnitude (2 * SliceLabProcessor::stemDrums, 0, size);
                if (d > 1.0e-5f && firstDrums < 0)
                    for (int i = 0; i < size; ++i)
                        if (std::abs (stems.getSample (2 * SliceLabProcessor::stemDrums, i)) > 1.0e-5f) { firstDrums = samples + i; break; }
                drumsPeak = juce::jmax (drumsPeak, d);
                bassPeak = juce::jmax (bassPeak, stems.getMagnitude (2 * SliceLabProcessor::stemBass, 0, size));
                trackPeak = juce::jmax (trackPeak, stems.getMagnitude (2 * SliceLabProcessor::stemTrack0, 0, size));
                const seq::Click* c = nullptr;
                clicks += sq.getClicks (c);
            }
            else ++missed;
            ++callbacks;
            samples += size;
            if (host.playing) host.ppq += size / kRate * host.bpm / 60.0;   // Live's time passes either way
            return ran;
        }
        /** 2.2b: the snapshot after a callback, against the one before it and against what is seen
            from here. Only what holds today is checked (the review's criterion 5). The message thread
            and the audio thread are the same thread here, so every comparison is exact. `ran` is
            the fake host's own answer (was it asked for the position?), independent of the counters;
            the standalone rig has no such detector, so there the snapshot's own word is taken. */
        void checkSnapshot (bool ranByHost, int size)
        {
            auto& w = snapshotWatch;
            const auto was = seen;
            const bool compare = ! seenIsOld.exchange (false, std::memory_order_relaxed);
            seen = p.transportSnapshot();
            const auto& a = seen.audio;
            const auto& c = a.counters;
            const auto& b = was.audio.counters;
            ++w.looked;
            ++(a.ran ? w.ranSeen : w.missedSeen);
            if (! seen.published || ! seen.fresh) w.fault ("a callback's state was not published, or not new");
            if (! p.isStandaloneApp() && a.ran != ranByHost) w.fault ("'ran' disagrees with the host's own count of position requests");
            if (c.callbacks != c.ran + c.dataLockMisses) w.fault ("callbacks != ran + missed");
            if (a.blockSamples != size) w.fault ("the callback's length");
            if (a.sequencerAge() != c.missRun) w.fault ("the sequencer part's age is not the run of misses");
            if (c.longestMissRun < c.missRun) w.fault ("the longest run is shorter than the current one");
            if (c.deferredReleasesKept != c.deferredReleasesApplied + c.deferredReleasesDiscarded + c.deferredReleasesWaiting)
                w.fault ("releases kept != applied + discarded + waiting");
            if (c.deferredPanicsKept < c.deferredPanicsApplied + c.deferredPanicsDiscarded
                || c.deferredPanicsKept > c.deferredPanicsApplied + c.deferredPanicsDiscarded + 1) w.fault ("panics kept, applied and discarded disagree");
            if (c.queueDrops != p.getDroppedRecordedInput()) w.fault ("queue drops are not the processor's own count");
            if (a.captureState != (int) p.getRecState() || a.captureLength != p.getRecLength()) w.fault ("the capture's state or length");
            if (a.captureLockMissed && ! a.captureTried) w.fault ("a capture lock missed without a capture");
            if (c.captureLockMissesActive > c.captureLockMisses) w.fault ("active capture misses exceed all capture misses");
            if (compare)
            {
                if (c.callbacks != b.callbacks + 1) w.fault ("the callback number did not go up by one");
                if (c.captureLockMisses != b.captureLockMisses + (a.captureLockMissed ? 1u : 0u)) w.fault ("capture-lock misses and the callback's own flag disagree");
                if (c.longestMissRun < b.longestMissRun || c.lostNoteOns < b.lostNoteOns || c.queueDrops < b.queueDrops
                    || c.deferredReleasesKept < b.deferredReleasesKept || c.deferredReleasesApplied < b.deferredReleasesApplied
                    || c.deferredReleasesDiscarded < b.deferredReleasesDiscarded || c.deferredPanicsApplied < b.deferredPanicsApplied
                    || c.captureLockMissesActive < b.captureLockMissesActive) w.fault ("a count went down");
                if (a.ran)
                {
                    if (c.ran != b.ran + 1 || c.dataLockMisses != b.dataLockMisses || c.missedSamples != b.missedSamples) w.fault ("a callback that ran: the counts");
                    if (a.sequencer.missedBefore != b.missRun || a.sequencer.missedSamplesBefore != b.missRunSamples) w.fault ("a callback that ran: the run of misses before it");
                    if (c.lostNoteOns != b.lostNoteOns || c.deferredReleasesKept != b.deferredReleasesKept) w.fault ("a callback that ran lost or kept MIDI");
                }
                else
                {
                    if (c.ran != b.ran || c.dataLockMisses != b.dataLockMisses + 1 || c.missedSamples != b.missedSamples + (uint64_t) size
                        || c.missRun != b.missRun + 1 || c.missRunSamples != b.missRunSamples + (uint64_t) size) w.fault ("a missed callback: the counts");
                    if (a.sequencerAsOf != was.audio.sequencerAsOf || ! sameSequencer (a.sequencer, was.audio.sequencer))
                        w.fault ("a missed callback changed the sequencer part");
                    if (c.deferredReleasesApplied != b.deferredReleasesApplied || c.deferredPanicsApplied != b.deferredPanicsApplied) w.fault ("a missed callback applied a release");
                }
            }
            if (a.ran)
            {
                const auto& q = a.sequencer;
                if (c.missRun != 0 || c.missRunSamples != 0 || a.sequencerAsOf != c.callbacks) w.fault ("a callback that ran: its own state");
                if (q.running != sq.isRunning() || q.hostDriven != sq.isHostDriven() || q.takeState != (int) sq.getTakeState()
                    || q.takePattern != sq.takePattern() || q.drumOverdub != sq.isDrumOverdub() || q.step != sq.getStep()
                    || ! juce::exactlyEqual (q.blockStartBeat, sq.beatAt (0)) || q.recordFlag != sq.recording.load())
                    w.fault ("the sequencer part is not what the sequencer says");
                // 2C, as far as it holds today (2A-R2, R9): once a callback has run, nothing counts in or
                // records with the transport stopped, and a take in progress has the one destination.
                const bool inTake = q.takeState == (int) seq::TakeState::countIn || q.takeState == (int) seq::TakeState::recording;
                if (inTake)
                {
                    ++w.takeCallbacks;
                    if (! q.running) w.fault ("2C: counting in or recording with the transport stopped");
                    const auto& o = was.audio.sequencer;
                    const bool wasInTake = o.takeState == (int) seq::TakeState::countIn || o.takeState == (int) seq::TakeState::recording;
                    // (Takes carry no id yet: finding A. A take that went from counting in to recording, or
                    // stayed in its state, between two callbacks that ran is taken to be the same take.)
                    const bool sameTake = wasInTake && (o.takeState == q.takeState || o.takeState == (int) seq::TakeState::countIn);
                    if (compare && was.audio.ran && sameTake
                        && (q.takePattern != o.takePattern || q.takeSourceKind != o.takeSourceKind || q.takeSourceUid != o.takeSourceUid))
                        w.fault ("2C: a take's destination changed during the take");
                }
            }
        }
        void run (int n) { while (n-- > 0) block(); }
        bool on (int channel, int key, int velocity = 100)
        {
            juce::MidiBuffer m;
            m.addEvent (juce::MidiMessage::noteOn (channel, key, (juce::uint8) velocity), 0);
            return block (m);
        }
        bool off (int channel, int key)
        {
            juce::MidiBuffer m;
            m.addEvent (juce::MidiMessage::noteOff (channel, key), 0);
            return block (m);
        }
        /** `n` callbacks in a row that miss the data lock, because the message thread holds it for
            an edit while they run (as a drain or any sequencer edit does, for a much shorter time).
            `midiFor` gives the MIDI of the i-th. Returns how many did miss (all of them). */
        int missedBlocks (int n, const std::function<juce::MidiBuffer (int)>& midiFor = {})
        {
            int didMiss = 0;
            p.editSequencer ([&] (seq::Sequencer&)
            {
                for (int i = 0; i < n; ++i)
                    if (! block (midiFor ? midiFor (i) : juce::MidiBuffer())) ++didMiss;
            }, false);
            return didMiss;
        }
        /** As Live sets a plug-in up: the main input off and a stereo sidechain, which is then the
            two channels of every callback's buffer on the way in. */
        bool useSidechain()
        {
            auto layout = p.getBusesLayout();
            layout.inputBuses.getReference (0) = juce::AudioChannelSet::disabled();
            layout.inputBuses.getReference (1) = juce::AudioChannelSet::stereo();
            const bool ok = p.setBusesLayout (layout);
            p.prepareToPlay (kRate, kBlock);
            p.setStemTap (true, kBlock);
            return ok;
        }
        /** What the processor's own 20 ms timer does (these tests run no message loop). */
        void tick() { ((juce::Timer&) p).timerCallback(); }

        //==============================================================================
        // Pages, with no editor: what the editor's page switch tells the processor.
        void showPage (int page)
        {
            p.viewMode = page;
            p.setDrumWorkMode (page == SliceLabProcessor::kDrumPage);
            p.setBassWorkMode (page == SliceLabProcessor::kBassPage);
            p.setTrackWorkMode (page == 1);
        }
        /** A track of four chops, selected (the Tracks page needs one). */
        int addTrack()
        {
            slicelab::SampleData d;
            d.sampleRate = kRate;
            d.audio.setSize (2, 48000);
            juce::Random r (3);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 48000; ++i) d.audio.setSample (c, i, r.nextFloat() * 0.5f - 0.25f);
            for (int c = 0; c < 4; ++c)
            {
                slicelab::Slice sl;
                sl.start = c * 12000;
                sl.end = (c + 1) * 12000;
                d.slices.push_back (sl);
            }
            p.addProgramFromAudio (std::move (d), "Loop");
            juce::String error;
            const int index = p.sliceToNewTrack (error);
            p.currentTrack = index;
            return index;
        }
        /** Puts a kick on the first step of the Drums page's working pattern (so playback is heard
            from its first sample). */
        void kickOnStepOne()
        {
            p.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& lane : s.drumWork.lanes)
                    if (lane.kind == seq::LaneKind::drum && lane.index == DrumSynth::kick) lane.steps[0].on = true;
            }, false);
        }

        //==============================================================================
        // The editor and its toolbar (the buttons SliceBox's panel presses too).
        void openEditor()
        {
            ed.reset (p.createEditor());
            ed->setSize (1440, 880);
            pages = nullptr;
            rec = play = stop = nullptr;
            for (auto* child : ed->getChildren())
            {
                if (auto* c = dynamic_cast<SegmentedControl*> (child); c != nullptr && pages == nullptr) pages = c;
                if (auto* b = dynamic_cast<juce::TextButton*> (child))
                {
                    if ((bool) b->getProperties()["masterRed"]) rec = b;
                    if ((bool) b->getProperties()["masterGreen"]) play = b;
                    if (b->getTitle() == "Stop") stop = b;
                }
            }
        }
        void closeEditor() { ed.reset(); pages = nullptr; rec = play = stop = nullptr; }
        bool hasToolbar() const { return pages != nullptr && rec != nullptr && play != nullptr && stop != nullptr; }
        /** A page by its number in these tests (see pageButton): 3 Tracks, 4 Bass, 5 Drums, 6 Seq, 8 Grid. */
        void page (int withDigAndSampler) { pages->setSelected (pageButton (withDigAndSampler), true); }
        /** The editor's own 30 Hz timer. */
        void editorTick() { if (ed != nullptr) ((juce::Timer&) dynamic_cast<SliceLabEditor&> (*ed)).timerCallback(); }

        //==============================================================================
        int stepsOn (const seq::Pattern& pat, seq::LaneKind kind, int index = -1) const
        {
            int n = 0;
            for (const auto& lane : pat.lanes)
                if (lane.kind == kind && (index < 0 || lane.index == index))
                    for (int i = 0; i < seq::kMaxSteps; ++i) n += lane.steps[(size_t) i].on ? 1 : 0;
            return n;
        }
        juce::MemoryBlock save() { juce::MemoryBlock m; p.getStateInformation (m); return m; }
        juce::MemoryBlock saveOffThread()
        {
            juce::MemoryBlock m;
            std::thread writer ([&] { p.getStateInformation (m); });
            writer.join();
            return m;
        }
    };

    /** What Play did, read from the audio thread's side: the beat the first callback after it
        started at (0 = the pattern's first step; negative = a count-in still to run), and how many
        callbacks ran before the pattern's first step showed. */
    struct Start { double firstBeat = 0.0; int callbacksBeforeStepOne = 0; bool running = false; };
    Start startOf (Rig& r, int limit = 1000)
    {
        Start s;
        r.block();
        s.running = r.sq.isRunning();
        s.firstBeat = r.sq.beatAt (0);
        while (r.sq.getStep() < 0 && s.callbacksBeforeStepOne < limit) { r.block(); ++s.callbacksBeforeStepOne; }
        return s;
    }
    bool near (double a, double b, double tolerance = 1.0e-9) { return std::abs (a - b) <= tolerance; }

    //==============================================================================
    // J28: Rec, Stop and Play in quick succession, before the audio thread has run a callback.
    void quickSuccession()
    {
        std::cout << "\nTransport: Rec, Stop and Play before the next audio callback (J28)\n";
        // a count-in of one bar is 4 beats = 96,000 samples = 187.5 callbacks of 512
        const int barCallbacks = (int) std::ceil (4.0 / kBeatsPerBlock);

        // The reference: Play from a stop, nothing before it.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.kickOnStepOne();
            r.run (4);
            r.resetHeard();
            const int64_t at = r.samples;
            r.sq.setInternalPlay (true);   // what the toolbar's Play does on the Drums page
            const auto s = startOf (r);
            CHECK (s.running && near (s.firstBeat, 0.0) && s.callbacksBeforeStepOne == 0,
                   "Drums: Play from a stop starts at the pattern's first step, in the next callback");
            CHECK (r.firstDrums >= at && r.firstDrums <= at + 2, "and its first kick is heard in that callback's first samples");
        }

        // Drums Rec (new pattern and Overdub) -> Stop -> Play with no callback in between.
        for (const bool overdub : { false, true })
        {
            const juce::String name (overdub ? "Drums Overdub" : "Drums Rec");
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.kickOnStepOne();
            r.run (4);
            if (overdub) r.p.startDrumRecording(); else r.p.recordNewDrumPattern();
            CHECK (r.p.isDrumRecording() && r.sq.isInternalPlay() && ! r.sq.isRunning(),
                   name + ": Rec from a stop is asked for at once; nothing runs until the next callback");
            // the toolbar's Stop, as SliceLabEditor::toolbarPlayback (false) does it
            r.p.stopDrumRecording();
            r.p.setToolbarPlayback (0, false);
            CHECK (! r.p.isDrumRecording() && ! r.sq.isInternalPlay() && ! r.sq.isRunning(),
                   name + ", Stop: nothing records or plays");
            r.resetHeard();
            const int64_t at = r.samples;
            r.sq.setInternalPlay (true);   // the toolbar's Play
            const auto s = startOf (r);
            CHECK (s.running && near (s.firstBeat, -4.0),
                   "today: " + name + ", Stop, Play with no callback between: Play starts a bar early (a count-in nobody asked for)");
            CHECK (s.callbacksBeforeStepOne == barCallbacks,
                   "today: the pattern's first step comes " + juce::String (barCallbacks) + " callbacks (one bar) after Play");
            CHECK (r.clicks == 0 && ! r.p.isDrumRecording() && r.sq.countInBeatsLeft() == 0,
                   "today: that bar is silent and nothing shows it: no click, Rec is off, no count-in beats left");
            if (overdub)
                CHECK (r.firstDrums >= at + 4 * kSamplesPerBeat && r.firstDrums <= at + 4 * kSamplesPerBeat + 2,
                       "today: the first kick is heard 96,000 samples (2 s) after Play, not at once");
            else
                CHECK (r.stepsOn (r.sq.drumWork, seq::LaneKind::drum) == 0,
                       "today: Rec then Stop left the page on a new, empty pattern (J12 fixes this in 2.5)");
            // the flag is used up: Stop and Play again is clean
            r.p.setToolbarPlayback (0, false);
            r.block();
            r.sq.setInternalPlay (true);
            const auto again = startOf (r);
            CHECK (near (again.firstBeat, 0.0) && again.callbacksBeforeStepOne == 0, name + ": the next Stop and Play starts at once");
        }

        // One callback between Rec and Stop is enough for it not to happen.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.kickOnStepOne();
            r.run (4);
            r.p.startDrumRecording();
            r.block();
            CHECK (r.sq.isRunning() && near (r.sq.beatAt (0), -4.0), "Drums Overdub from a stop: the count-in starts a bar before the first step");
            r.p.stopDrumRecording();
            r.p.setToolbarPlayback (0, false);
            r.sq.setInternalPlay (true);
            const auto s = startOf (r);
            CHECK (near (s.firstBeat, 0.0) && s.callbacksBeforeStepOne == 0,
                   "Drums Overdub, one callback, Stop, Play: Play starts at once (the stale count-in needs Rec and Stop inside one callback)");
        }

        // The stale count-in doesn't wear off: it waits for the next Play, however long that takes,
        // on whatever page, with whatever the count-in setting is by then.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.run (4);
            r.p.startDrumRecording();
            r.p.stopDrumRecording();
            r.p.setToolbarPlayback (0, false);
            r.run (500);   // more than five seconds stopped
            CHECK (! r.sq.isRunning(), "Drums Overdub then Stop at once: stopped, and it stays stopped");
            r.sq.countInBars = 2;
            r.showPage (SliceLabProcessor::kBassPage);
            r.sq.setInternalPlay (true);   // the toolbar's Play on the Bass page
            const auto s = startOf (r);
            CHECK (near (s.firstBeat, -8.0),
                   "today: the leftover count-in waits through 500 stopped callbacks and a page change, and takes the count-in setting of the moment (2 bars on Bass)");
        }

        // Pressing Rec again instead is a real count-in, and uses the flag up.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.run (4);
            r.p.startDrumRecording();
            r.p.stopDrumRecording();
            r.p.setToolbarPlayback (0, false);
            r.resetHeard();
            r.p.startDrumRecording();
            const auto s = startOf (r);
            // 4 clicks count in, and the 5th is the take's own first beat (Click is on while recording)
            CHECK (near (s.firstBeat, -4.0) && s.callbacksBeforeStepOne == barCallbacks && r.clicks == 5 && r.p.isDrumRecording(),
                   "Drums Overdub, Stop, Overdub: one count-in of one bar with its clicks, then it records");
            r.p.stopDrumRecording();
            r.p.setToolbarPlayback (0, false);
            r.block();
            r.sq.setInternalPlay (true);
            const auto after = startOf (r);
            CHECK (near (after.firstBeat, 0.0), "and that count-in used the leftover up: Stop and Play then starts at once");
        }

        // Rec and Rec again with no callback between: the pass is off, the loop plays, after a silent bar.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.run (4);
            r.p.startDrumRecording();
            r.p.stopDrumRecording();   // Rec again, as recordPagePattern does on Drums
            r.resetHeard();
            const auto s = startOf (r);
            CHECK (s.running && near (s.firstBeat, -4.0) && r.clicks == 0 && ! r.p.isDrumRecording(),
                   "today: Drums Rec then Rec again at once: the loop plays, after a silent bar");
        }

        // Tracks and Bass: clean.
        for (const int pg : { 1, SliceLabProcessor::kBassPage })
        {
            const juce::String name (pg == 1 ? "Tracks" : "Bass");
            Rig r;
            if (pg == 1) r.addTrack();
            r.showPage (pg);
            r.run (4);
            juce::String error;
            const seq::RecordingSource source = pg == 1 ? seq::RecordingSource { seq::LaneKind::trackPad, r.p.getTrack (0).uid }
                                                        : seq::RecordingSource { seq::LaneKind::bass, 0 };
            const int target = r.p.recordNewPattern (error, source);
            CHECK (target >= 0 && r.sq.getTakeState() == seq::TakeState::armed && r.sq.isInternalPlay() && ! r.sq.isRunning(),
                   name + ": Rec from a stop arms a take at once; nothing runs until the next callback");
            r.p.setToolbarPlayback (0, false);   // the toolbar's Stop
            CHECK (r.sq.getTakeState() == seq::TakeState::idle && ! r.sq.isInternalPlay(), name + ", Stop: no take, nothing plays");
            r.sq.setInternalPlay (true);
            const auto s = startOf (r);
            CHECK (s.running && near (s.firstBeat, 0.0) && s.callbacksBeforeStepOne == 0 && r.sq.getTakeState() == seq::TakeState::idle,
                   name + ": Rec, Stop, Play with no callback between: Play starts at once, with no take and no count-in");

            // Rec and Rec again with no callback between
            r.p.setToolbarPlayback (0, false);
            r.block();
            CHECK (r.p.recordNewPattern (error, source) >= 0, name + ": Rec again arms a take");
            r.sq.stopTake();   // Rec again, as the toolbar does
            const auto again = startOf (r);
            CHECK (again.running && near (again.firstBeat, 0.0) && r.sq.getTakeState() == seq::TakeState::idle,
                   name + ": Rec then Rec again at once: the loop plays from its first step, with no take");
        }
    }

    /** Presses a toolbar button as a click or SliceBox's panel does: nothing if it's greyed. */
    bool press (juce::Button* b)
    {
        if (b == nullptr || ! b->isEnabled() || ! b->onClick) return false;
        b->onClick();
        return true;
    }

    // J28 again, through the editor's own toolbar buttons (what a click, a touch and SliceBox's
    // panel keys all end up pressing today).
    void quickSuccessionFromToolbar()
    {
        std::cout << "\nTransport: Rec, Stop and Play from the toolbar before the next audio callback (J28)\n";
        const int barCallbacks = (int) std::ceil (4.0 / kBeatsPerBlock);
        for (const bool standalone : { false, true })
        {
            const juce::String where (standalone ? "standalone" : "plug-in, Live stopped");
            Rig r (standalone);
            r.p.viewMode = SliceLabProcessor::kDrumPage;
            r.openEditor();
            CHECK (r.hasToolbar() && r.sq.drumWorkMode.load(), where + ": the editor opens on the Drums page with its toolbar");
            if (! r.hasToolbar()) continue;
            r.kickOnStepOne();
            r.run (4);
            r.editorTick();
            CHECK (press (r.rec), where + ": Rec is available on Drums from a stop");
            CHECK (r.p.isDrumRecording() && r.stop->isEnabled(), "Rec lights at once and Stop is available, before any callback");
            CHECK (press (r.stop), "Stop is pressed before any callback");
            CHECK (! r.p.isDrumRecording() && ! r.sq.isInternalPlay() && r.play->isEnabled() && ! r.rec->getToggleState(),
                   "after Stop the toolbar shows a plain stop: Rec off, Play available");
            r.resetHeard();
            CHECK (press (r.play), "Play is pressed before any callback");
            const auto s = startOf (r);
            CHECK (s.running && near (s.firstBeat, -4.0) && s.callbacksBeforeStepOne == barCallbacks && r.clicks == 0,
                   "today: " + where + ": toolbar Rec, Stop, Play at once: Play waits through a silent bar");
            r.editorTick();
            CHECK (r.play->getToggleState() && ! r.rec->getToggleState(), "the toolbar shows it playing, not recording or counting in");
        }
    }

    //==============================================================================
    // The plug-in window closed and opened again during a take (J18), with what the take's
    // destination, the saved notes and a held note's length are afterwards.
    struct BassNote { int step = -1; int note = -1; int ties = 0; double hold = 0.0; double phase = 0.0; };
    std::vector<BassNote> bassNotes (const seq::Pattern& pat)
    {
        std::vector<BassNote> out;
        for (const auto& lane : pat.lanes)
            if (lane.kind == seq::LaneKind::bass)
                for (int i = 0; i < seq::kMaxSteps; ++i)
                    if (lane.steps[(size_t) i].on)
                        out.push_back ({ i, lane.steps[(size_t) i].note, lane.steps[(size_t) i].ties,
                                         lane.hitsAt (i).empty() ? 0.0 : lane.hitsAt (i)[0].holdBeats,
                                         lane.hitsAt (i).empty() ? 0.0 : lane.hitsAt (i)[0].phase });
        return out;
    }

    void editorClosedDuringTake()
    {
        std::cout << "\nTransport: the editor closed and opened again during a take (J18)\n";
        for (const int pg : { 3, 4, 5 })   // Tracks, Bass, Drums (page numbers as pageButton counts them)
        {
            const juce::String name (pg == 3 ? "Tracks" : pg == 4 ? "Bass" : "Drums");
            const int viewMode = pg == 3 ? 1 : pg == 4 ? SliceLabProcessor::kBassPage : SliceLabProcessor::kDrumPage;
            Rig r;
            if (pg == 3) r.addTrack();
            r.p.viewMode = viewMode;
            r.openEditor();
            if (! r.hasToolbar()) { CHECK (false, name + ": the editor's toolbar is found"); continue; }
            r.run (4);
            CHECK (press (r.rec), name + ": Rec from the toolbar");
            r.run (200);   // past the one-bar count-in
            auto recordingNow = [&] { return pg == 5 ? r.p.isDrumRecording() && r.sq.drumOverdubStepAt (0) >= 0
                                                     : r.sq.getTakeState() == seq::TakeState::recording; };
            CHECK (recordingNow() && r.sq.isRunning(), name + ": recording after the count-in");
            const auto& work = pg == 3 ? r.sq.trackWork : pg == 4 ? r.sq.bassWork : r.sq.drumWork;
            const auto kind = pg == 3 ? seq::LaneKind::trackPad : pg == 4 ? seq::LaneKind::bass : seq::LaneKind::drum;
            auto play = [&] (int n)
            {
                if (pg == 4) { r.on (16, 40 + n); r.run (10); r.off (16, 40 + n); }
                else r.on (1, r.p.getRootNote() + n);
                r.run (30);   // apart, so each lands on its own step
            };
            play (0);
            r.tick();
            r.editorTick();
            CHECK (r.stepsOn (work, kind) == 1, name + ": a note with the editor open is in the pattern");
            const double beatBefore = r.sq.beatAt (0);

            r.closeEditor();
            r.run (2);
            CHECK (recordingNow() && r.sq.isRunning() && r.sq.beatAt (0) > beatBefore,
                   name + ": closing the editor leaves the take recording and the transport running");
            play (1);
            // a note held while the window is closed and let go after it opens again (Bass)
            if (pg == 4) r.on (16, 50);
            r.run (20);
            r.tick();
            CHECK (r.stepsOn (work, kind) == (pg == 4 ? 3 : 2), name + ": notes played with the editor closed are in the pattern");
            const auto closedSave = r.saveOffThread();

            r.openEditor();
            r.run (2);
            r.editorTick();
            CHECK (recordingNow() && r.sq.isRunning(), name + ": opening a new editor leaves the take recording");
            CHECK (r.hasToolbar() && r.rec->getToggleState() && r.stop->isEnabled(),
                   name + ": the new editor's toolbar shows the recording (Rec lit, Stop available)");
            if (pg == 4)
            {
                r.run (60);
                r.off (16, 50);
            }
            play (2);
            r.tick();
            r.editorTick();
            const int expected = pg == 4 ? 4 : 3;
            CHECK (r.stepsOn (work, kind) == expected, name + ": every note is in the pattern once, across the two editors");

            // the destination: one pattern slot, the one the page shows
            const int slot = pg == 3 ? r.sq.trackWorkFrom.load() : pg == 4 ? r.sq.bassWorkFrom.load() : r.sq.drumWorkFrom.load();
            CHECK (juce::isPositiveAndBelow (slot, r.sq.patternCount()) && r.stepsOn (r.sq.patterns[(size_t) slot], kind) == expected,
                   name + ": the take's pattern slot holds the same notes");
            CHECK (press (r.stop), name + ": Stop from the new editor's toolbar");
            r.run (2);
            r.tick();
            CHECK (! recordingNow() && ! r.sq.isRunning() && r.p.canUndo(), name + ": Stop ends it, kept, with an undo step");
            const int slotAfter = pg == 3 ? r.sq.trackWorkFrom.load() : pg == 4 ? r.sq.bassWorkFrom.load() : r.sq.drumWorkFrom.load();
            CHECK (slotAfter == slot && r.stepsOn (work, kind) == expected, name + ": the destination and the notes are unchanged by Stop");

            // saved, from the message thread and from another one, and loaded again
            for (const bool offThread : { false, true })
            {
                const auto saved = offThread ? r.saveOffThread() : r.save();
                Rig q;
                if (pg == 3) q.addTrack();
                q.p.setStateInformation (saved.getData(), (int) saved.getSize());
                const auto& qs = q.p.getSequencer();
                const auto& qwork = pg == 3 ? qs.trackWork : pg == 4 ? qs.bassWork : qs.drumWork;
                const int qslot = pg == 3 ? qs.trackWorkFrom.load() : pg == 4 ? qs.bassWorkFrom.load() : qs.drumWorkFrom.load();
                const juce::String how (offThread ? " (saved off the message thread)" : " (saved on the message thread)");
                CHECK (q.stepsOn (qwork, kind) == expected && qslot == slot
                       && juce::isPositiveAndBelow (qslot, qs.patternCount()) && q.stepsOn (qs.patterns[(size_t) qslot], kind) == expected,
                       name + ": the saved project has every note, in the same pattern slot" + how);
                CHECK (! qs.isRunning() && ! qs.isInternalPlay() && qs.getTakeState() == seq::TakeState::idle && ! qs.isDrumOverdub(),
                       name + ": and opens stopped, not recording" + how);
                if (pg == 4)
                {
                    const auto live = bassNotes (r.sq.bassWork), loaded = bassNotes (qwork);
                    bool same = live.size() == loaded.size();
                    for (size_t i = 0; same && i < live.size(); ++i)
                        same = live[i].step == loaded[i].step && live[i].note == loaded[i].note && live[i].ties == loaded[i].ties
                               && near (live[i].hold, loaded[i].hold);
                    CHECK (same, "Bass: every saved note has the step, pitch and length it has on screen" + how);
                }
            }
            if (pg == 4)
            {
                // the note held across the reopening: 20 + 2 + 60 callbacks between its on and its off
                const auto notes = bassNotes (r.sq.bassWork);
                const auto held = std::find_if (notes.begin(), notes.end(), [] (const BassNote& n) { return n.note == 50; });
                CHECK (held != notes.end() && near (held->hold, 83 * kBeatsPerBlock, 1.0e-6),
                       "Bass: a note held while the editor was closed and reopened has the length it was held for");
                // the save made while the window was closed and the key was down: its length so far
                Rig q;
                q.p.setStateInformation (closedSave.getData(), (int) closedSave.getSize());
                const auto then = bassNotes (q.p.getSequencer().bassWork);
                const auto down = std::find_if (then.begin(), then.end(), [] (const BassNote& n) { return n.note == 50; });
                CHECK (then.size() == 3 && down != then.end() && near (down->hold, 21 * kBeatsPerBlock, 1.0e-6),
                       "Bass: a save with the editor closed and a key down holds the note with its length so far");
            }
        }
    }

    //==============================================================================
    // Saves during the stages of a recording, from both threads: what a project saved at that
    // moment holds when it is opened again.
    void savesDuringRecording()
    {
        std::cout << "\nTransport: saves while arming, counting in and recording, from both threads\n";
        for (const bool offThread : { false, true })
        {
            const juce::String how (offThread ? " (off the message thread)" : " (on the message thread)");
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            // a bass pattern of two notes, bound to a slot
            r.p.editSequencer ([] (seq::Sequencer& s)
            {
                seq::Lane lane;
                lane.kind = seq::LaneKind::bass;
                for (const int i : { 0, 8 }) { lane.steps[(size_t) i].on = true; lane.steps[(size_t) i].note = 48; }
                s.bassWork.lanes.push_back (lane);
            });
            const int slot = r.sq.bassWorkFrom.load();
            CHECK (juce::isPositiveAndBelow (slot, r.sq.patternCount()) && bassNotes (r.sq.patterns[(size_t) slot]).size() == 2,
                   "Bass: two notes entered on the page are a pattern in a slot" + how);
            auto save = [&] { return offThread ? r.saveOffThread() : r.save(); };
            auto loaded = [] (const juce::MemoryBlock& m)
            {
                auto q = std::make_unique<Rig>();
                q->p.setStateInformation (m.getData(), (int) m.getSize());
                return q;
            };
            const auto before = save();
            const auto markBefore = r.p.getEditMark();
            r.run (4);

            // Rec (a new pattern), saved before any callback: armed
            juce::String error;
            CHECK (r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 }) >= 0, "Bass: Rec arms a new pattern" + how);
            {
                const auto q = loaded (save());
                const auto& qs = q->p.getSequencer();
                CHECK (bassNotes (qs.patterns[(size_t) slot]).size() == 2, "a save while armed keeps the old pattern's notes in its slot" + how);
                CHECK (bassNotes (qs.bassWork).empty() && qs.bassWorkFrom.load() == -1,
                       "today: a save while armed already holds Rec's preparation: the page on a new, empty pattern" + how);
                CHECK (qs.getTakeState() == seq::TakeState::idle && ! qs.isInternalPlay(), "and it opens stopped, with no take" + how);
            }
            // during the count-in
            r.run (90);
            CHECK (r.sq.getTakeState() == seq::TakeState::countIn && r.sq.countInBeatsLeft() == 3, "Bass: counting in, 3 beats left" + how);
            {
                const auto q = loaded (save());
                const auto& qs = q->p.getSequencer();
                CHECK (bassNotes (qs.patterns[(size_t) slot]).size() == 2 && bassNotes (qs.bassWork).empty() && qs.bassWorkFrom.load() == -1,
                       "today: a save during the count-in holds the same preparation and nothing else" + how);
            }
            CHECK (r.p.getEditMark() != markBefore, "today: Rec's preparation already counts as an unsaved change, before a note is played" + how);
            // recording, with one note finished and one key still down
            r.run (110);
            CHECK (r.sq.getTakeState() == seq::TakeState::recording, "Bass: recording" + how);
            r.on (16, 40);
            r.run (10);
            r.off (16, 40);
            r.run (30);
            r.on (16, 45);
            r.run (40);
            {
                const auto q = loaded (save());
                const auto& qs = q->p.getSequencer();
                const auto notes = bassNotes (qs.bassWork);
                const int qslot = qs.bassWorkFrom.load();
                CHECK (notes.size() == 2 && qslot >= 0 && qslot != slot && bassNotes (qs.patterns[(size_t) qslot]).size() == 2,
                       "a save while recording holds both notes, in the take's own new slot" + how);
                CHECK (notes.size() == 2 && near (notes[0].hold, 11 * kBeatsPerBlock, 1.0e-6) && near (notes[1].hold, 41 * kBeatsPerBlock, 1.0e-6),
                       "the finished note has its length, and the key still down its length so far" + how);
                CHECK (bassNotes (qs.patterns[(size_t) slot]).size() == 2, "and the pattern Rec left keeps its two notes" + how);
            }
            r.tick();
            CHECK (r.sq.heldNote().note == 45 && r.sq.getTakeState() == seq::TakeState::recording,
                   "the save leaves the live take recording with the key down" + how);
            r.off (16, 45);
            r.p.setToolbarPlayback (0, false);
            r.block();
            r.tick();
            const auto after = loaded (save());
            CHECK (bassNotes (after->p.getSequencer().bassWork).size() == 2
                   && near (bassNotes (after->p.getSequencer().bassWork)[1].hold, 41 * kBeatsPerBlock, 1.0e-6),
                   "after Stop the saved take has both notes with their final lengths" + how);
            juce::ignoreUnused (before);
        }
    }

    //==============================================================================
    // The recording queues filled by a stalled message thread (J32): what is kept, what is
    // dropped and counted, and what the transport does meanwhile.
    void queueOverflow()
    {
        std::cout << "\nTransport: the recording queues full (J32)\n";
        // Tracks: 600 pad hits with nothing taking them in. The queue holds 511.
        {
            Rig r;
            r.addTrack();
            r.showPage (1);
            juce::String error;
            r.p.recordNewPattern (error, { seq::LaneKind::trackPad, r.p.getTrack (0).uid });
            r.run (200);
            const double beatAtStart = r.sq.beatAt (0);
            for (int i = 0; i < 600; ++i) r.on (1, r.p.getRootNote() + (i % 4));
            CHECK (r.p.getDroppedRecordedInput() == 600 - 511, "Tracks: 600 hits into a queue of 511: 89 are dropped, and counted");
            CHECK (r.seen.audio.counters.queueDrops == 89 && r.seen.audio.counters.dataLockMisses == 0 && r.seen.audio.counters.lostNoteOns == 0,
                   "the snapshot says the same (2.2b): 89 queue drops, with no missed callback and no lost note-on: a full queue is not a missed lock");
            CHECK (r.sq.getTakeState() == seq::TakeState::recording && r.sq.isRunning()
                   && near (r.sq.beatAt (0), beatAtStart + 600 * kBeatsPerBlock, 1.0e-6),
                   "the take keeps recording and the transport keeps time while the queue is full");
            CHECK (r.trackPeak > 0.0f, "and the pads are still heard");
            r.tick();
            int hits = 0;
            for (const auto& lane : r.sq.trackWork.lanes) hits += (int) lane.hits.size();
            CHECK (hits == 511, "the first 511 hits are in the pattern: the ones dropped are the latest");
            const auto dropped = r.p.getDroppedRecordedInput();
            r.on (1, r.p.getRootNote());
            r.tick();
            hits = 0;
            for (const auto& lane : r.sq.trackWork.lanes) hits += (int) lane.hits.size();
            CHECK (hits == 512 && r.p.getDroppedRecordedInput() == dropped, "once taken in, the next hit is recorded again");
        }
        // Bass: a note-off dropped by a full queue.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            juce::String error;
            r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 });
            r.run (200);
            r.on (16, 60);
            r.tick();
            r.run (20);
            // fill the queue with other notes while the first key stays down (each is an on and an off)
            for (int i = 0; i < 300; ++i) { r.on (16, 40 + (i % 12)); r.off (16, 40 + (i % 12)); }
            const auto droppedBefore = r.p.getDroppedRecordedInput();
            r.off (16, 60);   // its note-off finds the queue full
            CHECK (r.p.getDroppedRecordedInput() == droppedBefore + 1 && droppedBefore == 600 - 511,
                   "Bass: with the queue full, a note-off is dropped and counted like any other event");
            r.run (2);
            CHECK (r.p.getBassNote() < 0, "the note stops sounding all the same: only its recorded length is lost");
            r.tick();
            const auto notes = bassNotes (r.sq.bassWork);
            const auto first = std::find_if (notes.begin(), notes.end(), [] (const BassNote& n) { return n.note == 60; });
            CHECK (first != notes.end() && near (first->hold, 0.0) && first->ties == 1,
                   "today: a note whose note-off was dropped keeps the default one-step length");
        }
        // Drums: 300 pad hits into a queue of 255.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.p.startDrumRecording();
            r.run (200);
            for (int i = 0; i < 300; ++i) r.on (1, r.p.getRootNote() + (i % 8));
            CHECK (r.p.getDroppedRecordedInput() == 300 - 255, "Drums: 300 hits into a queue of 255: 45 are dropped, and counted");
            CHECK (r.seen.audio.counters.queueDrops == 45 && r.seen.audio.counters.dataLockMisses == 0 && r.seen.audio.counters.lostNoteOns == 0,
                   "and in the snapshot (2.2b): 45 queue drops, no missed callback, no lost note-on");
            CHECK (r.p.isDrumRecording() && r.sq.isRunning(), "the pass keeps recording and the transport keeps running");
            r.tick();
            CHECK (r.stepsOn (r.sq.drumWork, seq::LaneKind::drum) > 0, "and what the queue held is in the pattern");
        }
    }

    //==============================================================================
    // J45: callbacks that miss the data lock. The audio thread only tries the lock; when the
    // message thread holds it the callback does nothing at all (2.0G). Phase 1.1 keeps the
    // releases such a callback carried for the next one that runs.
    juce::MidiBuffer midiOf (std::initializer_list<juce::MidiMessage> messages)
    {
        juce::MidiBuffer m;
        for (const auto& message : messages) m.addEvent (message, 0);
        return m;
    }
    juce::MidiMessage bassOn (int key) { return juce::MidiMessage::noteOn (16, key, (juce::uint8) 100); }
    juce::MidiMessage bassOff (int key) { return juce::MidiMessage::noteOff (16, key); }

    bool beginBassTake (Rig& r)
    {
        r.showPage (SliceLabProcessor::kBassPage);
        juce::String error;
        if (r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 }) < 0) return false;
        r.run (200);
        return r.sq.getTakeState() == seq::TakeState::recording;
    }
    const BassNote* noteOf (const std::vector<BassNote>& notes, int key)
    {
        for (const auto& n : notes) if (n.note == key) return &n;
        return nullptr;
    }

    void missedCallbacks()
    {
        std::cout << "\nTransport: callbacks that miss the data lock (J45)\n";
        for (const int n : { 1, 2, 50 })
        {
            const juce::String runs (juce::String (n) + (n == 1 ? " missed callback" : " missed callbacks in a row"));

            // A held note across the run, and note-ons inside it.
            {
                Rig r;
                CHECK (beginBassTake (r), runs + ": a Bass take is recording");
                r.on (16, 40);
                r.run (10);
                CHECK (r.bassPeak > 0.0f && r.p.getBassNote() == 40, "a held bass note sounds");
                const double beatBefore = r.sq.beatAt (0);
                const int missed = r.missedBlocks (n, [n] (int i)
                {
                    juce::MidiBuffer m;
                    if (i == 0) m.addEvent (bassOn (45), 0);                // a note-on in the first missed callback
                    if (n > 1 && i == n - 1) m.addEvent (bassOn (47), 0);   // and another in the last
                    return m;
                });
                CHECK (missed == n && r.missed == n, runs + ": each one missed the lock");
                CHECK (r.missedPeak == 0.0f, "today: a missed callback puts out silence, so the held note drops out for " + juce::String (n * kBlock) + " samples");
                r.block();
                CHECK (near (r.sq.beatAt (0), beatBefore + kBeatsPerBlock),
                       "today: SliceLab's own clock stood still for the run: the next callback carries on one block after the last that ran");
                CHECK (r.p.getBassNote() == 40, "the held note is still the one sounding: the note-ons in the missed callbacks never played");
                r.run (9);
                r.block (midiOf ({ bassOff (40), bassOff (45), bassOff (47) }));   // every key let go
                r.run (4);
                CHECK (r.p.getBassNote() < 0, "nothing is left sounding once the keys are let go");
                r.tick();
                const auto notes = bassNotes (r.sq.bassWork);
                const int lost = n > 1 ? 2 : 1;
                CHECK (notes.size() == 1 && noteOf (notes, 40) != nullptr,
                       "today: the " + juce::String (lost) + " note-on" + (lost > 1 ? "s" : "") + " in the missed callbacks " + (lost > 1 ? "are" : "is") + " lost: not heard, not recorded, not replayed later");
                // (2.1 review, R3; flipped in 2.2b: they are counted now, by their own count. The
                // dropped-input count stays for full queues only.)
                CHECK (r.seen.audio.counters.lostNoteOns == (uint64_t) lost, "they are counted (2.2b): " + juce::String (lost) + " lost note-on" + (lost > 1 ? "s" : "") + " in the snapshot");
                CHECK (r.p.getDroppedRecordedInput() == 0 && r.seen.audio.counters.queueDrops == 0, "and not as queue drops: the dropped-input count is for full queues only");
                // on in callback k, off in k + 21 by SliceLab's clock; n more callbacks of real time passed in between
                CHECK (noteOf (notes, 40) != nullptr && near (noteOf (notes, 40)->hold, 21 * kBeatsPerBlock, 1.0e-6),
                       "today: the held note is recorded " + juce::String (n) + " callback" + (n > 1 ? "s" : "") + " shorter than it was held: the clock didn't count the run");
                CHECK (r.sq.getTakeState() == seq::TakeState::recording && r.sq.takePattern() == r.sq.bassWorkIndex(),
                       "the take is still recording into the same pattern");
            }

            // A note-off alone in a missed callback, at every position in the run (2.1 review, R1: the
            // first version skipped some positions and looked only after two callbacks had run).
            // Each position is checked after exactly one callback that runs.
            {
                juce::StringArray stillOn, notReleased, wrongNote, wrongLength, releasedAgain;
                for (int where = 0; where < n; ++where)
                {
                    Rig r;
                    beginBassTake (r);
                    r.on (16, 52);
                    r.run (10);
                    r.missedBlocks (n, [where] (int i) { return i == where ? midiOf ({ bassOff (52) }) : juce::MidiBuffer(); });
                    const juce::String at (where + 1);
                    if (r.p.getBassNote() != 52) stillOn.add (at);
                    r.block();   // exactly one callback that runs
                    if (r.p.getBassNote() >= 0) notReleased.add (at);
                    r.tick();
                    const auto notes = bassNotes (r.sq.bassWork);
                    if (notes.size() != 1 || r.sq.heldNote().note != -1) wrongNote.add (at);
                    // on in callback k, released at the start of k + 11 by the clock, wherever in the run the note-off was
                    if (notes.size() != 1 || ! near (notes[0].hold, 11 * kBeatsPerBlock, 1.0e-6)) wrongLength.add (at);
                    r.run (20);
                    r.tick();
                    const auto later = bassNotes (r.sq.bassWork);
                    if (later.size() != 1 || r.p.getBassNote() >= 0 || r.sq.heldNote().note != -1 || ! near (later[0].hold, 11 * kBeatsPerBlock, 1.0e-6))
                        releasedAgain.add (at);
                }
                const juce::String all ("every one of the " + juce::String (n) + " position" + (n > 1 ? "s" : ""));
                CHECK (stillOn.isEmpty(), runs + ", a note-off alone in a missed callback, at " + all + ": the note is still on when the run ends" + (stillOn.isEmpty() ? "" : " (not at " + stillOn.joinIntoString (",") + ")"));
                CHECK (notReleased.isEmpty(), "the first callback that runs lets it go, at once: the release was kept (Phase 1.1)" + (notReleased.isEmpty() ? juce::String() : " (not at " + notReleased.joinIntoString (",") + ")"));
                CHECK (wrongNote.isEmpty(), "the note is recorded once, and its key is no longer held in the take" + (wrongNote.isEmpty() ? juce::String() : " (not at " + wrongNote.joinIntoString (",") + ")"));
                CHECK (wrongLength.isEmpty(), "its recorded length runs to that first callback" + (wrongLength.isEmpty() ? juce::String() : " (not at " + wrongLength.joinIntoString (",") + ")"));
                CHECK (releasedAgain.isEmpty(), "20 callbacks later: still one note, same length, nothing sounding or held (the release isn't applied twice)" + (releasedAgain.isEmpty() ? juce::String() : " (not at " + releasedAgain.joinIntoString (",") + ")"));
            }

            // All Notes Off alone in a missed callback, at every position, checked after one callback that runs.
            {
                juce::StringArray failed;
                for (int where = 0; where < n; ++where)
                {
                    Rig r;
                    r.showPage (SliceLabProcessor::kBassPage);
                    r.on (16, 48);
                    r.run (10);
                    r.missedBlocks (n, [where] (int i) { return i == where ? midiOf ({ juce::MidiMessage::allNotesOff (16) }) : juce::MidiBuffer(); });
                    const bool heldThrough = r.p.getBassNote() == 48;
                    r.block();
                    const bool silenced = r.p.getBassNote() < 0;
                    r.run (20);
                    if (! heldThrough || ! silenced || r.p.getBassNote() >= 0) failed.add (juce::String (where + 1));
                }
                CHECK (failed.isEmpty(), runs + ", All Notes Off in a missed callback at every position: the note sounds through the run, the first callback that runs silences it, and it stays silent"
                       + (failed.isEmpty() ? juce::String() : " (not at " + failed.joinIntoString (",") + ")"));
            }

            // A whole short note (on and off) inside the run, and a quick retrigger of a held key.
            {
                Rig r;
                beginBassTake (r);
                r.on (16, 60);
                r.run (10);
                r.missedBlocks (n, [n] (int i)
                {
                    juce::MidiBuffer m;
                    if (i == 0) { m.addEvent (bassOn (64), 0); m.addEvent (bassOff (60), 1); m.addEvent (bassOn (60), 2); }   // a new note, and 60 let go and pressed again
                    if (i == n - 1) m.addEvent (bassOff (64), 3);
                    return m;
                });
                r.run (2);
                CHECK (r.p.getBassNote() < 0,
                       runs + ": releases are kept and note-ons are not, so a key pressed again inside the run is silent though it is still down");
                r.block (midiOf ({ bassOff (60) }));
                r.run (2);
                r.tick();
                const auto notes = bassNotes (r.sq.bassWork);
                CHECK (notes.size() == 1 && noteOf (notes, 60) != nullptr && r.p.getBassNote() < 0 && r.sq.heldNote().note == -1,
                       "one note recorded (the first press), nothing stuck, and the release of a note that never started does nothing");
            }

            // Drums and Tracks: a pad in a missed callback.
            {
                Rig r;
                r.showPage (SliceLabProcessor::kDrumPage);
                r.p.startDrumRecording();
                r.run (200);
                const auto hitsBefore = r.p.getDrumHitCount (DrumSynth::snare);
                r.missedBlocks (n, [&r] (int i) { return i == 0 ? midiOf ({ juce::MidiMessage::noteOn (1, r.p.getRootNote() + DrumSynth::snare, (juce::uint8) 100) }) : juce::MidiBuffer(); });
                r.run (40);
                r.tick();
                CHECK (r.p.getDrumHitCount (DrumSynth::snare) == hitsBefore && r.stepsOn (r.sq.drumWork, seq::LaneKind::drum) == 0,
                       "today: " + runs + ": a drum pad (MIDI) in a missed callback is lost: not heard, not recorded, not replayed");
                // a drum name clicked on screen waits in its own queue instead
                r.missedBlocks (n, [&r] (int i) { if (i == 0) r.p.drumUiHit (DrumSynth::clap); return juce::MidiBuffer(); });
                CHECK (r.p.getDrumHitCount (DrumSynth::clap) == 0, "a drum played from the screen during the run hasn't sounded yet");
                r.run (2);
                r.tick();
                CHECK (r.p.getDrumHitCount (DrumSynth::clap) == 1,
                       "today: it is played by the first callback that runs: screen input is late, MIDI input is lost");
                CHECK (r.stepsOn (r.sq.drumWork, seq::LaneKind::drum, DrumSynth::clap) == 0, "today: (the Drums pass never records a drum clicked on screen: 2.0F)");
            }
            {
                // a bass note from the screen during the run: late, and recorded where the clock stood
                Rig r;
                beginBassTake (r);
                const double beatBefore = r.sq.beatAt (0);
                r.missedBlocks (n, [&r] (int i) { if (i == 0) r.p.bassUiNote (48, 0.8f); return juce::MidiBuffer(); });
                r.run (2);
                r.tick();
                const auto notes = bassNotes (r.sq.bassWork);
                const int step = (int) std::floor ((beatBefore + kBeatsPerBlock) / 0.25);
                CHECK (r.p.getBassNote() == 48 && notes.size() == 1 && notes[0].step == step % r.sq.bassWork.length,
                       "today: " + runs + ": a bass note from the screen is played and recorded by the first callback that runs, at the step the clock had reached");
            }
        }

        // What else a missed callback carries: a pitch-bend back to centre, and All Notes Off.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            auto pitchOf = [&r]
            {
                juce::AudioBuffer<float> heard (1, 40 * kBlock);
                for (int b = 0; b < 40; ++b)
                {
                    r.block();
                    heard.copyFrom (0, b * kBlock, r.p.getStemBlock(), 2 * SliceLabProcessor::stemBass, 0, kBlock);
                }
                return medianFreq (heard, 0, heard.getNumSamples());
            };
            r.on (16, 48);
            r.run (40);
            const double plain = pitchOf();
            r.block (midiOf ({ juce::MidiMessage::pitchWheel (16, 16383) }));
            r.run (10);
            const double bent = pitchOf();
            r.missedBlocks (1, [] (int) { return midiOf ({ juce::MidiMessage::pitchWheel (16, 8192) }); });
            r.run (10);
            const double after = pitchOf();
            CHECK (plain > 20.0 && bent > plain * 1.05, "Bass: the pitch wheel bends a held note up");
            CHECK (std::abs (after - bent) < std::abs (after - plain),
                   "today: a pitch wheel's return to centre in a missed callback is lost: the bass stays bent until the wheel moves again");
            r.block (midiOf ({ juce::MidiMessage::pitchWheel (16, 8192) }));
            r.run (10);
            CHECK (std::abs (pitchOf() - plain) < plain * 0.01, "the next wheel message puts it right");
            r.missedBlocks (2, [] (int i) { return i == 0 ? midiOf ({ juce::MidiMessage::allNotesOff (16) }) : juce::MidiBuffer(); });
            r.block();   // one callback that runs (R1: the first version looked after two)
            CHECK (r.p.getBassNote() < 0, "All Notes Off in a missed callback is kept too: the first callback that runs silences the note");
        }

        // Stop pressed between two runs of missed callbacks, with a release waiting.
        {
            Rig r;
            beginBassTake (r);
            r.on (16, 40);
            r.run (10);
            r.missedBlocks (3, [] (int i) { return i == 0 ? midiOf ({ bassOff (40) }) : juce::MidiBuffer(); });
            r.p.setToolbarPlayback (0, false);   // Stop: the message thread's next job, before any callback runs
            r.missedBlocks (3);
            CHECK (r.sq.getTakeState() == seq::TakeState::idle && ! r.sq.isInternalPlay(), "Stop between two runs of missed callbacks: the take has ended");
            r.run (2);
            CHECK (! r.sq.isRunning() && r.p.getBassNote() < 0, "the first callback that runs stops playback and lets the note go: a release waiting across Stop isn't lost");
            r.tick();
            const auto notes = bassNotes (r.sq.bassWork);
            CHECK (notes.size() == 1 && noteOf (notes, 40) != nullptr, "the note played before Stop is kept, once");
            CHECK (notes.size() == 1 && near (notes[0].hold, 0.0) && notes[0].ties == 1,
                   "today: its release arrived after Stop, so it has the default one-step length, not the 11 callbacks it was held");
            // nothing from the run is played after Stop
            r.resetHeard();
            r.run (40);
            CHECK (r.bassPeak < 1.0e-3f, "and nothing from the missed callbacks plays after Stop");
        }
        // The same without any missed callback: Stop with a key down.
        {
            Rig r;
            beginBassTake (r);
            r.on (16, 40);
            r.run (40);
            r.p.setToolbarPlayback (0, false);
            r.run (2);
            r.off (16, 40);
            r.tick();
            const auto notes = bassNotes (r.sq.bassWork);
            CHECK (notes.size() == 1 && near (notes[0].hold, 0.0) && notes[0].ties == 1,
                   "today: Stop with a key down records the note one step long, whatever it was held for (a save at that moment would have kept its length)");
        }

        // The destination changes during a run: another page, another pattern, another project.
        {
            // another page: the take ends with its page, and the waiting release still lands
            Rig r;
            beginBassTake (r);
            r.on (16, 40);
            r.run (10);
            r.missedBlocks (2, [] (int i) { return i == 0 ? midiOf ({ bassOff (40) }) : juce::MidiBuffer(); });
            r.showPage (SliceLabProcessor::kDrumPage);
            r.missedBlocks (2);
            r.run (2);
            r.tick();
            CHECK (r.sq.getTakeState() == seq::TakeState::idle && r.p.getBassNote() < 0,
                   "another page during a run of missed callbacks: the Bass take ends with its page (today) and the note is let go");
            CHECK (bassNotes (r.sq.bassWork).size() == 1 && r.stepsOn (r.sq.drumWork, seq::LaneKind::drum) == 0,
                   "the note stays in the bass pattern, and nothing lands in the Drums pattern");
        }
        {
            // another pattern loaded mid-take, with a note played before it and not yet taken in
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            r.p.editSequencer ([] (seq::Sequencer& s)
            {
                seq::Lane lane;
                lane.kind = seq::LaneKind::bass;
                lane.steps[0].on = true;
                lane.steps[0].note = 36;
                s.patterns[5].lanes.push_back (lane);   // another bass pattern, in slot 6
            });
            juce::String error;
            r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 });
            r.run (200);
            r.on (16, 40);
            r.tick();
            const int takeSlot = r.sq.bassWorkFrom.load();
            r.run (20);
            r.on (16, 43);                // played into the take's pattern...
            r.p.loadBassWork (5);         // ...but another pattern is opened before the timer takes it in
            r.run (20);
            r.on (16, 45);                // and one after the change
            r.tick();
            CHECK (r.sq.getTakeState() == seq::TakeState::recording, "Bass: opening another pattern mid-take leaves the take recording (today)");
            const auto take = bassNotes (r.sq.patterns[(size_t) takeSlot]), other = bassNotes (r.sq.patterns[5]);
            CHECK (take.size() == 1 && noteOf (take, 40) != nullptr, "the take's own pattern keeps the note taken in before the change");
            CHECK (noteOf (other, 43) != nullptr && noteOf (other, 45) != nullptr && other.size() == 3,
                   "today: the note played before the change but taken in after it, and every later one, land in the pattern opened: the destination moved mid-take (J13)");
        }
        {
            // another project: the waiting release must not let go a note played in the new one.
            // Limit (2.1 review, R2): the new note-on is handled after the waiting releases in the
            // same callback, so an old release applied first and the note started again just after
            // would look the same from here. Removing the reset of the waiting releases on a project
            // change (inputGeneration in processBlock) does not fail this check; telling the two
            // apart needs a count of releases applied, which is 2.2b's counters (a seam, deferred).
            Rig other;
            const auto empty = other.save();
            Rig r;
            beginBassTake (r);
            r.on (16, 40);
            r.tick();
            r.run (10);
            r.missedBlocks (2, [] (int i) { return i == 0 ? midiOf ({ bassOff (40) }) : juce::MidiBuffer(); });
            r.p.setStateInformation (empty.getData(), (int) empty.getSize());
            r.showPage (SliceLabProcessor::kBassPage);
            r.missedBlocks (2);
            r.on (16, 40);   // the same key, played in the new project, in the first callback that runs
            CHECK (r.p.getBassNote() == 40, "a project loaded during a run of missed callbacks: the old project's waiting release doesn't cut a note played in the new one");
            r.run (20);
            CHECK (r.p.getBassNote() == 40, "and it keeps sounding until its own release");
            r.off (16, 40);
            r.run (2);
            r.tick();
            CHECK (r.p.getBassNote() < 0 && bassNotes (r.sq.bassWork).empty() && r.sq.getTakeState() == seq::TakeState::idle,
                   "the new project has no note and no take from the old one");
        }
    }

    //==============================================================================
    // 2.2b: what each callback publishes about itself (Source/TransportState.h), on the real
    // processor. Observation only: every older check in this file still passes unchanged, and
    // Rig::checkSnapshot looks at the snapshot after every callback of every test here.
    juce::MidiBuffer notesAt (std::initializer_list<std::pair<juce::MidiMessage, int>> messages)
    {
        juce::MidiBuffer m;
        for (const auto& [message, at] : messages) m.addEvent (message, at);
        return m;
    }

    void audioStateAndCounters()
    {
        std::cout << "\nTransport: the audio thread's published state and counters (2.2b)\n";
        using slicelab::AudioState;
        // Before any callback, and with the audio stalled.
        {
            Rig r;
            auto s = r.p.transportSnapshot();
            const auto& c = s.audio.counters;
            CHECK (! s.published && ! s.fresh && s.audio.callback() == 0 && s.audio.sequencerAsOf == 0 && ! s.audio.ran
                   && c.ran == 0 && c.dataLockMisses == 0 && c.lostNoteOns == 0 && c.queueDrops == 0 && c.longestMissRun == 0
                   && s.audio.sequencer.takeState == 0 && ! s.audio.sequencer.running && s.audio.captureState == 0,
                   "snapshot: before any callback it is the initial state: not published, not new, every count 0, stopped, idle");
            for (int i = 0; i < 30; ++i) r.tick();
            s = r.p.transportSnapshot();
            CHECK (! s.published && s.ticksUnchanged == 30 && s.audioSeemsStopped(), "snapshot: with no audio yet, the timer's ticks are counted (30), and it says the audio seems stopped");
            r.block();
            r.tick();
            s = r.p.transportSnapshot();
            CHECK (s.published && s.audio.callback() == 1 && s.audio.ran && s.ticksUnchanged == 0 && ! s.audioSeemsStopped(),
                   "snapshot: the first callback publishes callback 1, and the tick after it starts the count again");
            bool same = true;
            for (int i = 0; i < 1000; ++i)
            {
                const auto again = r.p.transportSnapshot();
                same = same && ! again.fresh && again.audio.callback() == 1 && again.audio.ran && again.audio.sequencerAsOf == 1;
            }
            CHECK (same, "snapshot: 1,000 reads with no callback between: the same state every time, never called new (a stalled audio thread)");
            for (int i = 0; i < 24; ++i) r.tick();
            const bool notYet = ! r.p.transportSnapshot().audioSeemsStopped();
            r.tick();
            s = r.p.transportSnapshot();
            CHECK (notYet && s.audioSeemsStopped() && s.ticksUnchanged == 25 && s.audio.callback() == 1,
                   "snapshot: after 25 ticks (half a second) with no callback it says the audio seems stopped: a hint for the screen, with the last state still there");
            r.block();   // (the Rig looks at the snapshot after every callback: r.seen)
            const bool freshAgain = r.seen.fresh && r.seen.audio.callback() == 2 && ! r.p.transportSnapshot().fresh;
            r.tick();
            CHECK (freshAgain && ! r.p.transportSnapshot().audioSeemsStopped(), "snapshot: callbacks resume: the next state is new, and the hint goes at the next tick");
        }
        // Ordinary callbacks of different lengths, playing.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.kickOnStepOne();
            r.sq.setInternalPlay (true);   // the toolbar's Play on the Drums page
            const int sizes[] = { 512, 64, 256, 128, 384, 1, 512, 480 };
            bool lengths = true, beats = true, numbered = true;
            double expected = 0.0;
            uint64_t samples = 0;
            for (int i = 0; i < 400; ++i)
            {
                const int size = sizes[i % 8];
                r.block ({}, size);
                const auto& a = r.seen.audio;
                lengths = lengths && a.blockSamples == size && a.ran;
                numbered = numbered && a.callback() == (uint64_t) i + 1 && a.sequencerAsOf == a.callback() && a.counters.ran == a.callback();
                beats = beats && a.sequencer.running && near (a.sequencer.blockStartBeat, expected, 1.0e-6) && near (a.sequencer.bpm, 120.0);
                expected += size / kRate * 2.0;
                samples += (uint64_t) size;
            }
            CHECK (lengths && numbered, "ordinary callbacks of 1 to 512 samples: each publishes its own number and length, and that it ran");
            CHECK (beats, "and where it started: the beats published add up to the samples played (" + juce::String ((juce::int64) samples) + " samples, 120 BPM)");
            const auto& c = r.seen.audio.counters;
            CHECK (c.dataLockMisses == 0 && c.missedSamples == 0 && c.lostNoteOns == 0 && c.longestMissRun == 0 && c.queueDrops == 0
                   && c.captureLockMisses == 0 && c.deferredReleasesKept == 0,
                   "with nothing going wrong, every count of something going wrong stays 0");
        }
        // Forced runs of 1, 2 and 50 missed callbacks, of different lengths, with MIDI in them.
        for (const int n : { 1, 2, 50 })
        {
            Rig r;
            beginBassTake (r);
            r.on (16, 40);
            r.run (10);
            const auto before = r.seen;
            bool frozen = true, counted = true;
            const int missed = r.missedBlocks (n, [&] (int i)
            {
                // (the look after the callback before this one is in r.seen by now)
                if (i > 0)
                {
                    const auto& a = r.seen.audio;
                    frozen = frozen && ! a.ran && a.sequencerAsOf == before.audio.callback() && a.sequencerAge() == (uint64_t) i
                             && sameSequencer (a.sequencer, before.audio.sequencer);
                    counted = counted && a.counters.missRun == (uint32_t) i && a.counters.missRunSamples == (uint64_t) i * kBlock;
                }
                juce::MidiBuffer m;
                if (i == 0) m = notesAt ({ { bassOn (45), 0 }, { bassOn (47), 3 }, { juce::MidiMessage::noteOn (16, 40, (juce::uint8) 0), 5 },
                                           { juce::MidiMessage::pitchWheel (16, 9000), 6 } });
                if (i == n - 1) m.addEvent (bassOn (50), 0);
                return m;
            });
            // (missedBlocks runs every callback at kBlock; the mixed lengths are the next case)
            const uint64_t missedSamples = (uint64_t) n * kBlock;
            const auto after = r.seen;
            const auto& c = after.audio.counters;
            const auto& b = before.audio.counters;
            const juce::String runs (juce::String (n) + (n == 1 ? " missed callback" : " missed callbacks in a row"));
            CHECK (missed == n && ! after.audio.ran && c.dataLockMisses == b.dataLockMisses + (uint64_t) n && c.missRun == (uint32_t) n && c.longestMissRun == (uint32_t) n
                   && c.missedSamples == b.missedSamples + missedSamples && c.missRunSamples == missedSamples && c.ran == b.ran,
                   runs + ": each is published as missed, and counted: misses, the run, its samples (" + juce::String ((juce::int64) missedSamples) + ")");
            CHECK (frozen && counted && after.audio.sequencerAge() == (uint64_t) n && after.audio.sequencer.takeState == (int) seq::TakeState::recording,
                   "all through the run the sequencer part is the last callback that ran, field for field, with its age going up by one a callback");
            CHECK (c.lostNoteOns == b.lostNoteOns + 3,
                   "the 3 note-ons in the run are counted as lost (a note-on with velocity 0 is a release, and a pitch wheel is not a note-on)");
            CHECK (c.deferredReleasesKept == b.deferredReleasesKept + 1 && c.deferredReleasesWaiting == 1 && c.deferredReleasesApplied == b.deferredReleasesApplied,
                   "the release in the run is kept, waiting, not yet applied");
            CHECK (c.queueDrops == 0 && r.p.getDroppedRecordedInput() == 0, "and none of it is a queue drop: a full queue and a missed lock are counted apart");
            r.block();
            const auto resumed = r.seen;
            const auto& d = resumed.audio.counters;
            CHECK (resumed.audio.ran && d.missRun == 0 && d.missRunSamples == 0 && d.longestMissRun == (uint32_t) n && resumed.audio.sequencerAge() == 0
                   && resumed.audio.sequencer.missedBefore == (uint32_t) n && resumed.audio.sequencer.missedSamplesBefore == missedSamples,
                   "the callback that runs next says so: the run is over, the longest run is remembered, and it names the gap before it (" + juce::String (n) + " callbacks, its samples)");
            CHECK (d.deferredReleasesApplied == b.deferredReleasesApplied + 1 && d.deferredReleasesWaiting == 0 && r.p.getBassNote() < 0,
                   "and it applied the waiting release, once: counted, and heard (the note stopped)");
            CHECK (near (resumed.audio.sequencer.blockStartBeat, before.audio.sequencer.blockStartBeat + kBeatsPerBlock, 1.0e-9),
                   "today: its starting beat is one callback after the last that ran: SliceLab's own clock did not count the run (the published beat shows it)");
            r.run (20);
            CHECK (r.seen.audio.counters.deferredReleasesApplied == d.deferredReleasesApplied && r.seen.audio.counters.lostNoteOns == d.lostNoteOns
                   && r.seen.audio.counters.longestMissRun == (uint32_t) n, "20 callbacks later nothing more was applied or lost");
        }
        // Missed callbacks of mixed lengths (the lock held from the message thread around each).
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.sq.setInternalPlay (true);
            r.run (5);
            const int sizes[] = { 128, 512, 64, 256, 1, 480 };
            uint64_t total = 0;
            int didMiss = 0;
            r.p.editSequencer ([&] (seq::Sequencer&)
            {
                for (const int size : sizes) { if (! r.block ({}, size)) ++didMiss; total += (uint64_t) size; }
            }, false);
            const auto& c = r.seen.audio.counters;
            CHECK (didMiss == 6 && c.missedSamples == total && c.missRunSamples == total && c.missRun == 6 && r.seen.audio.blockSamples == 480,
                   "missed callbacks of 128, 512, 64, 256, 1 and 480 samples: the missed samples are their own lengths added up (" + juce::String ((juce::int64) total)
                   + "), not a count of callbacks times a block (the review's R6 needs exactly this)");
            r.block ({}, 256);
            r.missedBlocks (2);
            r.block();
            CHECK (r.seen.audio.counters.longestMissRun == 6 && r.seen.audio.counters.dataLockMisses == 8 && r.seen.audio.sequencer.missedBefore == 2
                   && r.seen.audio.sequencer.missedSamplesBefore == 2 * (uint64_t) kBlock && r.seen.audio.counters.missedSamples == total + 2 * (uint64_t) kBlock,
                   "a shorter run later: the longest run stays 6, the total goes on, and the callback after it names its own gap (2)");
        }
        // The lifetime of the counts: a new project, prepareToPlay, Undo and a save change none of them,
        // and none of them is in a saved project.
        {
            Rig r;
            beginBassTake (r);
            r.on (16, 40);
            r.tick();
            r.missedBlocks (3, [] (int i) { return i == 0 ? midiOf ({ bassOn (45) }) : juce::MidiBuffer(); });
            r.block();
            const auto before = r.seen.audio.counters;
            const auto saved = r.save();
            const auto savedOff = r.saveOffThread();
            r.p.undo();
            r.p.prepareToPlay (kRate, kBlock);
            r.p.setStemTap (true, kBlock);
            Rig other;
            const auto empty = other.save();
            r.p.setStateInformation (empty.getData(), (int) empty.getSize());
            r.block();
            const auto& c = r.seen.audio.counters;
            CHECK (before.dataLockMisses == 3 && before.lostNoteOns == 1 && c.dataLockMisses == 3 && c.lostNoteOns == 1 && c.longestMissRun == 3
                   && c.callbacks == before.callbacks + 1 && c.missedSamples == before.missedSamples,
                   "the counts last as long as the processor: saves (on and off the message thread), Undo, prepareToPlay and a new project reset none of them");
            CHECK (r.seen.audio.sequencer.projectGeneration != 0 && r.seen.audio.sequencer.takeState == (int) seq::TakeState::idle,
                   "the new project is seen as one (its generation moved on), with no take");
            Rig reopened;
            reopened.p.setStateInformation (saved.getData(), (int) saved.getSize());
            const auto fresh = reopened.p.transportSnapshot();
            CHECK (! fresh.published && fresh.audio.counters.dataLockMisses == 0 && fresh.audio.counters.lostNoteOns == 0,
                   "a project saved after misses and opened in another processor brings no counts with it: the snapshot is not part of a project");
            juce::ignoreUnused (savedOff);
        }
        // R2 (the 2.1 review): releases applied are counted, so a stale one is seen even when a
        // note-on straight after it hides it from the ear. First inside one project (it must be
        // applied), then across a project change (it must not be).
        {
            Rig r;
            beginBassTake (r);
            r.on (16, 40);
            r.run (10);
            r.missedBlocks (2, [] (int i) { return i == 0 ? midiOf ({ bassOff (40) }) : juce::MidiBuffer(); });
            const auto kept = r.seen.audio.counters;
            r.on (16, 40);   // the same key again, in the first callback that runs
            const auto& c = r.seen.audio.counters;
            CHECK (kept.deferredReleasesKept == 1 && kept.deferredReleasesWaiting == 1 && c.deferredReleasesApplied == 1 && c.deferredReleasesDiscarded == 0
                   && c.deferredReleasesWaiting == 0 && r.p.getBassNote() == 40,
                   "R2, inside one project: a release kept from a missed callback is applied by the first callback that runs (1 applied, 0 discarded), though the same key played in that callback hides it from the ear");
        }
        for (const bool panic : { false, true })
        {
            Rig other;
            const auto empty = other.save();
            Rig r;
            beginBassTake (r);
            r.on (16, 40);
            r.tick();
            r.run (10);
            r.missedBlocks (2, [panic] (int i) { return i != 0 ? juce::MidiBuffer() : midiOf ({ panic ? juce::MidiMessage::allNotesOff (16) : bassOff (40) }); });
            const auto kept = r.seen.audio.counters;
            r.p.setStateInformation (empty.getData(), (int) empty.getSize());
            r.showPage (SliceLabProcessor::kBassPage);
            r.missedBlocks (2);
            r.on (16, 40);   // the same key, played in the new project, in the first callback that runs
            const auto& c = r.seen.audio.counters;
            const juce::String what (panic ? "All Notes Off" : "release");
            if (panic)
                CHECK (kept.deferredPanicsKept == 1 && c.deferredPanicsApplied == 0 && c.deferredPanicsDiscarded == 1 && r.p.getBassNote() == 40,
                       "R2, a project loaded while an All Notes Off waits: it is never applied to the new project (0 applied, 1 discarded), and the note played there sounds");
            else
                CHECK (kept.deferredReleasesKept == 1 && kept.deferredReleasesWaiting == 1 && c.deferredReleasesApplied == 0 && c.deferredReleasesDiscarded == 1
                       && c.deferredReleasesWaiting == 0 && r.p.getBassNote() == 40,
                       "R2, a project loaded while a release waits: no stale release is applied to the new project (0 applied, 1 discarded), and the note played there sounds. "
                       "(Without the reset on a project change this is 1 applied: the check the first version could not make.)");
            r.run (20);
            CHECK (r.seen.audio.counters.deferredReleasesApplied == 0 && r.seen.audio.counters.deferredPanicsApplied == 0 && r.p.getBassNote() == 40,
                   "R2 (" + what + "): and 20 callbacks later still none has been applied; the note sounds until its own release");
        }
        // The sampler: the audio input is captured in missed callbacks too; resampling is not.
        {
            Rig r;
            r.useSidechain();
            r.input = [] (int64_t sample) { return (float) ((sample % 30000) + 1) / 40000.0f; };
            r.p.sampler.source = SliceLabProcessor::RecSource::sidechain;
            r.p.sampler.maxSeconds = 5;
            r.run (4);
            r.p.startRecording();
            r.run (10);
            const int before = r.seen.audio.captureLength;
            bool advanced = true;
            int last = before;
            r.missedBlocks (3, [&] (int i)
            {
                if (i > 0) { advanced = advanced && ! r.seen.audio.ran && r.seen.audio.captureTried && r.seen.audio.captureLength == last + kBlock; last = r.seen.audio.captureLength; }
                return juce::MidiBuffer();
            });
            const auto& a = r.seen.audio;
            CHECK (before == 10 * kBlock && advanced && ! a.ran && a.captureLength == 13 * kBlock && a.captureState == (int) SliceLabProcessor::RecState::recording
                   && a.sequencerAge() == 3 && a.counters.captureLockMisses == 0,
                   "sampling the audio input through 3 missed callbacks: each missed callback publishes the capture as it is now (its length goes up every time) beside a sequencer part 1, 2, 3 callbacks old");
            r.p.stopRecording();
            r.missedBlocks (1);
            CHECK (r.seen.audio.captureState == (int) SliceLabProcessor::RecState::done && ! r.seen.audio.ran,
                   "and its end: Stop for the sampler is obeyed, and published, by a callback that missed the data lock");
        }
        {
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            r.p.sampler.source = SliceLabProcessor::RecSource::resample;
            r.p.sampler.maxSeconds = 5;
            r.on (16, 40);
            r.run (20);
            r.p.startRecording();
            r.run (10);
            const int before = r.seen.audio.captureLength;
            r.missedBlocks (3);
            const auto during = r.seen.audio;
            r.run (10);
            CHECK (before == 10 * kBlock && during.captureLength == before && ! during.captureTried && r.seen.audio.captureLength == 20 * kBlock
                   && r.seen.audio.captureTried && r.seen.audio.counters.missedSamples == 3 * (uint64_t) kBlock,
                   "today: resampling through 3 missed callbacks: they offer the sampler nothing (the capture's length stands still), and the 1,536 samples missing are the missed samples counted");
        }
        // A pattern take and sampling side by side, both in one snapshot.
        {
            Rig r;
            r.useSidechain();
            r.input = [] (int64_t) { return 0.25f; };
            r.p.sampler.source = SliceLabProcessor::RecSource::sidechain;
            r.p.sampler.maxSeconds = 5;
            beginBassTake (r);
            const auto takeOnly = r.seen.audio;
            r.p.startRecording();
            r.run (5);
            const auto both = r.seen.audio;
            r.p.stopRecording();
            r.run (2);
            const auto takeAfter = r.seen.audio;
            r.p.setToolbarPlayback (0, false);
            r.run (2);
            const auto& stopped = r.seen.audio;
            CHECK (takeOnly.sequencer.takeState == (int) seq::TakeState::recording && takeOnly.captureState == 0
                   && both.sequencer.takeState == (int) seq::TakeState::recording && both.captureState == (int) SliceLabProcessor::RecState::recording
                   && takeAfter.sequencer.takeState == (int) seq::TakeState::recording && takeAfter.captureState == (int) SliceLabProcessor::RecState::done
                   && both.sequencer.takePattern == takeOnly.sequencer.takePattern && takeAfter.sequencer.takePattern == takeOnly.sequencer.takePattern,
                   "2C: sampling starts and ends during a Bass take without touching it: one snapshot shows both, and the take's destination is the same before, during and after");
            CHECK (stopped.sequencer.takeState == (int) seq::TakeState::idle && ! stopped.sequencer.running && stopped.captureState == (int) SliceLabProcessor::RecState::done,
                   "2C: and Stop for the pattern take leaves the sampled take waiting as it was: the two are independent");
        }
        // What it costs (a measurement, not a check): the state's size, and one publication and read
        // with nobody else on the mailbox, on this machine.
        {
            slicelab::LatestValue<AudioState> box;
            AudioState state, out;
            const int rounds = 2000000;
            const auto start = std::chrono::steady_clock::now();
            uint64_t sum = 0;
            for (int i = 0; i < rounds; ++i)
            {
                state.counters.callbacks = (uint64_t) i + 1;
                box.publish (state);
                box.read (out);
                sum += out.counters.callbacks;
            }
            const double ns = std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - start).count() / rounds;
            CHECK (sum == (uint64_t) rounds * ((uint64_t) rounds + 1) / 2 && sizeof (AudioState) <= 256,
                   "the state is " + juce::String ((int) sizeof (AudioState)) + " bytes (the limit written in the header is 256), a plain memory copy");
            note ("AudioState: " + juce::String ((int) sizeof (AudioState)) + " bytes; one publication and one read, uncontended, same thread: about "
                  + juce::String (ns, 1) + " ns a pair on this machine (no bound for two cores contending, and none for the Pi)");
        }
    }

    /** The checks every callback of every Rig made (Rig::checkSnapshot), added up. Last in the area. */
    void snapshotsThroughout()
    {
        std::cout << "\nTransport: the snapshot after every callback of the tests above (2.2b)\n";
        const auto& w = snapshotWatch;
        CHECK (w.faults.empty() && w.looked > 20000 && w.missedSeen > 1000 && w.takeCallbacks > 1000,
               "every callback made by these tests on their own thread (" + juce::String (w.looked) + ": " + juce::String (w.ranSeen) + " ran, "
               + juce::String (w.missedSeen) + " missed the data lock) published a coherent state: numbered in order, 'ran' agreeing with the host's own count, "
               "counts adding up, a missed callback leaving the sequencer part untouched, a callback that ran matching the sequencer"
               + (w.faults.empty() ? juce::String() : " (FAULTS: " + w.listed() + ")"));
        CHECK (w.faults.count ("2C: counting in or recording with the transport stopped") == 0
               && w.faults.count ("2C: a take's destination changed during the take") == 0 && w.takeCallbacks > 0,
               "2C, as far as it holds today, over " + juce::String (w.takeCallbacks) + " callbacks inside a take: none counted in or recorded with the transport stopped, and no take's destination moved");
    }

    //==============================================================================
    // Sampling and the two try-locks. The audio input is captured before the data lock is tried,
    // so only its own lock (the capture lock) can leave a gap in it; resampling SliceLab's own
    // output happens after the data lock, so a missed callback is missing from the take.
    void samplingAndTheLocks()
    {
        std::cout << "\nTransport: sampling when a callback misses a lock (J45)\n";
        // the input: a ramp that says which sample it is, so a gap in the take is seen exactly
        auto ramp = [] (int64_t sample) { return (float) ((sample % 30000) + 1) / 40000.0f; };
        {
            Rig r;
            CHECK (r.useSidechain(), "a plug-in with a stereo sidechain");
            r.input = ramp;
            r.p.sampler.source = SliceLabProcessor::RecSource::sidechain;
            r.p.sampler.maxSeconds = 5;
            r.run (4);
            r.p.startRecording();
            const int64_t from = r.samples;
            r.run (10);
            r.missedBlocks (3);
            r.run (10);
            CHECK (r.p.getRecState() == SliceLabProcessor::RecState::recording && r.p.getRecLength() == 23 * kBlock,
                   "the audio input: 3 callbacks that miss the data lock are still captured (23 of 23)");
            bool exact = true;
            for (int i = 0; exact && i < r.p.getRecLength(); ++i) exact = juce::exactlyEqual (r.p.getRecBuffer().getSample (0, i), ramp (from + i));
            CHECK (exact, "and the take is the input, sample for sample, with no gap");
            r.p.stopRecording();
            r.run (2);
            CHECK (r.p.getRecState() == SliceLabProcessor::RecState::done, "Stop ends it, waiting for Keep or Discard");
        }
        {
            // resampling: what SliceLab plays (a held bass note) is the source
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            r.p.sampler.source = SliceLabProcessor::RecSource::resample;
            r.p.sampler.maxSeconds = 5;
            r.on (16, 40);
            r.run (20);
            r.p.startRecording();
            r.run (10);
            r.missedBlocks (3);
            r.run (10);
            CHECK (r.p.getRecState() == SliceLabProcessor::RecState::recording && r.p.getRecLength() == 20 * kBlock,
                   "today: resampling: 3 callbacks that miss the data lock are missing from the take (20 of 23): it is 1,536 samples short, with a splice where they were");
        }
        for (const bool sliceMethod : { true, false })
        {
            // a Tracks take and sampling at the same time: where the pads go
            Rig r;
            r.useSidechain();
            r.input = ramp;
            r.addTrack();
            r.showPage (1);
            juce::String error;
            r.p.recordNewPattern (error, { seq::LaneKind::trackPad, r.p.getTrack (0).uid });
            r.run (200);
            r.on (1, r.p.getRootNote());
            r.run (20);
            r.tick();
            int hits = 0;
            for (const auto& lane : r.sq.trackWork.lanes) hits += (int) lane.hits.size();
            CHECK (r.sq.getTakeState() == seq::TakeState::recording && hits == 1 && r.trackPeak > 0.0f, "a Tracks take records a pad, and it is heard");
            r.p.sampler.sliceMethod = sliceMethod;
            r.p.startRecording();
            r.run (40);   // (the first pad rings out)
            r.resetHeard();
            r.on (1, r.p.getRootNote() + 1);
            r.run (20);
            r.tick();
            hits = 0;
            for (const auto& lane : r.sq.trackWork.lanes) hits += (int) lane.hits.size();
            const bool both = r.sq.getTakeState() == seq::TakeState::recording && r.p.getRecState() == SliceLabProcessor::RecState::recording;
            if (sliceMethod)
                CHECK (both && hits == 1 && r.trackPeak < 1.0e-4f && r.p.getDroppedRecordedInput() == 0,
                       "today: sampling started during a Tracks take (the Sampler's Slice method on, as it is at first): Rec stays lit, but a pad now drops a slice mark: it isn't heard and isn't recorded");
            else
                CHECK (both && hits == 2 && r.trackPeak > 0.0f, "with the Slice method off, the take and the sampling run side by side: the pad is heard and recorded");
        }
        {
            // the capture lock: the message thread asking about the take (as Stop and every project
            // change do) while callbacks run. A callback that misses it leaves its block out.
            Rig r;
            r.useSidechain();
            r.input = ramp;
            r.p.sampler.maxSeconds = 60;
            r.run (4);
            r.p.startRecording();
            r.block();
            const int64_t from = r.samples - kBlock;
            std::atomic<bool> go { true };
            std::atomic<int> asks { 0 };
            std::thread asker ([&]
            {
                while (go.load())
                {
                    r.p.disarmIfNotStarted();   // takes the capture lock; changes nothing while a take records
                    asks.fetch_add (1);
                }
            });
            const int total = 4000;
            int captureMisses = 0, longest = 0, streak = 0;
            for (int i = 0; i < total; ++i)
            {
                const int before = r.p.getRecLength();
                r.block();
                const bool captured = r.p.getRecLength() == before + kBlock;
                streak = captured ? 0 : streak + 1;
                captureMisses += captured ? 0 : 1;
                longest = juce::jmax (longest, streak);
            }
            go = false;
            asker.join();
            const int length = r.p.getRecLength();
            CHECK (r.p.getRecState() == SliceLabProcessor::RecState::recording && length == (1 + total - captureMisses) * kBlock,
                   "the capture lock: the take holds exactly the callbacks that got the lock");
            // every sample in the take is a sample of the input, in order: whole blocks are left out, nothing else
            bool inOrder = true;
            int64_t at = from;
            const auto& take = r.p.getRecBuffer();
            for (int i = 0; inOrder && i < length; i += kBlock)
            {
                while (at < r.samples && ! juce::exactlyEqual (take.getSample (0, i), ramp (at))) at += kBlock;
                for (int k = 0; inOrder && k < kBlock; ++k) inOrder = at < r.samples && juce::exactlyEqual (take.getSample (0, i + k), ramp (at + k));
                at += kBlock;
            }
            CHECK (inOrder, "today: a callback that misses the capture lock is cut out of the take whole (a splice), and nothing else is disturbed");
            CHECK (r.missed == 0, "and the data lock was never missed by it: the two locks are apart");
            CHECK (r.seen.audio.counters.captureLockMissesActive == (uint64_t) captureMisses && r.seen.audio.counters.captureLockMisses == (uint64_t) captureMisses
                   && r.seen.audio.counters.dataLockMisses == 0,
                   "the processor's own count of capture-lock misses (2.2b) is exactly the number of callbacks the take left out (" + juce::String (captureMisses) + "), with no data-lock miss");
            note ("capture lock, the message thread asking " + juce::String (asks.load()) + " times during " + juce::String (total)
                  + " callbacks (run flat out, a worst case): " + juce::String (captureMisses) + " missed, the longest run " + juce::String (longest));
        }
    }

    //==============================================================================
    // Live (the fake host) starting and stopping around SliceLab's own playback and recording:
    // which clock each callback runs on today, and what a take does when the clock changes (J23, J43).
    juce::String clockOf (const Rig& r)
    {
        return ! r.sq.isRunning() ? "stopped" : r.sq.isHostDriven() ? "Live's" : "SliceLab's own";
    }
    /** The step of the 4-bar pattern a beat falls on. */
    int stepAt (double beat, int length = 64) { return (int) (((int64_t) std::floor (beat / 0.25) % length + length) % length); }

    void hostStartAndStop()
    {
        std::cout << "\nTransport: Live starting and stopping (J23, J43)\n";
        // SliceLab playing by itself when Live starts, and when Live stops again.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.kickOnStepOne();
            r.sq.setInternalPlay (true);
            r.run (30);
            const double own = r.sq.beatAt (0) + kBeatsPerBlock;
            CHECK (clockOf (r) == "SliceLab's own" && near (own, 30 * kBeatsPerBlock, 1.0e-9), "Live stopped: Play runs on SliceLab's own clock");
            r.host.ppq = 100.0;
            r.host.playing = true;
            r.block();
            CHECK (clockOf (r) == "Live's" && near (r.sq.beatAt (0), 100.0),
                   "today: Live starts during SliceLab's own playback: the very next callback is at Live's position (0.64 to 100)");
            r.run (50);
            r.host.playing = false;
            r.block();
            CHECK (clockOf (r) == "SliceLab's own" && near (r.sq.beatAt (0), own, 1.0e-9),
                   "today: Live stops: SliceLab carries on by itself, from where its own clock was when Live started");
        }
        // The same when SliceLab was only following (its own Play never pressed): it stops with Live.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.kickOnStepOne();
            r.host.ppq = 16.0;
            r.host.playing = true;
            r.run (20);
            CHECK (clockOf (r) == "Live's" && r.drumsPeak > 0.0f && ! r.sq.isInternalPlay(), "Live playing: SliceLab follows it without its own Play");
            r.host.playing = false;
            r.run (2);
            CHECK (clockOf (r) == "stopped", "Live stops: SliceLab stops with it");
        }

        // Live starts while a take is armed (Rec pressed, no callback yet).
        {
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            r.run (4);
            juce::String error;
            r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 });
            r.host.ppq = 100.5;   // Live starts in the middle of its bar 26
            r.host.playing = true;
            r.resetHeard();
            r.block();
            CHECK (clockOf (r) == "Live's" && r.sq.getTakeState() == seq::TakeState::countIn && near (r.sq.takeOrigin(), 104.5),
                   "today: Live starts while a take is armed: the count-in runs on Live's clock from where Live is, so recording starts at beat 104.5, not on one of Live's bar lines");
            r.run ((int) std::ceil (4.0 / kBeatsPerBlock));
            CHECK (r.sq.getTakeState() == seq::TakeState::recording && r.clicks >= 4, "it counts in 4 clicks and records");
            const double at = r.host.ppq;
            r.on (16, 40);
            r.tick();
            const auto notes = bassNotes (r.sq.bassWork);
            CHECK (notes.size() == 1 && notes[0].step == stepAt (at - 104.5), "a note goes in counted from 104.5");
            // Live stops: SliceLab's own Play is still on (Rec from a stop turned it on) and was never started
            r.host.playing = false;
            r.block();
            CHECK (clockOf (r) == "SliceLab's own" && near (r.sq.beatAt (0), 0.0) && r.sq.getTakeState() == seq::TakeState::recording,
                   "today: Live stops: SliceLab starts its own clock from 0 with the take still showing as recording");
            r.run (40);
            r.on (16, 45);
            r.run (5);
            r.off (16, 45);
            r.tick();
            CHECK (bassNotes (r.sq.bassWork).size() == 1 && r.sq.getTakeState() == seq::TakeState::recording && r.p.getDroppedRecordedInput() == 0,
                   "today: and that take records nothing more: its start (beat 104.5) is 52 seconds away on SliceLab's clock, so notes are refused while Rec stays lit");
        }

        // Live starts during the count-in.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            juce::String error;
            r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 });
            r.run (90);
            CHECK (r.sq.getTakeState() == seq::TakeState::countIn && r.sq.countInBeatsLeft() == 3, "a Bass take counting in on SliceLab's clock, 3 beats left");
            r.host.ppq = 100.0;
            r.host.playing = true;
            r.block();
            CHECK (clockOf (r) == "Live's" && r.sq.getTakeState() == seq::TakeState::recording && near (r.sq.takeOrigin(), 0.0),
                   "today: Live starts during the count-in: the count-in is cut short and the take records at once, at Live's position");
            const double at = r.host.ppq;
            r.on (16, 40);
            r.tick();
            const auto notes = bassNotes (r.sq.bassWork);
            CHECK (notes.size() == 1 && notes[0].step == stepAt (at), "today: its notes go in at Live's position in the pattern (beat 100 of a 4-bar pattern: bar 2)");
        }

        // Live starts during a take, and stops again.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            juce::String error;
            r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 });
            r.run (200);
            const double own = r.sq.beatAt (0) + kBeatsPerBlock;
            r.on (16, 40);
            r.tick();
            const auto mark = r.p.getEditMark();
            CHECK (bassNotes (r.sq.bassWork).size() == 1 && bassNotes (r.sq.bassWork)[0].step == stepAt (own), "a Bass take recording on SliceLab's clock");
            r.run (20);
            r.host.ppq = 100.0;
            r.host.playing = true;
            r.block();
            CHECK (clockOf (r) == "Live's" && r.sq.getTakeState() == seq::TakeState::recording && near (r.sq.beatAt (0), 100.0),
                   "today: Live starts during a take: the take carries on, moved to Live's position in mid-pass (D19 would end it, kept)");
            const double at = r.host.ppq;
            r.on (16, 45);
            r.tick();
            const auto both = bassNotes (r.sq.bassWork);
            const auto* moved = noteOf (both, 45);
            CHECK (moved != nullptr && moved->step == stepAt (at) && r.p.getEditMark() != mark, "today: the next note goes in at Live's position: one take, two timelines");
            r.run (30);
            const double ownAgain = own + 21 * kBeatsPerBlock;   // where SliceLab's clock was left
            r.host.playing = false;
            r.block();
            CHECK (clockOf (r) == "SliceLab's own" && near (r.sq.beatAt (0), ownAgain, 1.0e-9) && r.sq.getTakeState() == seq::TakeState::recording,
                   "today: Live stops: the take moves back to where SliceLab's clock was and carries on (a second move)");
        }

        // Rec while Live plays, then Live stops; and Live looping, seeking and losing its position mid-take.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            r.host.ppq = 32.0;
            r.host.playing = true;
            r.run (10);
            juce::String error;
            r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 });
            r.block();
            CHECK (clockOf (r) == "Live's" && r.sq.getTakeState() == seq::TakeState::recording && near (r.sq.takeOrigin(), 0.0) && ! r.sq.isInternalPlay(),
                   "Rec while Live plays: a Bass take records at once, lined up with Live's bar 1");
            double at = r.host.ppq;
            r.on (16, 40);
            r.tick();
            CHECK (noteOf (bassNotes (r.sq.bassWork), 40) != nullptr && noteOf (bassNotes (r.sq.bassWork), 40)->step == stepAt (at), "its notes go in at Live's position");

            // Live's loop wraps back 8 beats
            r.run (20);
            const double before = r.host.ppq;
            r.host.ppq -= 8.0;
            r.block();
            CHECK (r.sq.getTakeState() == seq::TakeState::recording && near (r.sq.takeOrigin(), -8.0, 1.0e-9),
                   "Live's loop wraps back 8 beats mid-take: the take carries on counting its own beats");
            r.on (16, 43);
            r.tick();
            const auto wrapped = bassNotes (r.sq.bassWork);
            const auto* afterWrap = noteOf (wrapped, 43);
            CHECK (afterWrap != nullptr && afterWrap->step == stepAt (before + kBeatsPerBlock),
                   "a note after the wrap goes in where the take had got to, not where Live went back to");

            // a seek: 37.3 beats forward. Nothing tells it from a wrap.
            r.host.ppq += 37.3;
            r.block();
            CHECK (r.sq.getTakeState() == seq::TakeState::recording && near (r.sq.takeOrigin(), 29.3, 1.0e-6),
                   "today: Live seeks 37.3 beats mid-take: treated as a loop wrap. The take carries on, and its pattern now starts 1.3 beats off Live's bar lines");

            // Live's position goes missing, then comes back
            r.host.givePpq = false;
            r.run (2);
            r.tick();
            CHECK (clockOf (r) == "stopped" && r.sq.getTakeState() == seq::TakeState::idle && bassNotes (r.sq.bassWork).size() == 2,
                   "Live stops giving a position mid-take: as when Live stops, the take ends, kept, and SliceLab stops");
            r.host.givePpq = true;
            r.run (2);
            CHECK (clockOf (r) == "Live's" && r.sq.getTakeState() == seq::TakeState::idle, "the position comes back: SliceLab follows Live again, and the take isn't started again");
            r.host.playing = false;
            r.run (2);
            CHECK (clockOf (r) == "stopped", "Live stops: SliceLab stops");
        }

        // Callbacks that miss the data lock while Live is the clock. Each note is played in the first
        // callback after a step boundary (by Live's position), so a one-callback slide puts it on the
        // step before, and its recorded position (step and phase) is compared exactly (2.1 review,
        // R3: the first version could not tell a one-callback slide from none). A second note much
        // later shows the slide lasts for the rest of the take.
        for (const int n : { 1, 50 })
        {
            Rig r;
            r.showPage (SliceLabProcessor::kBassPage);
            r.host.ppq = 32.0;
            r.host.playing = true;
            r.run (10);
            juce::String error;
            r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 });
            r.run (20);
            r.missedBlocks (n);
            const double shift = n * kBeatsPerBlock;
            auto toStepStart = [&r] { while (std::fmod (r.host.ppq, 0.25) >= kBeatsPerBlock - 1.0e-9) r.block(); };
            auto recordedAt = [] (const BassNote& b) { return (b.step + b.phase) * 0.25; };
            auto inTake = [] (double beat) { return std::fmod (std::fmod (beat, 16.0) + 16.0, 16.0); };   // the take's four bars
            toStepStart();
            const double at = r.host.ppq;
            r.on (16, 40);
            r.tick();
            auto notes = bassNotes (r.sq.bassWork);
            CHECK (near (r.sq.takeOrigin(), shift, 1.0e-9),
                   "today: " + juce::String (n) + " missed callback" + (n > 1 ? "s" : "") + " on Live's clock mid-take: Live moved on, which looks like a jump, so the take's pattern now starts "
                   + juce::String (shift, 3) + " beats after Live's bar line");
            const auto* first = noteOf (notes, 40);
            CHECK (stepAt (at - shift) != stepAt (at) && first != nullptr && first->step == stepAt (at - shift)
                   && near (recordedAt (*first), inTake (at - shift), 1.0e-6) && ! near (recordedAt (*first), inTake (at), 1.0e-3),
                   juce::String (n == 1 ? "today: a note played just after a step line is recorded on the step before, 0.021 beats (10.7 ms) early against Live's grid"
                                        : "today: a note after them is recorded 1.07 beats early against Live's grid: on the wrong steps"));
            r.run (300);
            toStepStart();
            const double later = r.host.ppq;
            r.on (16, 45);
            r.tick();
            notes = bassNotes (r.sq.bassWork);
            const auto* second = noteOf (notes, 45);
            CHECK (r.sq.getTakeState() == seq::TakeState::recording && near (r.sq.takeOrigin(), shift, 1.0e-9) && second != nullptr
                   && near (recordedAt (*second), inTake (later - shift), 1.0e-6) && ! near (recordedAt (*second), inTake (later), 1.0e-3),
                   "today: 300 callbacks later the take is still " + juce::String (shift, 3) + " beats off Live's grid: the slide lasts for the rest of the take");
        }
        {
            // not recording: playback lines up with Live again at once
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.host.ppq = 32.0;
            r.host.playing = true;
            r.run (10);
            r.missedBlocks (50);
            const double at = r.host.ppq;
            r.block();
            CHECK (near (r.sq.beatAt (0), at) && r.sq.getStep() == (int) std::floor (at / 0.25),
                   "50 missed callbacks while only following Live: playback is at Live's position again in the next callback (a 0.53 s gap, no drift)");
        }

        // Sampling the input while Live starts and stops: it has no musical position, and carries on.
        {
            Rig r;
            r.useSidechain();
            r.input = [] (int64_t) { return 0.25f; };
            r.p.sampler.maxSeconds = 30;
            r.run (4);
            r.p.startRecording();
            r.run (10);
            r.host.ppq = 16.0;
            r.host.playing = true;
            r.run (10);
            r.host.ppq += 40.0;
            r.run (10);
            r.host.playing = false;
            r.run (10);
            CHECK (r.p.getRecState() == SliceLabProcessor::RecState::recording && r.p.getRecLength() == 40 * kBlock,
                   "sampling the input carries on, without a gap, while Live starts, seeks and stops");
        }

        // No tempo or no position from the host, and tempo changes.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.host.giveBpm = false;
            r.p.chooseOwnTempo (90.0);
            r.host.ppq = 8.0;
            r.host.playing = true;
            r.run (4);
            CHECK (clockOf (r) == "Live's" && near (r.p.getPlayingBpm(), 90.0), "Live plays but gives no tempo: Live's position at SliceLab's own tempo");
            r.host.giveBpm = true;
            r.host.bpm = 140.0;
            r.run (2);
            CHECK (near (r.p.getPlayingBpm(), 140.0) && near (r.p.getOwnTempo(), 90.0), "Live's tempo is used while Live plays; SliceLab's own is kept for when it stops");
            r.host.bpm = 0.0;
            r.run (2);
            CHECK (r.sq.isRunning(), "a tempo of 0 from the host doesn't stop playback (the sequencer plays it as 120)");
            r.host.bpm = 120.0;
            r.host.givePpq = false;
            r.run (2);
            CHECK (clockOf (r) == "stopped" && ! r.p.isLivePlaying(), "today: Live playing with no position counts as Live stopped: SliceLab doesn't follow");
            r.sq.setInternalPlay (true);
            r.run (2);
            CHECK (clockOf (r) == "SliceLab's own", "and Play then runs on SliceLab's own clock");
        }
        {
            // a tempo change mid-take never moves the take: positions are in beats
            Rig r;
            beginBassTake (r);
            r.p.chooseOwnTempo (60.0);
            const double at = r.sq.beatAt (0) + kBeatsPerBlock;
            r.block();
            CHECK (near (r.sq.beatAt (0), at, 1.0e-9), "a tempo change mid-take: the next callback starts where the last ended");
            r.block();
            CHECK (near (r.sq.beatAt (0), at + kBeatsPerBlock / 2.0, 1.0e-9) && r.sq.getTakeState() == seq::TakeState::recording,
                   "and beats then pass at the new tempo, with the take still recording");
        }

        // The standalone app and SliceBox ignore a play head; a render copy told to follows it.
        {
            Rig r (true);
            r.p.setPlayHead (&r.host);
            r.showPage (SliceLabProcessor::kDrumPage);
            r.host.ppq = 40.0;
            r.host.playing = true;
            r.run (4);
            CHECK (clockOf (r) == "stopped" && r.host.asked.load() == 0, "standalone (and SliceBox): a play head is never asked, so nothing follows it");
            r.p.usePlayHeadAsClock (true);
            r.run (2);
            CHECK (r.sq.isRunning() && r.sq.isHostDriven() && r.host.asked.load() == 2, "told to use it as its clock (an offline render does), it follows the play head");
            r.p.setPlayHead (nullptr);
        }

        // The leftover Drums count-in (J28) waits through Live playing too.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.run (4);
            r.p.startDrumRecording();
            r.p.stopDrumRecording();
            r.p.setToolbarPlayback (0, false);
            r.host.ppq = 16.0;
            r.host.playing = true;
            r.run (100);
            r.host.playing = false;
            r.run (10);
            r.sq.setInternalPlay (true);
            const auto s = startOf (r);
            CHECK (near (s.firstBeat, -4.0), "today: the leftover Drums count-in also waits while Live plays and stops; the next Play gets it");
        }
    }

    //==============================================================================
    // Stop pressed in SliceLab while Live plays (SliceLab goes silent), and getting back (J24),
    // through the editor's toolbar and page switch.
    void localSilenceAndRejoin()
    {
        std::cout << "\nTransport: silencing SliceLab while Live plays, and rejoining (J24)\n";
        auto begin = [] (Rig& r)
        {
            r.p.viewMode = SliceLabProcessor::kDrumPage;
            r.openEditor();
            r.p.editSequencer ([] (seq::Sequencer& s)   // a kick on every beat
            {
                for (auto& lane : s.drumWork.lanes)
                    if (lane.kind == seq::LaneKind::drum && lane.index == DrumSynth::kick)
                        for (int i = 0; i < seq::kMaxSteps; i += 4) lane.steps[(size_t) i].on = true;
            }, false);
            r.host.ppq = 16.0;
            r.host.playing = true;
            r.run (40);
            r.editorTick();
            return r.hasToolbar() && r.drumsPeak > 0.0f && clockOf (r) == "Live's";
        };
        auto heardNow = [] (Rig& r)
        {
            r.run (100);  // (a kick already sounding rings out)
            r.resetHeard();
            r.run (60);   // more than a beat: a kick comes round
            r.editorTick();
            return r.drumsPeak > 0.01f;   // a new kick, not the end of an old one's tail
        };
        {
            Rig r;
            CHECK (begin (r), "Live playing, the editor on Drums: SliceLab follows and is heard");
            CHECK (press (r.stop), "the toolbar's Stop is available while following Live");
            CHECK (! heardNow (r) && ! r.sq.isRunning() && r.sq.isHostDriven() && r.sq.toolbarTarget() == seq::Sequencer::toolbarStopped,
                   "Stop while Live plays: SliceLab is silent though Live still plays");
            CHECK (r.play->isEnabled() && ! r.play->getToggleState() && ! r.stop->isEnabled(), "the toolbar shows a plain stop: Play available, Stop greyed");
            r.page (4);   // Bass
            CHECK (! heardNow (r) && ! r.sq.isRunning(), "another instrument page: still silent");
            r.page (5);   // back to Drums
            CHECK (! heardNow (r), "and back: still silent");
            CHECK (press (r.play), "Play is pressed");
            CHECK (heardNow (r) && clockOf (r) == "Live's" && r.sq.toolbarTarget() == 0, "Play while silenced: SliceLab follows Live again");
            CHECK (r.sq.isInternalPlay(), "today: it does so by turning SliceLab's own Play on");
            r.host.playing = false;
            r.block();
            CHECK (clockOf (r) == "SliceLab's own" && near (r.sq.beatAt (0), 0.0) && heardNow (r),
                   "today: so when Live stops, SliceLab starts again by itself from the pattern's first step and keeps playing");
        }
        {
            // the Grid page un-silences it
            Rig r;
            begin (r);
            press (r.stop);
            CHECK (! heardNow (r), "silenced on Drums");
            r.page (8);   // Grid
            r.run (4);
            CHECK (r.sq.isRunning() && clockOf (r) == "Live's" && r.sq.toolbarTarget() == 0,
                   "today: going to the Grid page ends the silence by itself: SliceLab follows Live again");
            r.editorTick();
            CHECK (press (r.stop), "Stop is available on the Grid while following Live");
            r.run (4);
            CHECK (! r.sq.isRunning(), "Stop on the Grid silences it again");
            r.page (5);
            r.run (4);
            CHECK (r.sq.isRunning() && heardNow (r), "today: and leaving the Grid ends the silence again");
        }
        {
            // Rec while silenced
            Rig r;
            begin (r);
            press (r.stop);
            heardNow (r);
            CHECK (r.rec->isEnabled() && press (r.rec), "Rec is available while silenced, and is pressed");
            r.resetHeard();
            r.run (4);
            CHECK (r.p.isDrumRecording() && clockOf (r) == "Live's" && r.sq.drumOverdubStepAt (0) >= 0 && r.clicks == 0,
                   "today: Rec while silenced: SliceLab follows Live again and records at once, with no count-in");
            r.host.playing = false;
            r.resetHeard();
            r.block();
            const double first = r.sq.beatAt (0);
            r.run (200);
            CHECK (clockOf (r) == "SliceLab's own" && near (first, -4.0) && r.p.isDrumRecording() && r.clicks >= 4,
                   "today: when Live stops, SliceLab counts in a bar by itself and carries on recording");
        }
        {
            // Stop during a take under Live
            Rig r;
            begin (r);
            r.page (4);
            r.run (4);
            CHECK (press (r.rec), "Bass: Rec while Live plays");
            r.run (4);
            CHECK (r.sq.getTakeState() == seq::TakeState::recording, "the take records at once");
            r.on (16, 40);
            CHECK (press (r.stop), "Stop during the take");
            r.run (4);
            r.tick();
            CHECK (r.sq.getTakeState() == seq::TakeState::idle && ! r.sq.isRunning() && bassNotes (r.sq.bassWork).size() == 1
                   && r.sq.toolbarTarget() == seq::Sequencer::toolbarStopped,
                   "Stop during a take while Live plays: the take ends, kept, and SliceLab is silent");
        }
    }

    //==============================================================================
    // Rec, then Stop before a note could be recorded: while armed (no callback yet) and during
    // the count-in (J12, J19). What is left behind today.
    void stopBeforeRecording()
    {
        std::cout << "\nTransport: Rec, then Stop before recording starts (J12, J19)\n";
        for (const int when : { 0, 90 })   // callbacks between Rec and Stop: none (armed), 90 (counting in)
            for (const bool overdub : { false, true })
            {
                const juce::String name (juce::String (overdub ? "Bass Overdub" : "Bass Rec") + (when == 0 ? ", Stop at once" : ", Stop during the count-in"));
                Rig r;
                r.showPage (SliceLabProcessor::kBassPage);
                r.p.editSequencer ([] (seq::Sequencer& q)
                {
                    seq::Lane lane;
                    lane.kind = seq::LaneKind::bass;
                    for (const int i : { 0, 8 }) { lane.steps[(size_t) i].on = true; lane.steps[(size_t) i].note = 48; }
                    q.bassWork.lanes.push_back (lane);
                });
                r.run (4);
                const int slot = r.sq.bassWorkFrom.load();
                const int patterns = r.sq.patternCount();
                const auto mark = r.p.getEditMark();
                const bool hadNotes = bassNotes (r.sq.bassWork).size() == 2;
                juce::String error;
                const int target = overdub ? r.p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::bass, 0 })
                                           : r.p.recordNewPattern (error, { seq::LaneKind::bass, 0 });
                r.resetHeard();
                if (when > 0)
                {
                    r.run (when);
                    r.on (16, 60);   // a key during the count-in: heard, never recorded
                    r.off (16, 60);
                }
                r.p.setToolbarPlayback (0, false);
                r.run (2);
                r.tick();
                CHECK (target >= 0 && r.sq.getTakeState() == seq::TakeState::idle && ! r.sq.isRunning() && ! r.sq.isInternalPlay(),
                       name + ": no take, nothing plays");
                CHECK (r.clicks == (when == 0 ? 0 : 2), name + (when == 0 ? ": not one click was heard" : ": two of the count-in's four clicks were heard"));
                CHECK (r.sq.patternCount() == patterns && noteOf (bassNotes (r.sq.bassWork), 60) == nullptr && noteOf (bassNotes (r.sq.patterns[(size_t) slot]), 60) == nullptr,
                       name + (when == 0 ? ": no pattern is added" : ": no pattern is added, and the key played in the count-in isn't recorded"));
                if (overdub && when == 0)
                {
                    CHECK (hadNotes && bassNotes (r.sq.bassWork).size() == 2 && r.sq.bassWork.length == 16 && r.sq.bassWorkFrom.load() == slot && r.p.getEditMark() == mark,
                           name + ": the page is still on its one-bar pattern, with nothing to save");
                }
                else if (overdub)
                {
                    // Overdub grew the one-bar pattern to the take's four bars at Rec, to give it back if
                    // nothing was recorded. The key played in the count-in (not recorded) stops it being given back.
                    CHECK (bassNotes (r.sq.bassWork).size() == 8 && r.sq.bassWork.length == 64 && r.sq.bassWorkFrom.load() == slot && r.p.getEditMark() != mark,
                           "today: " + name + " after a key in the count-in: the one-bar pattern stays four bars long (its bar repeated) and the project counts as changed, with nothing recorded");
                    r.p.undo();
                    CHECK (bassNotes (r.sq.bassWork).size() == 2 && r.sq.bassWork.length == 16 && r.p.getEditMark() == mark,
                           name + ": one Undo gives the one-bar pattern back, as it was saved");
                }
                else
                {
                    CHECK (bassNotes (r.sq.patterns[(size_t) slot]).size() == 2 && bassNotes (r.sq.bassWork).empty() && r.sq.bassWorkFrom.load() == -1,
                           "today: " + name + ": the page is left on a new, empty pattern; the one it was on keeps its notes (J12)");
                    CHECK (r.p.getEditMark() != mark, "today: " + name + ": and the project counts as changed");
                    r.p.undo();
                    if (when == 0)
                    {
                        CHECK (bassNotes (r.sq.bassWork).empty() && bassNotes (r.sq.patterns[(size_t) slot]).empty(),
                               "today: " + name + ": Undo doesn't go back to the pattern it was on: it takes back the edit before Rec (the two notes) instead");
                        r.p.redo();
                        CHECK (bassNotes (r.sq.patterns[(size_t) slot]).size() == 2, "(Redo brings the two notes back)");
                    }
                    else
                        CHECK (bassNotes (r.sq.bassWork).size() == 2 && r.sq.bassWorkFrom.load() == slot,
                               name + ": one Undo goes back to the pattern it was on");
                }
                // Play straight after is clean on Bass: no leftover count-in
                r.sq.setInternalPlay (true);
                const auto s = startOf (r);
                CHECK (near (s.firstBeat, 0.0) && s.callbacksBeforeStepOne == 0 && r.sq.getTakeState() == seq::TakeState::idle,
                       name + ", Play: starts at once and records nothing (no phantom take)");
            }

        // Drums: Rec (a new pattern), Stop during the count-in.
        {
            Rig r;
            r.showPage (SliceLabProcessor::kDrumPage);
            r.kickOnStepOne();
            r.run (4);
            const auto mark = r.p.getEditMark();
            r.p.recordNewDrumPattern();
            r.resetHeard();
            r.run (90);
            CHECK (r.p.isDrumRecording() && r.sq.beatAt (0) < -2.0 && r.clicks == 2, "Drums Rec: counting in, two clicks heard");
            r.p.stopDrumRecording();
            r.p.setToolbarPlayback (0, false);
            r.run (2);
            r.tick();
            CHECK (! r.p.isDrumRecording() && ! r.sq.isRunning() && r.sq.countInBeatsLeft() == 0, "Drums Rec, Stop during the count-in: nothing records or plays");
            CHECK (r.stepsOn (r.sq.drumWork, seq::LaneKind::drum) == 0 && r.p.getEditMark() != mark,
                   "today: the page is left on a new, empty pattern and the project counts as changed (J12)");
            const bool could = r.p.canUndo();
            if (could) r.p.undo();
            CHECK (could && r.stepsOn (r.sq.drumWork, seq::LaneKind::drum, DrumSynth::kick) == 1, "one Undo goes back to the pattern it was on");
            r.sq.setInternalPlay (true);
            const auto s = startOf (r);
            CHECK (near (s.firstBeat, 0.0) && s.callbacksBeforeStepOne == 0, "Play after it starts at once: a callback ran between Rec and Stop, so no count-in was left over");
        }
    }

    //==============================================================================
    // Misses nobody forces (J45): an audio thread paced as a sound card paces it (a 512-sample
    // callback every 10.7 ms) records a Tracks take and samples the input, while the message
    // thread does what it does during a recording: the processor's 20 ms timer taking the hits
    // in, the editor's 30 Hz timer and, in the second run, a save a second from each thread.
    // A measurement: the numbers are printed, and only what must always hold is checked. There is
    // no performance threshold, so it cannot fail because the machine is busy.
    //
    // Qualified by the 2.1 review (R4): a fixed hit pattern can line up with the timers, so the
    // default run is one player, not every player; "longest run 1" is what was seen, not a bound;
    // a Mac gives no lower bound for the Pi; the timers here are called by hand, so a timer tick
    // the message loop would skip is not measured; the Sample tab is not on screen. Pacing no
    // longer catches up after a late wake (that bunched callbacks together): a callback more than
    // a period late starts a new schedule and is counted. Lateness (waking after the deadline) is
    // reported apart from the callback's own duration.
    //
    // SLICELAB_TRANSPORT_SOAK_VARY=1 (profiling only, off in the suite): random hit phases,
    // bursts of hits in consecutive callbacks, and callback sizes of 128 to 512 samples.
    struct Soak
    {
        int callbacks = 0, missed = 0, longest = 0;        // the data lock
        int played = 0, lost = 0, recorded = 0;            // pad hits: in callbacks that ran, in missed ones, in the pattern
        int flams = 0, flamsLost = 0;                      // the hits 21 ms after another, and those of them lost
        int64_t dropped = 0;                               // refused by a full queue (counted by the processor)
        int sampled = 0, captureMissed = 0, captureLongest = 0;   // callbacks while sampling; those the take left out
        double slowestMs = 0.0;                            // the longest processBlock call, harness work included
        double latestMs = 0.0, lateTotalMs = 0.0;          // waking after the callback's deadline
        int rescheduled = 0;                               // callbacks more than a period late (a new schedule from then)
        int savesOn = 0, savesOff = 0;
        bool stillRecording = false;
        std::array<int, 4> playedPerPad {}, recordedPerPad {};   // pads told apart, so a duplicate can't hide an omission
        // 2.2b: the snapshot, read on this (the message) thread while the audio thread publishes
        int looks = 0, newLooks = 0, incoherent = 0, backwards = 0;
        uint64_t mostSkipped = 0;                          // callbacks between two looks, at most
        slicelab::AudioCounters counted;                   // the processor's own counts over the run (end minus start)
    };
    Soak soak (double seconds, bool saves, bool vary)
    {
        using Clock = std::chrono::steady_clock;
        Soak k;
        Rig r;
        r.useSidechain();
        r.input = [] (int64_t sample) { return (float) ((sample % 30000) + 1) / 40000.0f; };
        r.addTrack();
        r.p.viewMode = 1;
        r.openEditor();
        if (! r.hasToolbar() || ! press (r.rec)) return k;
        r.run (200);   // the count-in
        r.tick();
        r.p.sampler.source = SliceLabProcessor::RecSource::sidechain;
        r.p.sampler.maxSeconds = 300;
        r.p.sampler.sliceMethod = false;   // (on, the pads would drop slice marks instead of playing: see samplingAndTheLocks)
        r.p.startRecording();
        r.block();
        const int root = r.p.getRootNote();
        const int callbacksBefore = r.callbacks, missedBefore = r.missed;
        const auto countedBefore = r.seen.audio.counters;
        uint64_t lastLooked = r.seen.audio.callback();
        // One look from the message thread while the audio thread runs: whole (its counts agree with
        // each other, whichever callback it is), and never older than the look before.
        auto look = [&]
        {
            const auto s = r.p.transportSnapshot();
            const auto& a = s.audio;
            const auto& c = a.counters;
            ++k.looks;
            k.newLooks += s.fresh ? 1 : 0;
            if (a.callback() < lastLooked || s.fresh != (a.callback() != lastLooked)) ++k.backwards;
            k.mostSkipped = juce::jmax (k.mostSkipped, a.callback() - lastLooked);
            lastLooked = a.callback();
            const bool whole = s.published && c.callbacks == c.ran + c.dataLockMisses && a.sequencerAge() == c.missRun && a.ran == (c.missRun == 0)
                               && (a.ran ? c.missRunSamples == 0 : c.missRunSamples >= c.missRun) && c.longestMissRun >= c.missRun
                               && c.missedSamples >= c.dataLockMisses && c.missedSamples <= c.dataLockMisses * (uint64_t) kBlock
                               && c.deferredReleasesKept == c.deferredReleasesApplied + c.deferredReleasesDiscarded + c.deferredReleasesWaiting
                               && c.captureLockMissesActive <= c.captureLockMisses && a.blockSamples >= 1 && a.blockSamples <= kBlock
                               && a.sequencer.takeState == (int) seq::TakeState::recording && a.sequencer.running
                               && a.captureLength >= 0 && (! a.captureLockMissed || a.captureTried);
            if (! whole) ++k.incoherent;
        };

        std::atomic<bool> go { true };
        std::thread audio ([&]
        {
            juce::Random random (4242);
            int streak = 0, captureStreak = 0, burst = 0, sinceHit = 99;
            auto next = Clock::now();
            for (int i = 0; go.load(); ++i)
            {
                const int size = vary ? 128 * (1 + random.nextInt (4)) : kBlock;
                const auto period = std::chrono::duration_cast<Clock::duration> (std::chrono::duration<double> (size / kRate));
                juce::MidiBuffer m;
                int pad = -1;
                bool flam = false;
                if (! vary)
                {
                    // a pad about 8 times a second, every other one followed 2 callbacks (21 ms) later by
                    // another (a flam): the second lands while the first is being taken in
                    flam = i % 24 == 2;
                    if (i % 12 == 0 || flam) pad = flam ? 3 : (i / 12) % 3;
                    if (i % 12 == 5) for (int n = 0; n < 4; ++n) m.addEvent (juce::MidiMessage::noteOff (1, root + n), 0);
                }
                else
                {
                    if (burst == 0 && random.nextInt (60) == 0) burst = 2 + random.nextInt (5);   // a burst: a hit in each of the next few callbacks
                    if (burst > 0 || random.nextInt (8) == 0) pad = random.nextInt (4);
                    if (burst > 0) --burst;
                    flam = pad >= 0 && sinceHit <= 2;
                    if (random.nextInt (6) == 0) for (int n = 0; n < 4; ++n) m.addEvent (juce::MidiMessage::noteOff (1, root + n), 0);
                }
                if (pad >= 0) m.addEvent (juce::MidiMessage::noteOn (1, root + pad, (juce::uint8) 100), vary ? random.nextInt (size) : 0);
                sinceHit = pad >= 0 ? 0 : sinceHit + 1;
                if (flam) ++k.flams;
                const bool sampling = r.p.getRecState() == SliceLabProcessor::RecState::recording;
                const int length = r.p.getRecLength();
                const auto before = Clock::now();
                const bool ran = r.block (m, size);
                k.slowestMs = juce::jmax (k.slowestMs, std::chrono::duration<double, std::milli> (Clock::now() - before).count());
                if (pad >= 0)
                {
                    ++(ran ? k.played : k.lost);
                    if (ran) ++k.playedPerPad[(size_t) pad];
                }
                if (flam && ! ran) ++k.flamsLost;
                streak = ran ? 0 : streak + 1;
                k.longest = juce::jmax (k.longest, streak);
                if (sampling && r.p.getRecState() == SliceLabProcessor::RecState::recording)
                {
                    const bool captured = r.p.getRecLength() == length + size;
                    ++k.sampled;
                    captureStreak = captured ? 0 : captureStreak + 1;
                    k.captureMissed += captured ? 0 : 1;
                    k.captureLongest = juce::jmax (k.captureLongest, captureStreak);
                }
                next += period;
                std::this_thread::sleep_until (next);
                const auto woke = Clock::now();
                const double lateMs = std::chrono::duration<double, std::milli> (woke - next).count();
                k.latestMs = juce::jmax (k.latestMs, lateMs);
                k.lateTotalMs += juce::jmax (0.0, lateMs);
                if (woke - next > period) { ++k.rescheduled; next = woke; }   // no catching up with callbacks bunched together
            }
        });
        std::atomic<int> savesOff { 0 };
        std::thread saver ([&]
        {
            while (saves && go.load())
            {
                for (int i = 0; i < 100 && go.load(); ++i) std::this_thread::sleep_for (std::chrono::milliseconds (10));
                if (! go.load()) break;
                juce::MemoryBlock m;
                r.p.getStateInformation (m);
                savesOff.fetch_add (1);
            }
        });

        const auto start = Clock::now();
        const auto length = std::chrono::duration_cast<Clock::duration> (std::chrono::duration<double> (seconds));
        auto nextTick = start, nextEditor = start, nextSave = start + std::chrono::milliseconds (500);
        while (Clock::now() - start < length)
        {
            const auto now = Clock::now();
            if (now >= nextTick) { r.tick(); nextTick = now + std::chrono::milliseconds (20); }
            if (now >= nextEditor) { r.editorTick(); nextEditor = now + std::chrono::milliseconds (33); }
            if (saves && now >= nextSave) { r.save(); ++k.savesOn; nextSave = now + std::chrono::seconds (1); }
            look();
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
        go = false;
        audio.join();
        saver.join();
        r.tick();
        look();
        {
            const auto end = r.p.transportSnapshot().audio.counters;
            k.counted = end;
            k.counted.callbacks -= countedBefore.callbacks;
            k.counted.dataLockMisses -= countedBefore.dataLockMisses;
            k.counted.lostNoteOns -= countedBefore.lostNoteOns;
            k.counted.captureLockMissesActive -= countedBefore.captureLockMissesActive;
            k.counted.queueDrops -= countedBefore.queueDrops;
        }
        k.savesOff = savesOff.load();
        k.callbacks = r.callbacks - callbacksBefore;
        k.missed = r.missed - missedBefore;
        k.dropped = (int64_t) r.p.getDroppedRecordedInput();
        for (const auto& lane : r.sq.trackWork.lanes)
        {
            k.recorded += (int) lane.hits.size();
            if (lane.kind == seq::LaneKind::trackPad && juce::isPositiveAndBelow (lane.index, 4)) k.recordedPerPad[(size_t) lane.index] += (int) lane.hits.size();
        }
        k.stillRecording = r.sq.getTakeState() == seq::TakeState::recording && r.sq.isRunning();
        return k;
    }

    void naturalMisses()
    {
        std::cout << "\nTransport: callbacks that miss a lock by themselves, in a paced recording (J45)\n";
        double seconds = 2.0;
        if (const char* asked = std::getenv ("SLICELAB_TRANSPORT_SOAK")) seconds = juce::jlimit (0.5, 290.0, juce::String (asked).getDoubleValue());
        const bool vary = std::getenv ("SLICELAB_TRANSPORT_SOAK_VARY") != nullptr && juce::String (std::getenv ("SLICELAB_TRANSPORT_SOAK_VARY")) == "1";
        for (const bool saves : { false, true })
        {
            const juce::String name (juce::String (vary ? "varied hits and callback sizes, " : "") + (saves ? "recording with the editor open and a save a second from each thread" : "recording with the editor open"));
            const auto k = soak (seconds, saves, vary);
            CHECK (k.callbacks > 0 && k.stillRecording, name + ": the take records to the end");
            CHECK (k.recorded == k.played - (int) k.dropped,
                   name + ": every pad hit of a callback that ran is in the pattern once (or counted as dropped)");
            CHECK (k.dropped != 0 || k.recordedPerPad == k.playedPerPad,
                   name + ": and pad by pad: each pad's hits in the pattern are exactly its hits played, so a duplicate of one pad can't hide a lost hit of another");
            CHECK (k.lost == 0 || k.missed > 0,
                   name + ": (harness consistency, true by construction: a hit counts as lost only when its callback missed the lock)");
            // 2.2b: the processor's own counts against the harness's, and the snapshot read from this thread meanwhile
            CHECK (k.counted.callbacks == (uint64_t) k.callbacks && k.counted.dataLockMisses == (uint64_t) k.missed && k.counted.lostNoteOns == (uint64_t) k.lost
                   && k.counted.longestMissRun >= (uint32_t) k.longest && (int64_t) k.counted.queueDrops == k.dropped,
                   name + ": the processor's own counts (2.2b) are the harness's: callbacks, data-lock misses, note-ons lost in them, and queue drops, each by its own count");
            CHECK (k.counted.captureLockMissesActive == (uint64_t) k.captureMissed,
                   name + ": and its count of capture-lock misses is the number of callbacks the sampled take left out");
            CHECK (k.looks > 100 && k.newLooks > 10 && k.incoherent == 0 && k.backwards == 0,
                   name + ": the snapshot read from the message thread while the audio thread publishes: " + juce::String (k.looks) + " looks, " + juce::String (k.newLooks)
                   + " of them new, every one whole (its counts agree with each other) and none older than the one before");
            note (name + ": between two looks the audio thread published at most " + juce::String ((juce::int64) k.mostSkipped) + " callbacks: a look can skip states (it shows the latest, not each)");
            note (name + ", " + juce::String (seconds, 1) + " s: " + juce::String (k.callbacks) + " callbacks, " + juce::String (k.missed)
                  + " missed the data lock (longest run " + juce::String (k.longest) + "); pad hits: " + juce::String (k.played + k.lost) + " played, "
                  + juce::String (k.lost) + " lost in missed callbacks (" + juce::String (k.flamsLost) + " of them among the " + juce::String (k.flams)
                  + " hits soon after another), " + juce::String ((int) k.dropped) + " dropped by a full queue, "
                  + juce::String (k.recorded) + " recorded; sampling: " + juce::String (k.captureMissed) + " of " + juce::String (k.sampled)
                  + " callbacks missed the capture lock (longest run " + juce::String (k.captureLongest) + "); slowest processBlock (harness included) "
                  + juce::String (k.slowestMs, 2) + " ms; pacing: latest wake " + juce::String (k.latestMs, 2) + " ms after its deadline, mean "
                  + juce::String (k.callbacks > 0 ? k.lateTotalMs / k.callbacks : 0.0, 3) + " ms, " + juce::String (k.rescheduled) + " rescheduled"
                  + (saves ? "; saves: " + juce::String (k.savesOn) + " on the message thread, " + juce::String (k.savesOff) + " off it" : juce::String()));
        }
    }

    //==============================================================================
    // The rules proposed for steps 2.2-2.4, as a small model. DESIGN FOR REVIEW: no production
    // code uses it, and it goes when the real Transport's own tests replace it (2.3a, 2.4c). It
    // shows the rules agree with themselves; it does not show the product follows them.
    //
    // Revised after the 2.1 review:
    //  - R5: an operation has an outcome for every part it set, not one "deciding" part. A Stop
    //    whose playback part was replaced by Play, while its take and sampling parts took effect,
    //    is reported as having taken effect (partly superseded), never as superseded.
    //  - R5: "superseded" is settled by evidence. Every request publication is numbered; the audio
    //    state names the one its callback read. A replaced operation is superseded only once a
    //    callback that read the replacing publication has published, because only a callback that
    //    started earlier (at most one, in flight) could still accept it.
    //  - R5: the bound on the ended history is stated and measured (see proposedRules).
    //  - R8: ids are 64-bit and never 0; the table is bounded; outcomes leave it when final.
    //    (Revised after the 2.2a review, finding C: "never reused while held" could not be kept,
    //    because a callback in flight can hold an id nothing on the message thread still knows
    //    of. Ids are now never reused in a processor's lifetime, and running out is defined.)
    //  - R8: a reference history, written by the callbacks as they act, checks every part's phase
    //    at every look, not only acceptance against supersession.
    //  - R6: a missed callback adds its own samples to the gap (not the current block's length per
    //    missed callback); no tempo, or a loop that changed, gives "unclassified" or "seek" instead
    //    of a guess.
    //    (Revised after the 2.2a review, finding B: "no wrap" was accepted before any count of
    //    wraps was tried, and counts were searched only up to 64. Every count from zero up that
    //    fits is now found at once, as a range of whole numbers; exactly one is a result, more
    //    than one is unclassified.)
    namespace model
    {
        using Id = uint64_t;   // 0 = none. Never reused in a transport's lifetime (see Transport::next).
        enum class Phase { requested, accepted, effective, finished, cancelled, superseded, unknown };
        enum class Take { idle, waiting, recording };
        enum PartName { runPart, recordPart, clickPart, samplingPart, numParts };

        /** What the message thread asks for: the outcome of every command so far, applied in order.
            One value, published whole (through a LatestValue in 2.3a); a callback reads the latest
            whole. `seq` numbers the publications, so the audio state can say which one it read. */
        struct Desired
        {
            uint64_t seq = 0;
            std::array<Id, numParts> id {};
            bool playing = false, record = false, fromStop = false, click = true, sampling = false;
        };

        /** The reference history (tests only): what callbacks did to each (operation, part),
            written at the moment they do it. Independent of the published `ended` lists. */
        struct Fact { bool accepted = false, effective = false, ended = false; };
        struct History
        {
            std::map<std::pair<Id, int>, Fact> facts;
            Fact get (Id id, int part) const { const auto f = facts.find ({ id, part }); return f == facts.end() ? Fact{} : f->second; }
        };

        /** What the audio thread did with one part of the request. `ended`: the last operations it
            had accepted and has since left (replaced, or finished by themselves), newest first. */
        struct Ended { Id id = 0; bool wasEffective = false; };
        struct Part
        {
            Id read = 0;                  // the last id a callback read here: an id is accepted once, never again
            Id accepted = 0, effective = 0;
            std::array<Ended, 4> ended {};
            uint64_t pushes = 0;          // entries ever put into `ended` (to measure the bound)
            void end (int part, History* h)
            {
                if (accepted == 0) return;
                for (size_t i = ended.size() - 1; i > 0; --i) ended[i] = ended[i - 1];
                ended[0] = { accepted, effective == accepted };
                ++pushes;
                if (h != nullptr) h->facts[{ accepted, part }].ended = true;
                accepted = 0;
            }
            void accept (Id next, int part, History* h)
            {
                read = next;
                end (part, h);
                accepted = next;
                if (h != nullptr && next != 0) h->facts[{ next, part }].accepted = true;
            }
            void makeEffective (int part, History* h)
            {
                effective = accepted;
                if (h != nullptr && accepted != 0) h->facts[{ accepted, part }].effective = true;
            }
        };
        /** What the audio thread publishes, whole, at the end of a callback. */
        struct Audio
        {
            uint64_t readSeq = 0;         // the request publication this callback read
            std::array<Part, numParts> part;
            bool playing = false, click = true, sampling = false;
            Take take = Take::idle;
            double beat = 0.0, takeStart = 0.0;
        };
        constexpr double kTakeBeats = 16.0;   // a take finishes by itself after four bars

        /** One callback: `d` is the request it read at its start. */
        void callback (Audio& a, const Desired& d, double beats, History* h = nullptr)
        {
            a.readSeq = d.seq;
            if (auto& p = a.part[clickPart]; p.read != d.id[clickPart]) { p.accept (d.id[clickPart], clickPart, h); a.click = d.click; p.makeEffective (clickPart, h); }
            if (auto& p = a.part[samplingPart]; p.read != d.id[samplingPart]) { p.accept (d.id[samplingPart], samplingPart, h); a.sampling = d.sampling; p.makeEffective (samplingPart, h); }
            bool newTake = false;
            if (auto& p = a.part[recordPart]; p.read != d.id[recordPart])
            {
                p.accept (d.id[recordPart], recordPart, h);
                a.take = d.record ? Take::waiting : Take::idle;   // whatever was waiting or recording ended with its operation
                newTake = d.record;
                if (! d.record) p.makeEffective (recordPart, h);  // "no recording" takes effect at once
            }
            if (auto& p = a.part[runPart]; p.read != d.id[runPart])
            {
                p.accept (d.id[runPart], runPart, h);
                if (d.playing) a.beat = 0.0;   // from the top
                a.playing = d.playing;
                p.makeEffective (runPart, h);
            }
            if (! a.playing)
            {
                if (a.take != Take::idle) { a.take = Take::idle; a.part[recordPart].end (recordPart, h); }   // nothing records without playback
                return;
            }
            if (newTake)
            {
                // the count-in belongs to the take's own request: nothing is kept for a later Play to find
                if (d.fromStop) { a.beat = -4.0; a.takeStart = 0.0; }
                else a.takeStart = (std::floor (a.beat / 4.0) + 1.0) * 4.0;   // the next bar line
            }
            const double end = a.beat + beats;
            if (a.take == Take::waiting && end > a.takeStart)
            {
                a.take = Take::recording;   // the downbeat is in this callback
                a.part[recordPart].makeEffective (recordPart, h);
            }
            if (a.take == Take::recording && end > a.takeStart + kTakeBeats)
            {
                a.take = Take::idle;        // it finished by itself at its length; playback carries on
                a.part[recordPart].end (recordPart, h);
            }
            a.beat = end;
        }

        /** The message thread's side: commands in the order given, and what became of each part of each. */
        struct Transport
        {
            Desired desired;
            Id last = 0;
            Id forcedNext = 0;   // tests only: the next id, unchecked (to show why an id must never be reused)
            uint64_t refused = 0;   // commands refused because the ids have run out (see next)
            struct Op
            {
                Id id = 0;
                PartName deciding = runPart;
                uint8_t mask = 0;                               // the parts it set
                std::array<uint64_t, numParts> replacedAt {};   // the publication that replaced it there (0 = not replaced)
                std::array<Fact, numParts> seen {};             // what looks have seen of it, part by part
                std::array<bool, numParts> lost {};             // it left the published history unseen (the bound broken)
            };
            static constexpr size_t kMaxOps = 64;
            std::vector<Op> ops;                                // bounded by kMaxOps (one more while a command is put in, before the next look trims it: see retire()). Production reserves that one, or trims before it puts in: no allocation.
            std::vector<std::tuple<Id, int, Phase>> told;       // final outcomes handed back as operations leave the table (the caller's)
            Audio seenState;                                    // the published state at the last look
            uint64_t overflow = 0, evicted = 0;
            size_t mostOps = 0;

            explicit Transport (Id firstId = 0) : last (firstId) {}
            const Op* find (Id id) const { for (const auto& o : ops) if (o.id == id) return &o; return nullptr; }
            Op* find (Id id) { for (auto& o : ops) if (o.id == id) return &o; return nullptr; }
            /** The next id. Ids only go up, so none is ever given twice in this transport's lifetime
                (the processor's): 2^64 of them, more than can be used. (The first rule, "never one still
                held", was not enough: finding C of the 2.2a review. An operation can be dropped from the
                table as unknown while a callback in flight still holds its id; nothing on the message
                thread holds it then, so it could be given again, and that callback's late answer would be
                read as the new operation's.)
                Running out is defined, though it cannot happen: the last id is kept for one final Stop.
                With only it left, every other command is refused (0, counted in `refused`) and changes
                nothing; Stop still stops everything, once; after that nothing can start again until the
                processor is made anew. */
            static constexpr Id kLastId = ~(Id) 0;
            bool canStart() { if (forcedNext != 0 || last < kLastId - 1) return true; ++refused; return false; }
            bool canStop()  { if (forcedNext != 0 || last < kLastId) return true; ++refused; return false; }
            Id next()
            {
                if (forcedNext != 0) return std::exchange (forcedNext, (Id) 0);
                return ++last;   // (canStart or canStop was asked first: never past kLastId, never 0)
            }

            /** Reads the published audio state and notes it against every operation still in the table.
                Every command does this before it changes the request. */
            void look (const Audio& a)
            {
                seenState = a;
                for (auto& op : ops)
                    for (int k = 0; k < numParts; ++k)
                    {
                        if (((op.mask >> k) & 1) == 0) continue;
                        auto& s = op.seen[(size_t) k];
                        const auto& p = a.part[(size_t) k];
                        bool inRing = false;
                        if (p.accepted == op.id) { s.accepted = true; s.effective = s.effective || p.effective == op.id; inRing = true; }
                        for (const auto& e : p.ended)
                            if (e.id == op.id) { s.accepted = s.ended = true; s.effective = s.effective || e.wasEffective; inRing = true; }
                        if (s.accepted && ! s.ended && ! inRing && ! op.lost[(size_t) k]) { op.lost[(size_t) k] = true; ++overflow; }
                    }
                // a take that finished by itself no longer stands in the request's intent
                if (desired.record)
                    if (const auto* op = find (desired.id[recordPart]); op != nullptr && op->seen[recordPart].ended) desired.record = false;
                retire();
            }

            Phase phase (Id id, int part) const
            {
                const auto* op = find (id);
                if (op == nullptr || ((op->mask >> part) & 1) == 0) return Phase::unknown;
                if (op->lost[(size_t) part]) return Phase::unknown;
                const auto& p = seenState.part[(size_t) part];
                if (p.accepted == id) return p.effective == id ? Phase::effective : Phase::accepted;
                const auto& s = op->seen[(size_t) part];
                if (s.ended) return s.effective ? Phase::finished : Phase::cancelled;
                if (s.accepted) return Phase::unknown;   // (look() marks this lost)
                if (desired.id[(size_t) part] == id) return Phase::requested;
                // replaced: superseded once a callback that read the replacing publication has published
                return op->replacedAt[(size_t) part] != 0 && seenState.readSeq >= op->replacedAt[(size_t) part] ? Phase::superseded : Phase::requested;
            }
            /** How an operation is presented (proposed, for the owner): superseded only if every part it
                set was; otherwise the deciding part's phase, or if that part was replaced, the furthest
                another part got, marked "partly superseded". */
            struct Outcome { Phase phase = Phase::unknown; bool partly = false; };
            Outcome outcome (Id id) const
            {
                const auto* op = find (id);
                if (op == nullptr) return {};
                Outcome o;
                bool any = false, allSuperseded = true;
                const int order[] = { op->deciding, recordPart, samplingPart, clickPart, runPart };
                for (const int k : order)
                {
                    if (((op->mask >> k) & 1) == 0) continue;
                    const auto ph = phase (id, k);
                    if (ph == Phase::superseded) { o.partly = true; continue; }
                    allSuperseded = false;
                    if (! any) { o.phase = ph; any = true; }
                }
                if (allSuperseded) return { Phase::superseded, false };
                return o;
            }
            bool isFinal (Id id) const
            {
                const auto* op = find (id);
                for (int k = 0; k < numParts; ++k)
                    if (((op->mask >> k) & 1) != 0)
                    {
                        const auto ph = phase (id, k);
                        if (ph == Phase::requested || ph == Phase::accepted || ph == Phase::effective) return false;
                    }
                return true;
            }
            /** Keeps the table bounded: past kMaxOps, operations whose every part is final leave it (their
                outcomes handed back); if that is not enough (the audio has stopped and commands keep coming),
                the oldest not named by the request leave as "unknown", counted. */
            void retire()
            {
                if (ops.size() <= kMaxOps) return;
                for (size_t i = 0; i < ops.size();)
                {
                    const Id id = ops[i].id;
                    bool named = false;
                    for (const auto d : desired.id) named = named || d == id;
                    if (! named && isFinal (id))
                    {
                        for (int k = 0; k < numParts; ++k) if (((ops[i].mask >> k) & 1) != 0) told.emplace_back (id, k, phase (id, k));
                        ops.erase (ops.begin() + (long) i);
                    }
                    else ++i;
                }
                for (size_t i = 0; ops.size() > kMaxOps && i < ops.size();)
                {
                    bool named = false;
                    for (const auto d : desired.id) named = named || d == ops[i].id;
                    if (named) { ++i; continue; }
                    for (int k = 0; k < numParts; ++k) if (((ops[i].mask >> k) & 1) != 0) told.emplace_back (ops[i].id, k, Phase::unknown);
                    ops.erase (ops.begin() + (long) i);
                    ++evicted;
                }
            }
            Id publish (PartName deciding, std::initializer_list<PartName> parts)
            {
                const Id id = next();
                ++desired.seq;
                Op op;
                op.id = id;
                op.deciding = deciding;
                for (const auto k : parts)
                {
                    if (auto* old = find (desired.id[(size_t) k]); old != nullptr) old->replacedAt[(size_t) k] = desired.seq;
                    desired.id[(size_t) k] = id;
                    op.mask = (uint8_t) (op.mask | (1u << k));
                }
                ops.push_back (op);
                mostOps = juce::jmax (mostOps, ops.size());
                return id;
            }
            // Each command looks first (lookFirst), or uses a look its caller made just before.
            Id play (const Audio& a, bool lookFirst = true)  { if (lookFirst) look (a); if (desired.playing || ! canStart()) return 0; desired.playing = true; return publish (runPart, { runPart }); }
            Id stop (const Audio& a, bool lookFirst = true)
            {
                // Stop is one operation on every part it ends (D16: playback, a pattern recording, sampling)
                if (lookFirst) look (a);
                if (! canStop()) return 0;
                const bool hadTake = desired.record, hadSampling = desired.sampling;
                desired.playing = desired.record = desired.sampling = false;
                if (hadTake && hadSampling) return publish (runPart, { runPart, recordPart, samplingPart });
                if (hadTake) return publish (runPart, { runPart, recordPart });
                if (hadSampling) return publish (runPart, { runPart, samplingPart });
                return publish (runPart, { runPart });
            }
            Id rec (const Audio& a, bool lookFirst = true)
            {
                if (lookFirst) look (a);
                if (! canStart()) return 0;
                if (desired.record)
                {
                    // Rec again: decided from the state it can see. Recording: it finishes the take and playback
                    // carries on. Still waiting for its downbeat: it cancels, and playback goes back to what it was.
                    const bool recording = seenState.part[recordPart].effective == desired.id[recordPart];
                    desired.record = false;
                    if (recording || ! desired.fromStop) return publish (recordPart, { recordPart });
                    desired.playing = false;
                    return publish (recordPart, { runPart, recordPart });
                }
                desired.record = true;
                desired.fromStop = ! desired.playing;
                if (! desired.fromStop) return publish (recordPart, { recordPart });
                desired.playing = true;
                return publish (recordPart, { runPart, recordPart });
            }
            Id toggleClick (const Audio& a, bool lookFirst = true) { if (lookFirst) look (a); if (! canStart()) return 0; desired.click = ! desired.click; return publish (clickPart, { clickPart }); }
            Id sample (const Audio& a, bool on, bool lookFirst = true) { if (lookFirst) look (a); if (! canStart()) return 0; desired.sampling = on; return publish (samplingPart, { samplingPart }); }
        };

        //==========================================================================
        // The clock: chosen once at the top of a callback, and what a change of it does to a take.
        enum class Clock { none, internal, host, offline };
        enum class Change { none, gap, wrap, seek, unclassified, liveStarted, liveStopped };
        constexpr double kModelRate = 48000.0;
        inline bool validTempo (double bpm) { return std::isfinite (bpm) && bpm > 0.0; }
        inline bool same (double a, double b) { return ! (a < b) && ! (b < a); }   // exactly equal (loop points are copied, never computed)
        struct Host
        {
            bool playing = false, hasPosition = true, looping = false;
            double ppq = 0.0, bpm = 120.0, loopStart = 0.0, loopEnd = 0.0;   // bpm 0 or not finite: no valid tempo
        };
        struct Clocked
        {
            Clock clock = Clock::none;
            bool ownPlay = false, offline = false;
            double own = 0.0;
            // the last callback that ran on the host's clock: where it ended, at what tempo, and Live's loop then
            double lastEnd = 0.0, lastBpm = 0.0;
            bool lastLooping = false;
            double lastLoopStart = 0.0, lastLoopEnd = 0.0;
            int64_t missedSamples = 0;   // the samples of the callbacks that missed the lock since the last that ran
            double takeShift = 0.0;      // a take's time = the clock's time + takeShift
            Take take = Take::idle;
            Clock takeClock = Clock::none;
            int takesEnded = 0;
        };
        struct BlockClock { Clock clock = Clock::none; double start = 0.0; Change change = Change::none; int64_t wraps = 0; };

        /** Every count of loop wraps, from none up, that would put Live at `ppq` now: the counts k with
            lo - k*length - tol <= ppq <= hi - k*length + tol, where lo..hi is where it would be with no
            wrap. `length` 0: no loop that can be trusted, so only "none" can fit. A wrap must also have
            been reachable: the k-th needs the far end of the range to have got to the loop's end k times.
            Whole numbers found by division, never by trying counts one by one (the 2.2a review's finding B:
            the first version tried "none" first and stopped at 64). `last` < `first`: nothing fits. */
        struct WrapCounts { double first = 0.0, last = -1.0; };
        inline WrapCounts wrapCountsThatFit (double lo, double hi, double ppq, double length, double loopEnd, double tol)
        {
            WrapCounts w;
            if (! (std::isfinite (lo) && std::isfinite (hi) && std::isfinite (ppq))) return w;
            const bool none = ppq >= lo - tol && ppq <= hi + tol;
            if (! (length > 0.0)) { if (none) w.last = 0.0; return w; }
            w.first = std::max (0.0, std::ceil ((lo - ppq - tol) / length));
            w.last = std::min (std::floor ((hi - ppq + tol) / length), std::floor ((hi - loopEnd + tol) / length) + 1.0);
            if (none) w.last = std::max (w.last, 0.0);
            return w;
        }
        constexpr double kShortestLoop = 1.0e-3;   // beats: a shorter loop (or one that is not a number) is not trusted

        /** A callback that missed the data lock adds its own length (counted on the miss path, no lock needed).
            Internal does not move for it; Host is compared with it at the next callback that runs. */
        inline void missed (Clocked& s, int blockSamples) { s.missedSamples += blockSamples; }

        BlockClock choose (Clocked& s, const Host& h, int blockSamples)
        {
            BlockClock b;
            const bool follow = h.playing && h.hasPosition;
            b.clock = s.offline ? Clock::offline : follow ? Clock::host : s.ownPlay ? Clock::internal : Clock::none;
            if (b.clock == Clock::host || b.clock == Clock::offline)
            {
                b.start = h.ppq;
                if (s.clock != b.clock) b.change = Change::liveStarted;
                else if (! validTempo (h.bpm) || ! validTempo (s.lastBpm))
                    b.change = Change::unclassified;   // no tempo at one end: the elapsed beats are unknown, and are never guessed
                else
                {
                    // The beats that should have passed: the missed callbacks' own samples, at a tempo between the
                    // last callback's and this one's (one change during the gap is allowed for; an excursion
                    // outside both is not, and ends a take, kept)
                    const double seconds = (double) s.missedSamples / kModelRate;
                    const double lo = s.lastEnd + seconds * std::min (s.lastBpm, h.bpm) / 60.0;
                    const double hi = s.lastEnd + seconds * std::max (s.lastBpm, h.bpm) / 60.0;
                    constexpr double tol = 1.0e-6;
                    const double length = h.loopEnd - h.loopStart;
                    const bool sameLoop = h.looping && s.lastLooping && std::isfinite (h.loopStart) && std::isfinite (h.loopEnd) && length >= kShortestLoop
                                          && same (h.loopStart, s.lastLoopStart) && same (h.loopEnd, s.lastLoopEnd);
                    // Wraps are looked for only with the same, valid loop at both ends and Live inside it now.
                    const bool inLoop = sameLoop && h.ppq >= h.loopStart - tol && h.ppq < h.loopEnd + tol;
                    const auto fit = wrapCountsThatFit (lo, hi, h.ppq, inLoop ? length : 0.0, h.loopEnd, tol);
                    // Exactly one count fits: that is what happened. None: a seek (also when Live's loop changed
                    // or went: a wrap can't then be told from a seek). More than one (a tempo change in a gap
                    // over a short loop, "none" included): how far the take got is unknown, and is not guessed.
                    if (fit.last < fit.first) b.change = Change::seek;
                    else if (fit.last > fit.first || fit.first > 1.0e15) b.change = Change::unclassified;
                    else if (fit.first > 0.0) { b.change = Change::wrap; b.wraps = (int64_t) fit.first; }
                    else b.change = s.missedSamples > 0 ? Change::gap : Change::none;
                }
            }
            else
            {
                if (s.clock == Clock::host) { b.change = Change::liveStopped; s.ownPlay = false; b.clock = Clock::none; }   // Live's Stop stops SliceLab
                b.start = s.own;
            }
            // a take lives on the clock it started on, and only a loop's wrap may move its bars
            if (s.take != Take::idle)
            {
                if (b.clock != s.takeClock || b.change == Change::seek || b.change == Change::unclassified || b.change == Change::liveStarted)
                {
                    s.take = Take::idle;   // ends, kept (or cancelled if it was waiting)
                    ++s.takesEnded;
                }
                else if (b.change == Change::wrap) s.takeShift += (double) b.wraps * (h.loopEnd - h.loopStart);
            }
            if (b.clock == Clock::host && s.clock != Clock::host) s.ownPlay = false;   // Live took over: its Stop will stop SliceLab
            s.clock = b.clock;
            s.missedSamples = 0;
            if (b.clock == Clock::host || b.clock == Clock::offline)
            {
                s.lastBpm = h.bpm;
                s.lastEnd = b.start + (validTempo (h.bpm) ? blockSamples / kModelRate * h.bpm / 60.0 : 0.0);
                s.lastLooping = h.looping;
                s.lastLoopStart = h.loopStart;
                s.lastLoopEnd = h.loopEnd;
            }
            else if (b.clock == Clock::internal) s.own = b.start + blockSamples / kModelRate * 2.0;   // SliceLab's own clock, at 120 BPM here
            return b;
        }
    }

    const char* phaseName (model::Phase p)
    {
        switch (p)
        {
            case model::Phase::requested:  return "requested";
            case model::Phase::accepted:   return "accepted";
            case model::Phase::effective:  return "effective";
            case model::Phase::finished:   return "finished";
            case model::Phase::cancelled:  return "cancelled";
            case model::Phase::superseded: return "superseded";
            case model::Phase::unknown:    return "unknown";
        }
        return "";
    }

    void proposedRules()
    {
        using namespace model;
        std::cout << "\nTransport: the rules proposed for 2.2-2.4, as a model (design for review; no production code)\n";
        const double block = kBeatsPerBlock;

        // Rec armed for the next bar, then Click, then sampling: each confirmed by itself.
        {
            Transport t;
            Audio a;
            const Id play = t.play (a);
            for (int i = 0; i < 50; ++i) callback (a, t.desired, block);   // playing, about beat 1.07
            const Id rec = t.rec (a);
            t.look (a);
            CHECK (t.phase (rec, recordPart) == Phase::requested, "model: Rec while playing is requested until a callback reads it");
            callback (a, t.desired, block);
            t.look (a);
            CHECK (t.phase (rec, recordPart) == Phase::accepted && a.take == Take::waiting && near (a.takeStart, 4.0),
                   "model: the next callback accepts it: armed for the bar line at beat 4, not yet recording");
            const Id click = t.toggleClick (a);
            const Id sampling = t.sample (a, true);
            callback (a, t.desired, block);
            t.look (a);
            CHECK (t.phase (click, clickPart) == Phase::effective && t.phase (sampling, samplingPart) == Phase::effective && ! a.click && a.sampling,
                   "model: Click and sampling, asked for later, are both in effect one callback on");
            CHECK (t.phase (rec, recordPart) == Phase::accepted && a.take == Take::waiting,
                   "model: and Rec is still only accepted: their confirmation says nothing about it");
            Id newestConfirmed = 0;
            for (const auto& p : a.part) newestConfirmed = juce::jmax (newestConfirmed, p.effective);
            CHECK (newestConfirmed == sampling && newestConfirmed > rec && a.part[recordPart].effective != rec,
                   "model: a single 'everything up to operation N is done' number would now call Rec done; one answer a part doesn't");
            int callbacks = 0;
            while (a.take != Take::recording && callbacks < 1000) { callback (a, t.desired, block); ++callbacks; }
            t.look (a);
            CHECK (t.phase (rec, recordPart) == Phase::effective && a.beat >= 4.0 && a.beat - block < 4.0 && callbacks > 100,
                   "model: Rec takes effect in the callback that holds its downbeat, " + juce::String (callbacks) + " callbacks later");
            CHECK (t.phase (play, runPart) == Phase::effective, "model: Play has been in effect throughout");
            const Id stop = t.stop (a);
            callback (a, t.desired, block);
            t.look (a);
            CHECK (t.phase (rec, recordPart) == Phase::finished && t.phase (sampling, samplingPart) == Phase::finished && t.outcome (stop).phase == Phase::effective
                   && ! t.outcome (stop).partly && a.take == Take::idle && ! a.playing && ! a.sampling,
                   "model: Stop is one operation on playback, the take and sampling (D16): the take and the sampling are finished, kept");
        }

        // R5: Stop, then Play before the next callback, with a take recording and sampling on.
        {
            Transport t;
            Audio a;
            t.play (a);
            callback (a, t.desired, block);
            const Id rec = t.rec (a);
            const Id sampling = t.sample (a, true);
            while (a.take != Take::recording) callback (a, t.desired, block);
            const Id stop = t.stop (a);
            const Id play = t.play (a);
            callback (a, t.desired, block);
            callback (a, t.desired, block);
            t.look (a);
            CHECK (t.phase (stop, runPart) == Phase::superseded && t.phase (stop, recordPart) == Phase::effective && t.phase (stop, samplingPart) == Phase::effective,
                   "model (R5): Stop then Play before a callback: Stop's playback part is superseded by Play, its take and sampling parts took effect");
            CHECK (t.outcome (stop).phase == Phase::effective && t.outcome (stop).partly,
                   "model (R5): so Stop is reported as having taken effect, partly superseded; the first version called it superseded");
            CHECK (t.phase (rec, recordPart) == Phase::finished && t.phase (sampling, samplingPart) == Phase::finished && t.phase (play, runPart) == Phase::effective && a.playing && a.take == Take::idle && ! a.sampling,
                   "model (R5): the take and the sampling are finished (kept), and Play is in effect");
        }

        // Rec then Stop: before any callback, with one callback between, during the count-in, and with a
        // callback in flight when Stop is published.
        for (const int between : { 0, 1, 90 })
        {
            Transport t;
            Audio a;
            const Id rec = t.rec (a);
            bool everTake = false;
            for (int i = 0; i < between; ++i) { callback (a, t.desired, block); everTake = everTake || a.take != Take::idle; }
            const Id stop = t.stop (a);
            callback (a, t.desired, block);
            t.look (a);
            const juce::String when (between == 0 ? "no callback between" : juce::String (between) + " callback" + (between > 1 ? "s" : "") + " between");
            CHECK (a.take == Take::idle && ! a.playing && t.phase (stop, runPart) == Phase::effective,
                   "model: Rec from a stop, then Stop, " + when + ": nothing records or plays");
            const auto expected = between == 0 ? Phase::superseded : Phase::cancelled;
            CHECK (t.outcome (rec).phase == expected && t.phase (rec, recordPart) == expected
                   && t.phase (rec, runPart) == (between == 0 ? Phase::superseded : Phase::finished) && everTake == (between > 0),
                   "model: " + when + ": Rec is " + phaseName (expected)
                   + (between == 0 ? " on both its parts (the audio thread never saw it)" : " (it was counting in); its playback part had started, and is finished"));
            t.play (a);
            callback (a, t.desired, block);
            CHECK (a.playing && near (a.beat, block) && a.take == Take::idle,
                   "model: Play after it starts at the pattern's first step: there is no flag for a count-in to be left in (J28)");
        }
        {
            // a callback reads Rec's request, Stop is published while it runs, then it publishes
            Transport t;
            Audio published, working;
            const Id rec = t.rec (published);
            working = published;
            const Desired readAtStart = t.desired;          // the callback starts
            const Id stop = t.stop (published);              // Stop while it runs
            t.look (published);
            CHECK (t.phase (rec, recordPart) == Phase::requested, "model (R5): Rec, then Stop while a callback holding Rec's request runs: Rec's fate is not yet known (requested, not superseded)");
            callback (working, readAtStart, block);
            published = working;                             // it publishes: it accepted Rec
            t.look (published);
            CHECK (t.phase (rec, recordPart) == Phase::accepted && t.phase (stop, runPart) == Phase::requested,
                   "model (R5): that callback accepted Rec (counting in); Stop is still requested");
            callback (published, t.desired, block);
            t.look (published);
            CHECK (t.phase (rec, recordPart) == Phase::cancelled && t.phase (stop, recordPart) == Phase::effective && published.take == Take::idle && ! published.playing,
                   "model (R5): the next callback reads Stop: Rec is cancelled, not superseded, and nothing records or plays");
        }
        // Stop then Rec stands; Rec, Rec again before a callback records nothing.
        {
            Transport t;
            Audio a;
            t.play (a);
            callback (a, t.desired, block);
            t.stop (a);
            const Id rec = t.rec (a);
            callback (a, t.desired, block);
            t.look (a);
            CHECK (t.phase (rec, recordPart) == Phase::accepted && a.take == Take::waiting && near (a.beat, -4.0 + block),
                   "model: Stop then Rec with no callback between: the order is kept, and Rec counts in from a stop");
            Transport u;
            Audio b;
            const Id first = u.rec (b);
            const Id again = u.rec (b);
            callback (b, u.desired, block);
            u.look (b);
            CHECK (u.outcome (first).phase == Phase::superseded && u.phase (again, recordPart) == Phase::effective && b.take == Take::idle && ! b.playing,
                   "model: Rec and Rec again with no callback between: no take ever exists, and nothing starts playing");
        }
        // R5: the downbeat races a second Rec. The command sees the take waiting and decides "cancel"; the
        // callback in flight crosses the downbeat. The audio thread's answer stands: finished, kept.
        for (const bool race : { false, true })
        {
            Transport t;
            Audio published, working;
            const Id first = t.rec (published);
            while (true)
            {
                Audio probe = published;
                callback (probe, t.desired, block);
                if (probe.take == Take::recording) break;     // the next callback would hold the downbeat
                published = probe;
            }
            working = published;
            const Desired readAtStart = t.desired;
            if (! race) { callback (working, readAtStart, block); published = working; }   // no race: it has published before Rec again
            const Id again = t.rec (published);              // Rec again
            if (race) { callback (working, readAtStart, block); published = working; }      // race: the downbeat is published after
            callback (published, t.desired, block);
            t.look (published);
            CHECK (t.phase (first, recordPart) == Phase::finished && published.take == Take::idle,
                   juce::String ("model (R5): Rec, then Rec again ") + (race ? "while the callback holding the downbeat runs: it saw 'waiting' and asked to cancel, but the take had begun: finished, kept, not cancelled"
                                                                             : "after the downbeat was published: the take finishes, kept"));
            CHECK (t.phase (again, recordPart) == Phase::effective && published.playing == ! race,
                   juce::String (race ? "model (R5): (decided as a cancel, the second Rec also stops playback, since Rec started it: agreed by the owner, N2)"
                                      : "model (R5): (decided as a finish, playback carries on)"));
        }
        {
            // a take that finishes by itself: its operation ends, finished; Rec again then starts a new take
            Transport t;
            Audio a;
            const Id rec = t.rec (a);
            int n = 0;
            while (n < 2000 && ! (a.take == Take::idle && a.beat > kTakeBeats)) { callback (a, t.desired, block); ++n; }
            t.look (a);
            CHECK (t.phase (rec, recordPart) == Phase::finished && t.phase (rec, runPart) == Phase::effective && a.playing && ! t.desired.record,
                   "model: a take that reaches its length finishes by itself (finished, kept); its playback carries on, and the request no longer counts it");
            const Id next = t.rec (a);
            callback (a, t.desired, block);
            t.look (a);
            CHECK (t.phase (next, recordPart) == Phase::accepted && a.take == Take::waiting, "model: Rec after it arms a new take");
        }

        // R8, and finding C of the 2.2a review: ids. 64-bit, never 0, never given twice in a transport's lifetime.
        {
            // the counterexample that makes any reuse fatal: an id reused for a cancellation while the take it cancels still holds it
            Transport u;
            Audio b;
            const Id rec = u.rec (b);
            callback (b, u.desired, block);
            u.look (b);
            u.forcedNext = rec;                              // reuse the accepted Rec's id, as a counter set back could
            u.stop (b);
            for (int i = 0; i < 300; ++i) callback (b, u.desired, block);
            CHECK (b.take != Take::idle,
                   "model (R8), counterexample: a Stop given the id of the Rec it stops is never read as new, so the take carries on (the reason ids are never reused)");
            Transport v ((Id) 1 << 40);
            Audio c;
            const Id rec2 = v.rec (c);
            callback (c, v.desired, block);
            v.look (c);
            const Id stop2 = v.stop (c);
            callback (c, v.desired, block);
            v.look (c);
            CHECK (stop2 > rec2 && rec2 > ((Id) 1 << 40) && c.take == Take::idle && v.phase (rec2, recordPart) == Phase::cancelled,
                   "model (R8): ids only go up (here past 2^40: nothing is cut to 32 bits): Stop gets a new id, and the take is cancelled");
        }
        // Finding C: a callback in flight holds an id that the table has dropped. The first Click toggle is read by
        // a callback that then stalls; 65 more toggles push it out of the table as unknown; nothing on the message
        // thread holds its id any more. First with the id given again (what "never reused while held" allowed once
        // the counter came round), then by the rule as it now is.
        for (const bool reuse : { true, false })
        {
            Transport t;
            Audio published, working;
            const Id first = t.toggleClick (published);
            working = published;
            const Desired readAtStart = t.desired;           // the callback starts, holding `first`, and stalls
            Id newest = first;
            for (int i = 0; i < 65; ++i) newest = t.toggleClick (published);
            bool toldUnknown = false;
            for (const auto& [id, part, ph] : t.told) toldUnknown = toldUnknown || (id == first && part == clickPart && ph == Phase::unknown);
            const bool dropped = t.find (first) == nullptr && t.evicted > 0 && toldUnknown;
            if (reuse) t.forcedNext = first;                 // the old rule, with the counter come round: `first` is held nowhere, so it is free
            const Id again = t.toggleClick (published);
            const uint64_t asked = t.desired.seq;            // the publication that carries `again`
            callback (working, readAtStart, block);          // the stalled callback finishes: it accepted `first`
            published = working;
            t.look (published);
            const bool noCallbackReadIt = published.readSeq < asked;
            if (reuse)
                CHECK (dropped && again == first && noCallbackReadIt && t.phase (again, clickPart) == Phase::effective,
                       "model (finding C), counterexample: an operation dropped from the table as unknown while a callback in flight holds its id; the id given again; "
                       "that callback's late answer makes the new operation 'effective' though no callback has read it");
            else
            {
                CHECK (dropped && again != first && again > newest && noCallbackReadIt && t.phase (again, clickPart) == Phase::requested,
                       "model (finding C): by the rule as it is now the id is never given again: the late answer names an id no operation has, and the new one stays requested");
                callback (published, t.desired, block);
                t.look (published);
                CHECK (published.readSeq == asked && t.phase (again, clickPart) == Phase::effective && t.mostOps <= Transport::kMaxOps + 1,
                       "model (finding C): it takes effect only when a callback has read it; the table never held more than its 64 and the one being put in");
            }
        }
        // Running out of ids (it cannot happen: 2^64 commands), defined all the same.
        {
            Transport t (Transport::kLastId - 4);
            Audio a;
            const Id play = t.play (a);
            const Id rec = t.rec (a);
            const Id click = t.toggleClick (a);
            callback (a, t.desired, block);
            const auto before = t.desired;
            const Id refusedClick = t.toggleClick (a);
            const Id refusedSampling = t.sample (a, true);
            const Id refusedRec = t.rec (a);
            CHECK (play == Transport::kLastId - 3 && rec == play + 1 && click == rec + 1 && refusedClick == 0 && refusedSampling == 0 && refusedRec == 0 && t.refused == 3
                   && t.desired.seq == before.seq && t.desired.click == before.click && t.desired.record && ! t.desired.sampling && t.desired.id == before.id,
                   "model (finding C): with one id left, every command but Stop is refused, counted, and changes nothing in the request");
            const Id stop = t.stop (a);
            callback (a, t.desired, block);
            t.look (a);
            CHECK (stop == Transport::kLastId && ! a.playing && a.take == Take::idle && t.phase (stop, runPart) == Phase::effective,
                   "model (finding C): the last id is kept for Stop, which still stops everything");
            const Id playAfter = t.play (a), stopAfter = t.stop (a);
            callback (a, t.desired, block);
            CHECK (playAfter == 0 && stopAfter == 0 && t.refused == 5 && ! a.playing && ! t.desired.playing && t.last == Transport::kLastId,
                   "model (finding C): after it nothing can start, no id is 0 and none comes round again: stopped until the processor is made anew");
        }

        // Any order of commands, callbacks (reading the request at their start, publishing at their end,
        // with commands landing in between, also between a command's look and its publication) and looks.
        // A reference history written by the callbacks checks every part of every operation at every
        // look, not only at the end. Operation ids start above 32 bits.
        struct RandomResult { int phantom = 0, stale = 0, wrong = 0, compared = 0, operations = 0, superseded = 0, partly = 0, finishedByItself = 0;
                              uint64_t overflow = 0, mostPushes = 0, evicted = 0; size_t mostOps = 0; };
        auto randomRuns = [] (bool looks, uint32_t seed)
        {
            RandomResult res;
            juce::Random random ((juce::int64) seed);
            for (int run = 0; run < 400; ++run)
            {
                Transport t ((Id) 1 << 40);
                Audio published, working;
                Desired readAtStart;
                History workingHistory, publishedHistory;
                bool inCallback = false;
                std::vector<Id> all;
                std::array<uint64_t, numParts> pushesAtLook {};
                auto note = [&] (Id id) { if (id != 0) all.push_back (id); };
                auto finish = [&]
                {
                    callback (working, readAtStart, 1.5, &workingHistory);
                    if (working.take != Take::idle && ! readAtStart.record) ++res.phantom;
                    if (working.playing && working.beat < 0.0 && ! (readAtStart.record && readAtStart.fromStop)) ++res.stale;
                    published = working;
                    publishedHistory = workingHistory;
                    inCallback = false;
                };
                auto boundary = [&]
                {
                    if (inCallback) finish();
                    else { working = published; readAtStart = t.desired; inCallback = true; }
                };
                // the oracle: what each part's phase must be, from the history as published
                auto expected = [&] (Id id, int part) -> Phase
                {
                    const auto f = publishedHistory.get (id, part);
                    if (f.ended) return f.effective ? Phase::finished : Phase::cancelled;
                    if (f.accepted) return f.effective ? Phase::effective : Phase::accepted;
                    const auto* op = t.find (id);
                    if (t.desired.id[(size_t) part] == id) return Phase::requested;
                    return op->replacedAt[(size_t) part] != 0 && published.readSeq >= op->replacedAt[(size_t) part] ? Phase::superseded : Phase::requested;
                };
                auto compareAll = [&]
                {
                    for (int k = 0; k < numParts; ++k)
                    {
                        res.mostPushes = juce::jmax (res.mostPushes, published.part[(size_t) k].pushes - pushesAtLook[(size_t) k]);
                        pushesAtLook[(size_t) k] = published.part[(size_t) k].pushes;
                    }
                    for (const auto& op : t.ops)
                        for (int k = 0; k < numParts; ++k)
                            if (((op.mask >> k) & 1) != 0) { ++res.compared; if (t.phase (op.id, k) != expected (op.id, k)) ++res.wrong; }
                };
                auto lookAndCompare = [&] { t.look (published); if (looks) compareAll(); };
                for (int step = 0; step < 160; ++step)
                {
                    const int what = random.nextInt (11);
                    if (what <= 5)
                    {
                        // a command: it looks, then maybe a callback starts or ends before it publishes
                        if (looks) lookAndCompare();
                        if (random.nextInt (3) == 0) boundary();
                        switch (what)
                        {
                            case 0: note (t.play (published, false)); break;
                            case 1: note (t.stop (published, false)); break;
                            case 2: case 3: note (t.rec (published, false)); break;
                            case 4: note (t.toggleClick (published, false)); break;
                            default: note (t.sample (published, random.nextBool(), false)); break;
                        }
                    }
                    else if (what == 6) { if (looks) lookAndCompare(); }
                    else boundary();
                }
                if (inCallback) finish();
                for (int i = 0; i < 2; ++i) { working = published; readAtStart = t.desired; finish(); }
                t.look (published);
                compareAll();
                // operations that left the table were handed back with their final outcome: check those too
                for (const auto& [id, part, ph] : t.told)
                {
                    // final when handed back, so the history can't have changed it since: ended, or never accepted (superseded)
                    const auto f = publishedHistory.get (id, part);
                    const Phase truth = f.ended ? (f.effective ? Phase::finished : Phase::cancelled) : f.accepted ? Phase::unknown : Phase::superseded;
                    ++res.compared;
                    if (ph != truth) ++res.wrong;
                }
                for (const auto id : all)
                {
                    ++res.operations;
                    if (t.find (id) != nullptr)
                    {
                        const auto o = t.outcome (id);
                        res.superseded += o.phase == Phase::superseded ? 1 : 0;
                        res.partly += o.partly ? 1 : 0;
                    }
                }
                for (const auto& [key, f] : publishedHistory.facts) res.finishedByItself += (key.second == recordPart && f.ended && f.effective) ? 1 : 0;
                res.overflow += t.overflow;
                res.evicted += t.evicted;
                res.mostOps = juce::jmax (res.mostOps, t.mostOps);
            }
            return res;
        };
        {
            const auto r = randomRuns (true, 20261218);
            CHECK (r.phantom == 0, "model: 400 random orders of commands and callbacks: a take exists only while the request a callback read asks for one");
            CHECK (r.stale == 0, "model: and a count-in runs only for the take that asked for it");
            CHECK (r.wrong == 0 && r.compared > 50000 && r.operations > 20000 && r.superseded > 1000 && r.partly > 100,
                   "model (R8): every part of every operation, at every look, matches the reference history written by the callbacks: "
                   + juce::String (r.compared) + " comparisons over " + juce::String (r.operations) + " operations (" + juce::String (r.superseded)
                   + " superseded, " + juce::String (r.partly) + " partly), ids above 32 bits");
            CHECK (r.overflow == 0 && r.mostPushes <= 4,
                   "model (R5): the ended history of 4 a part was never outrun: at most " + juce::String ((juce::int64) r.mostPushes)
                   + " operations left a part between two looks (the bound is 4: see the plan)");
            CHECK (r.evicted == 0 && r.mostOps <= Transport::kMaxOps + 1,
                   "model (R8): the operation table stayed bounded (at most " + juce::String ((int) r.mostOps) + " entries) with nothing evicted unsettled");
            note ("model: " + juce::String (r.finishedByItself) + " takes finished by themselves at their length in the random runs");
        }
        {
            // the counterexample to the look rule: commands that don't look let operations leave unseen
            const auto r = randomRuns (false, 20261218);
            CHECK (r.overflow > 0 || r.wrong > 0,
                   "model (R5), counterexample: with commands that don't look first, operations leave the ended history unseen ("
                   + juce::String ((juce::int64) r.overflow) + " lost, " + juce::String (r.wrong) + " wrong at the end): the rule is needed");
        }

        //==========================================================================
        // The clock.
        const int kSize = kBlock;
        const double blockBeats120 = kSize / kModelRate * 2.0;
        {
            Clocked s;
            Host h;
            s.ownPlay = true;
            for (int i = 0; i < 30; ++i) choose (s, h, kSize);
            s.take = Take::recording; s.takeClock = Clock::internal;
            h.playing = true; h.ppq = 100.0;
            auto b = choose (s, h, kSize);
            CHECK (b.clock == Clock::host && b.change == Change::liveStarted && s.take == Take::idle && s.takesEnded == 1,
                   "model: Live starts during a take on SliceLab's clock: Live is the clock from that callback, and the take ends (kept) instead of moving (D19)");
            h.ppq += blockBeats120;
            h.playing = false;
            b = choose (s, h, kSize);
            CHECK (b.clock == Clock::none && b.change == Change::liveStopped, "model: Live stops: SliceLab stops; its own Play was given up when Live took over");
        }
        // under Live: a gap, a loop's wrap and a seek are three different things
        auto liveAt = [] (double ppq, bool looping = true) { Host x; x.playing = true; x.ppq = ppq; x.looping = looping; x.loopStart = 32.0; x.loopEnd = 40.0; return x; };
        auto startTake = [] (Clocked& u) { u.take = Take::recording; u.takeClock = Clock::host; };
        auto ranBlock = [] (Clocked& u, Host& live, int size)
        {
            const auto b = choose (u, live, size);
            live.ppq += validTempo (live.bpm) ? size / kModelRate * live.bpm / 60.0 : 0.0;
            if (live.looping && live.ppq >= live.loopEnd) live.ppq -= live.loopEnd - live.loopStart;
            return b;
        };
        auto missedBlock = [] (Clocked& u, Host& live, int size)
        {
            missed (u, size);
            live.ppq += validTempo (live.bpm) ? size / kModelRate * live.bpm / 60.0 : 0.0;
            if (live.looping && live.ppq >= live.loopEnd) live.ppq -= live.loopEnd - live.loopStart;
        };
        {
            Clocked u;
            Host live = liveAt (32.0);
            ranBlock (u, live, kSize);
            startTake (u);
            for (int i = 0; i < 10; ++i) ranBlock (u, live, kSize);
            for (int i = 0; i < 50; ++i) missedBlock (u, live, kSize);
            auto b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::gap && u.take == Take::recording && near (u.takeShift, 0.0),
                   "model: 50 missed callbacks under Live: a gap, not a jump. The take stays on Live's bar lines");
            while (true) { const double before = live.ppq; b = ranBlock (u, live, kSize); if (live.ppq < before) break; }
            b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::wrap && b.wraps == 1 && u.take == Take::recording && near (u.takeShift, 8.0, 1.0e-6),
                   "model: Live's loop wraps: the take carries on, counting its own beats (the loop's 8 added)");
            live.ppq += 3.3;
            b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::seek && u.take == Take::idle && u.takesEnded == 1,
                   "model: Live seeks: the take ends (kept) instead of being slid off Live's bar lines");
            live.hasPosition = false;
            b = ranBlock (u, live, kSize);
            CHECK (b.clock == Clock::none && b.change == Change::liveStopped, "model: Live's position goes missing: as Live stopping");
            live.hasPosition = true;
            b = ranBlock (u, live, kSize);
            CHECK (b.clock == Clock::host && b.change == Change::liveStarted && u.take == Take::idle, "model: it comes back: as Live starting; the ended take is not started again");
        }
        {
            // R6's counterexample: 512 samples, a missed 128, then 512, at 120 BPM and 48 kHz
            Clocked u;
            Host live = liveAt (32.0, false);
            ranBlock (u, live, 512);
            startTake (u);
            ranBlock (u, live, 512);
            missedBlock (u, live, 128);
            const double firstRule = u.lastEnd + 1 * (512 / kModelRate * 2.0);   // the first model: misses times the current block
            const auto b = ranBlock (u, live, 512);
            CHECK (std::abs (live.ppq - 512 / kModelRate * 2.0 - firstRule) > 0.01,
                   "model (R6), counterexample: the first model's rule (missed callbacks times the current block) is 0.016 beats out after a missed 128-sample callback, past its 0.01 threshold: a false seek that ended the take");
            CHECK (b.change == Change::gap && u.take == Take::recording, "model (R6): counting the missed callback's own 128 samples, it is a gap, and the take carries on");
        }
        {
            // a tempo change during a gap: between the two tempos it is a gap; outside both it is not
            Clocked u;
            Host live = liveAt (32.0, false);
            ranBlock (u, live, kSize);
            startTake (u);
            ranBlock (u, live, kSize);
            for (int i = 0; i < 4; ++i) missedBlock (u, live, kSize);
            live.bpm = 132.0;
            for (int i = 0; i < 4; ++i) missedBlock (u, live, kSize);
            auto b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::gap && u.take == Take::recording, "model (R6): a tempo change from 120 to 132 inside an 8-callback gap: a gap; the take carries on");
            for (int i = 0; i < 4; ++i) missedBlock (u, live, kSize);
            live.bpm = 180.0;
            for (int i = 0; i < 4; ++i) missedBlock (u, live, kSize);
            live.bpm = 132.0;
            b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::seek && u.take == Take::idle,
                   "model (R6): a tempo excursion inside a gap (132, 180, back to 132) is outside both ends' tempos: not provable as a gap, so the take ends, kept (provisional)");
        }
        {
            // several wraps inside one gap; a loop that changed or went during it
            Clocked u;
            Host live = liveAt (33.0);
            ranBlock (u, live, kSize);
            startTake (u);
            ranBlock (u, live, kSize);
            for (int i = 0; i < 1000; ++i) missedBlock (u, live, kSize);   // 21.3 beats over an 8-beat loop
            auto b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::wrap && b.wraps == 2 && u.take == Take::recording && near (u.takeShift, 16.0, 1.0e-6),
                   "model (R6): a 1,000-callback gap over an 8-beat loop: two wraps, told exactly; the take carries on (16 beats added)");
            for (int i = 0; i < 400; ++i) missedBlock (u, live, kSize);
            live.loopEnd = 44.0;   // Live's loop moved during the gap
            b = ranBlock (u, live, kSize);
            const bool ended = u.take == Take::idle;
            CHECK (b.change == Change::seek && ended, "model (R6): Live's loop changed during a gap: a wrap can't be proved, so it counts as a seek and the take ends, kept (provisional)");
            Clocked w;
            Host plain = liveAt (39.9, false);
            ranBlock (w, plain, kSize);
            startTake (w);
            plain.ppq = w.lastEnd - 8.0;   // where an 8-beat loop would have wrapped it, with no loop reported
            b = ranBlock (w, plain, kSize);
            CHECK (b.change == Change::seek && w.take == Take::idle,
                   "model (R6): with no loop reported, a wrap looks like a seek and ends the take, kept (the provisional fallback, pending real Live)");
        }
        {
            // a long gap with a tempo change over a short loop: more than one count of wraps fits
            Clocked u;
            Host live = liveAt (32.5);
            live.loopEnd = 33.0;   // a one-beat loop
            ranBlock (u, live, kSize);
            startTake (u);
            ranBlock (u, live, kSize);
            for (int i = 0; i < 300; ++i) missedBlock (u, live, kSize);
            live.bpm = 160.0;
            for (int i = 0; i < 300; ++i) missedBlock (u, live, kSize);
            const auto b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::unclassified && u.take == Take::idle,
                   "model (R6): a long gap with a tempo change over a one-beat loop: several counts of wraps fit, so how far the take got is not guessed: unclassified, the take ends, kept");
        }
        // Finding B of the 2.2a review: both cases reproduced against the first rule (which called the first a
        // gap and the second 64 wraps, and let the take carry on). A recording take on Live's clock, a loop
        // from beat 0 to 1 at both ends, the last callback ending at beat 0 at 60 BPM, Live now at beat 0.25.
        struct Ambiguous { int64_t missedSamples; double bpmNow; int64_t fewest; const char* what; };
        for (const auto& x : { Ambiguous { 12000, 300.0, 0, "12,000 samples missed, now 300 BPM: no wrap (60 BPM throughout) and one wrap (300 BPM throughout) both fit" },
                               Ambiguous { 3084000, 60.0 * 65.25 / 64.25, 64, "3,084,000 samples missed, tempo up by 1 part in 64: 64 wraps and 65 both fit" } })
        {
            Clocked u;
            u.clock = Clock::host;
            u.lastEnd = 0.0; u.lastBpm = 60.0;
            u.lastLooping = true; u.lastLoopStart = 0.0; u.lastLoopEnd = 1.0;
            u.take = Take::recording; u.takeClock = Clock::host;
            u.missedSamples = x.missedSamples;
            Host live;
            live.playing = true; live.looping = true; live.loopStart = 0.0; live.loopEnd = 1.0;
            live.ppq = 0.25; live.bpm = x.bpmNow;
            const double seconds = (double) x.missedSamples / kModelRate;
            const double lo = seconds * 60.0 / 60.0, hi = seconds * x.bpmNow / 60.0;
            // counted here one by one, apart from the model's own arithmetic: the counts k with lo - k <= 0.25 <= hi - k
            int fitting = 0; int64_t fewest = -1;
            for (int64_t k = 0; k <= 200; ++k)
                if (0.25 >= lo - (double) k - 1.0e-6 && 0.25 <= hi - (double) k + 1.0e-6) { ++fitting; if (fewest < 0) fewest = k; }
            const auto b = choose (u, live, kSize);
            CHECK (fitting == 2 && fewest == x.fewest, juce::String ("model (finding B): ") + x.what + " (counted one by one: " + juce::String (fitting) + " counts fit, from " + juce::String (fewest) + ")");
            CHECK (b.change == Change::unclassified && b.wraps == 0, "model (finding B): so it is unclassified: no count of wraps is reported");
            CHECK (u.take == Take::idle && u.takesEnded == 1, "model (finding B): the take ends, kept, instead of carrying on at a guessed position");
            CHECK (near (u.takeShift, 0.0), "model (finding B): and its time was not moved by any guessed number of loops");
        }
        {
            // the same two gaps at one tempo throughout: exactly one count fits, and it is told, however many
            for (const int64_t wrapsExpected : { (int64_t) 0, (int64_t) 64, (int64_t) 65, (int64_t) 1000000 })
            {
                Clocked u;
                u.clock = Clock::host;
                u.lastEnd = 0.0; u.lastBpm = 60.0;
                u.lastLooping = true; u.lastLoopStart = 0.0; u.lastLoopEnd = 1.0;
                u.take = Take::recording; u.takeClock = Clock::host;
                u.missedSamples = (int64_t) ((0.25 + (double) wrapsExpected) * kModelRate);   // 60 BPM: a beat a second
                Host live;
                live.playing = true; live.looping = true; live.loopStart = 0.0; live.loopEnd = 1.0;
                live.ppq = 0.25; live.bpm = 60.0;
                const auto b = choose (u, live, kSize);
                const bool right = wrapsExpected == 0 ? b.change == Change::gap && b.wraps == 0 : b.change == Change::wrap && b.wraps == wrapsExpected;
                CHECK (right && u.take == Take::recording && near (u.takeShift, (double) wrapsExpected, 1.0e-6),
                       "model (finding B): one tempo throughout, " + juce::String (wrapsExpected) + " wrap" + (wrapsExpected == 1 ? "" : "s")
                       + " of a one-beat loop in the gap: exactly one count fits, it is told without trying counts one by one, and the take carries on with its beats added");
            }
        }
        {
            // the range of counts against counting them one by one, over random gaps, tempos, loops and positions
            juce::Random random (20261218);
            int disagree = 0, none = 0, one = 0, several = 0;
            for (int i = 0; i < 200000; ++i)
            {
                const double length = 0.25 * (1 + random.nextInt (32));
                const double loopStart = 0.25 * random.nextInt (64), loopEnd = loopStart + length;
                const double lastEnd = loopStart + random.nextDouble() * length * 1.1;
                const double lo = lastEnd + random.nextDouble() * (random.nextBool() ? 2.0 : 80.0);
                const double hi = lo + (random.nextInt (3) == 0 ? 0.0 : random.nextDouble() * (random.nextBool() ? 0.5 : 6.0));
                double ppq = loopStart + random.nextDouble() * length;
                if (random.nextInt (3) != 0)
                {
                    // most of the time put Live where some count of wraps would put it, so every outcome is common
                    const double at = lo + random.nextDouble() * (hi - lo);
                    ppq = at - std::floor ((at - loopStart) / length) * length;
                    if (random.nextInt (4) == 0) ppq = at;   // or where no wrap would
                }
                const bool inLoop = ppq >= loopStart - 1.0e-6 && ppq < loopEnd + 1.0e-6;
                const auto fit = wrapCountsThatFit (lo, hi, ppq, inLoop ? length : 0.0, loopEnd, 1.0e-6);
                int counted = 0; int64_t first = -1;
                for (int64_t k = 0; k <= 400; ++k)
                {
                    const bool fits = ppq >= lo - (double) k * length - 1.0e-6 && ppq <= hi - (double) k * length + 1.0e-6;
                    const bool reachable = k == 0 || (inLoop && hi - (double) (k - 1) * length >= loopEnd - 1.0e-6);
                    if (fits && reachable) { ++counted; if (first < 0) first = k; }
                }
                const int ranged = fit.last < fit.first ? 0 : (int) (fit.last - fit.first) + 1;
                // (a position within a millionth of a beat of a limit can fall either side in the two ways of working it out)
                bool onAnEdge = false;
                for (int64_t k = 0; k <= 400 && ! onAnEdge; ++k)
                    for (const double limit : { lo - (double) k * length - 1.0e-6, hi - (double) k * length + 1.0e-6, loopEnd - 1.0e-6 + (double) (k - 1) * length - hi + ppq })
                        onAnEdge = std::abs (ppq - limit) < 1.0e-9;
                if (onAnEdge) continue;
                if (ranged != counted || (counted > 0 && (int64_t) fit.first != first)) ++disagree;
                ++(counted == 0 ? none : counted == 1 ? one : several);
            }
            CHECK (disagree == 0 && none > 1000 && one > 1000 && several > 1000,
                   "model (finding B): the counts of wraps that fit, found at once as a range, are the counts found by trying each from 0 to 400, in 200,000 random cases ("
                   + juce::String (none) + " with none: a seek; " + juce::String (one) + " with one; " + juce::String (several) + " with several: unclassified)");
        }
        {
            // a loop that is not a usable loop: no length, a NaN, or shorter than a thousandth of a beat
            int trusted = 0;
            for (const double end : { 0.0, std::numeric_limits<double>::quiet_NaN(), 0.0005, std::numeric_limits<double>::infinity() })
            {
                Clocked u;
                u.clock = Clock::host;
                u.lastEnd = 0.0; u.lastBpm = 60.0;
                u.lastLooping = true; u.lastLoopStart = 0.0; u.lastLoopEnd = end;
                u.take = Take::recording; u.takeClock = Clock::host;
                u.missedSamples = 48000;
                Host live;
                live.playing = true; live.looping = true; live.loopStart = 0.0; live.loopEnd = end;
                live.ppq = 0.0; live.bpm = 60.0;   // where a wrap of a tiny loop could have put it; a beat on from the last end if nothing wrapped
                const auto b = choose (u, live, kSize);
                trusted += (b.change == Change::wrap || u.take != Take::idle) ? 1 : 0;
            }
            CHECK (trusted == 0, "model (finding B): loop points that are no usable loop (no length, not a number, endless, under a thousandth of a beat) prove no wrap: a jump there is a seek, and the take ends, kept");
        }
        {
            // no tempo
            Clocked u;
            Host live = liveAt (32.0, false);
            live.bpm = 0.0;
            auto b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::liveStarted, "model (R6): Live starts with no tempo: Live is the clock");
            startTake (u);
            live.ppq += 0.1;
            b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::unclassified && u.take == Take::idle,
                   "model (R6): the next callback, still no tempo: unclassified (the elapsed beats are unknown and are not guessed); a take there would end, kept");
            live.bpm = std::numeric_limits<double>::quiet_NaN();
            ranBlock (u, live, kSize);
            live.bpm = 120.0;
            b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::unclassified, "model (R6): a valid tempo after an invalid one: still unclassified for that callback (no estimate across it)");
            b = ranBlock (u, live, kSize);
            CHECK (b.change == Change::none, "model (R6): then classified again from the next");
        }
        {
            // Internal stands still for a missed callback (kept on purpose); Host follows elapsed host time
            Clocked u;
            Host stopped;
            u.ownPlay = true;
            choose (u, stopped, kSize);
            const double own = u.own;
            for (int i = 0; i < 3; ++i) missed (u, kSize);
            const auto b = choose (u, stopped, kSize);
            CHECK (b.clock == Clock::internal && near (b.start, own), "model: on SliceLab's own clock a missed callback is not counted: the next starts where the last ended (as today)");
        }

        // random host behaviour: block sizes from 64 to 1,024, missed runs of any sizes, tempo changes (one
        // inside a gap at most), loops wrapping (several times in a gap), loop changes, seeks, missing
        // positions and missing tempo. The generator knows which moves were continuous.
        {
            juce::Random random (571);
            int jumps = 0, clockChanges = 0, twoClocks = 0, falseEnds = 0, takes = 0, continuousEnds = 0, wraps = 0, gaps = 0, ambiguous = 0;
            const int sizes[] = { 64, 128, 256, 512, 1024 };
            for (int runIndex = 0; runIndex < 300; ++runIndex)
            {
                Clocked c;
                Host x;
                x.looping = random.nextInt (4) != 0; x.loopStart = 16.0; x.loopEnd = 18.0;   // short loops, so wraps are frequent
                double takeEnd = 0.0;     // where the take's time had got to at the end of the last callback that ran
                double gapBeats = 0.0;    // the beats Live really moved during missed callbacks since then
                bool allowedEnd = false;  // something since the last callback that may end a take
                bool lastLooping = x.looping, wrappedSince = false;   // Live's loop at the last callback that ran; a wrap since
                bool lastTempo = true;                                // whether Live gave a valid tempo at the last callback that ran
                bool tempoChangedInGap = false;
                double lastLoopEnd = x.loopEnd;
                auto advance = [&] (int size)
                {
                    const double beats = validTempo (x.bpm) ? size / kModelRate * x.bpm / 60.0 : 0.0;
                    x.ppq += beats;
                    if (x.playing && x.looping && x.loopEnd > x.loopStart)
                        while (x.ppq >= x.loopEnd) { x.ppq -= x.loopEnd - x.loopStart; wrappedSince = true; }
                    return beats;
                };
                for (int i = 0; i < 400; ++i)
                {
                    const int what = random.nextInt (80);
                    if (what == 0) { x.playing = ! x.playing; allowedEnd = true; }
                    if (what == 1) { x.ppq = random.nextInt (64) * 0.37; allowedEnd = true; }   // a seek
                    if (what == 2) { x.hasPosition = ! x.hasPosition; allowedEnd = true; }
                    if (what == 3) c.ownPlay = ! c.ownPlay;
                    if ((what == 4 || (what >= 10 && what <= 12)) && x.playing)
                    {
                        // a run of missed callbacks, perhaps with one tempo change inside it
                        const int n = 1 + random.nextInt (random.nextBool() ? 4 : 800);
                        const int changeAt = random.nextBool() ? random.nextInt (n) : -1;
                        tempoChangedInGap = tempoChangedInGap || changeAt >= 0;
                        for (int m = 0; m < n; ++m)
                        {
                            if (m == changeAt) x.bpm = 90.0 + random.nextInt (80);
                            const int size = sizes[random.nextInt (5)];
                            missed (c, size);
                            gapBeats += advance (size);
                        }
                        ++gaps;
                    }
                    if (what == 5) x.bpm = 90.0 + random.nextInt (80);                          // a tempo change between callbacks
                    if (what == 6) { x.loopEnd = 17.0 + random.nextInt (3); }                   // the loop moves (only a wrap of it matters)
                    if (what == 7) { x.bpm = 0.0; allowedEnd = true; }                          // no tempo for a while
                    if (what == 8 && ! validTempo (x.bpm)) x.bpm = 120.0;
                    if (what == 9) { x.looping = ! x.looping; }
                    if (! validTempo (x.bpm) || ! lastTempo) allowedEnd = true;   // no tempo at either end
                    if (wrappedSince && (x.looping != lastLooping || ! same (x.loopEnd, lastLoopEnd))) allowedEnd = true;   // a wrap of a loop that has changed since
                    if (wrappedSince && tempoChangedInGap) allowedEnd = true;   // wraps during a tempo change: their count may not be provable
                    // (finding B) a range of tempos across a gap inside a loop: "no wrap" and "one wrap" can both fit
                    // though Live only played on. Counted here one by one, apart from the model's arithmetic.
                    if (c.clock == Clock::host && x.playing && x.hasPosition && x.looping && lastLooping && same (x.loopEnd, lastLoopEnd)
                        && validTempo (x.bpm) && validTempo (c.lastBpm) && c.missedSamples > 0)
                    {
                        const double seconds = (double) c.missedSamples / kModelRate, length = x.loopEnd - x.loopStart;
                        const double lo = c.lastEnd + seconds * std::min (c.lastBpm, x.bpm) / 60.0, hi = c.lastEnd + seconds * std::max (c.lastBpm, x.bpm) / 60.0;
                        int fitting = 0;
                        for (int k = 0; k <= 2000; ++k)
                            if (x.ppq >= lo - k * length - 1.0e-6 && x.ppq <= hi - k * length + 1.0e-6 && (k == 0 || hi - (k - 1) * length >= x.loopEnd - 1.0e-6)) ++fitting;
                        if (fitting > 1) { allowedEnd = true; ++ambiguous; }
                    }
                    const bool had = c.take != Take::idle;
                    const Clock wasClock = c.clock;
                    const int size = sizes[random.nextInt (5)];
                    const auto bc = choose (c, x, size);
                    wraps += bc.change == Change::wrap ? 1 : 0;
                    if (had && c.take != Take::idle)
                    {
                        if (bc.clock != c.takeClock) ++clockChanges;
                        const double now = bc.start + c.takeShift;
                        const double expected = takeEnd + (bc.clock == Clock::host ? gapBeats : 0.0);
                        if (std::abs (now - expected) > 1.0e-6) ++jumps;
                    }
                    if (had && c.take == Take::idle)
                    {
                        ++continuousEnds;
                        if (! allowedEnd && bc.clock == wasClock) ++falseEnds;   // a take ended though Live only played on
                    }
                    if (c.take == Take::idle && bc.clock != Clock::none && what > 70) { c.take = Take::recording; c.takeClock = bc.clock; c.takeShift = 0.0; ++takes; }   // Rec
                    if ((bc.clock == Clock::host) != (x.playing && x.hasPosition)) ++twoClocks;
                    lastLooping = x.looping; lastLoopEnd = x.loopEnd;
                    wrappedSince = false;
                    lastTempo = validTempo (x.bpm);
                    tempoChangedInGap = false;
                    allowedEnd = false;
                    gapBeats = 0.0;
                    const double beats = bc.clock == Clock::host ? (x.playing ? advance (size) : 0.0) : (bc.clock == Clock::internal ? size / kModelRate * 2.0 : 0.0);
                    if (bc.clock != Clock::host && x.playing) advance (size);
                    if (c.take != Take::idle)
                    {
                        // the take's time at the end of this callback (a wrap inside the callback is seen by the next)
                        takeEnd = bc.start + beats + c.takeShift;
                    }
                }
            }
            CHECK (jumps == 0 && clockChanges == 0,
                   "model (R6): 300 random runs with mixed callback sizes, gaps with tempo changes, multiple wraps, loop changes, seeks, lost positions and tempos: no take's time ever jumps, and none changes clock");
            CHECK (falseEnds == 0 && takes > 500 && gaps > 1000 && wraps > 100,
                   "model (R6): and no take ends while Live only played on (" + juce::String (takes) + " takes, " + juce::String (gaps) + " gaps, "
                   + juce::String (wraps) + " wraps told; " + juce::String (continuousEnds) + " takes ended, each after a seek, a stop, a lost position or tempo, a changed loop, or one of the "
                   + juce::String (ambiguous) + " gaps where more than one count of wraps fitted)");
            CHECK (twoClocks == 0, "model: and every callback runs on Live's clock exactly when Live plays with a position");
        }
    }
}

void testTransport()
{
    quickSuccession();
    quickSuccessionFromToolbar();
    editorClosedDuringTake();
    savesDuringRecording();
    queueOverflow();
    missedCallbacks();
    samplingAndTheLocks();
    hostStartAndStop();
    localSilenceAndRejoin();
    stopBeforeRecording();
    audioStateAndCounters();
    proposedRules();
    naturalMisses();
    snapshotsThroughout();
}
