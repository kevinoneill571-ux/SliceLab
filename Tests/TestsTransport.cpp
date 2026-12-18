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
#include <thread>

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

        /** One audio callback. False if it missed the data lock (see FakeHost). */
        bool block (const juce::MidiBuffer& midi = {})
        {
            io.clear();
            if (input)
                for (int i = 0; i < kBlock; ++i)
                    for (int c = 0; c < 2; ++c) io.setSample (c, i, input (samples + i));
            juce::MidiBuffer m (midi);
            const int before = host.asked.load();
            p.processBlock (io, m);
            const bool ran = p.isStandaloneApp() || host.asked.load() != before;
            if (! ran) missedPeak = juce::jmax (missedPeak, io.getMagnitude (0, kBlock));
            if (ran)
            {
                const auto& stems = p.getStemBlock();
                const float d = stems.getMagnitude (2 * SliceLabProcessor::stemDrums, 0, kBlock);
                if (d > 1.0e-5f && firstDrums < 0)
                    for (int i = 0; i < kBlock; ++i)
                        if (std::abs (stems.getSample (2 * SliceLabProcessor::stemDrums, i)) > 1.0e-5f) { firstDrums = samples + i; break; }
                drumsPeak = juce::jmax (drumsPeak, d);
                bassPeak = juce::jmax (bassPeak, stems.getMagnitude (2 * SliceLabProcessor::stemBass, 0, kBlock));
                trackPeak = juce::jmax (trackPeak, stems.getMagnitude (2 * SliceLabProcessor::stemTrack0, 0, kBlock));
                const seq::Click* c = nullptr;
                clicks += sq.getClicks (c);
            }
            else ++missed;
            ++callbacks;
            samples += kBlock;
            if (host.playing) host.ppq += kBlock / kRate * host.bpm / 60.0;   // Live's time passes either way
            return ran;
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
    struct BassNote { int step = -1; int note = -1; int ties = 0; double hold = 0.0; };
    std::vector<BassNote> bassNotes (const seq::Pattern& pat)
    {
        std::vector<BassNote> out;
        for (const auto& lane : pat.lanes)
            if (lane.kind == seq::LaneKind::bass)
                for (int i = 0; i < seq::kMaxSteps; ++i)
                    if (lane.steps[(size_t) i].on)
                        out.push_back ({ i, lane.steps[(size_t) i].note, lane.steps[(size_t) i].ties,
                                         lane.hitsAt (i).empty() ? 0.0 : lane.hitsAt (i)[0].holdBeats });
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
                CHECK (r.p.getDroppedRecordedInput() == 0, "today: nothing counts them (the dropped-input count is for full queues only)");
                // on in callback k, off in k + 21 by SliceLab's clock; n more callbacks of real time passed in between
                CHECK (noteOf (notes, 40) != nullptr && near (noteOf (notes, 40)->hold, 21 * kBeatsPerBlock, 1.0e-6),
                       "today: the held note is recorded " + juce::String (n) + " callback" + (n > 1 ? "s" : "") + " shorter than it was held: the clock didn't count the run");
                CHECK (r.sq.getTakeState() == seq::TakeState::recording && r.sq.takePattern() == r.sq.bassWorkIndex(),
                       "the take is still recording into the same pattern");
            }

            // A note-off alone in a missed callback, at the start, in the middle and at the end of the run.
            for (const int where : { 0, n / 2, n - 1 })
            {
                if ((where == n / 2 && (n / 2 == 0 || n / 2 == n - 1)) || (where == n - 1 && n == 1)) continue;
                Rig r;
                beginBassTake (r);
                r.on (16, 52);
                r.run (10);
                r.missedBlocks (n, [where] (int i) { return i == where ? midiOf ({ bassOff (52) }) : juce::MidiBuffer(); });
                CHECK (r.p.getBassNote() == 52, runs + ", a note-off in missed callback " + juce::String (where + 1) + ": the note is still on when the run ends");
                r.run (2);
                CHECK (r.p.getBassNote() < 0, "the first callback that runs lets it go: the release was kept (Phase 1.1)");
                r.tick();
                const auto notes = bassNotes (r.sq.bassWork);
                CHECK (notes.size() == 1 && r.sq.heldNote().note == -1, "the note is recorded once, and its key is no longer held in the take");
                // on in callback k, released at the start of k + 11 by the clock, wherever in the run the note-off was
                CHECK (notes.size() == 1 && near (notes[0].hold, 11 * kBeatsPerBlock, 1.0e-6),
                       "its recorded length runs to the first callback after the run");
                r.run (20);
                r.tick();
                CHECK (bassNotes (r.sq.bassWork).size() == 1 && r.p.getBassNote() < 0, "and the release isn't applied a second time");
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
            r.run (2);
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
            // another project: the waiting release must not let go a note played in the new one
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

        // Callbacks that miss the data lock while Live is the clock.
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
            const double at = r.host.ppq;
            r.on (16, 40);
            r.tick();
            const auto notes = bassNotes (r.sq.bassWork);
            CHECK (near (r.sq.takeOrigin(), n * kBeatsPerBlock, 1.0e-9),
                   "today: " + juce::String (n) + " missed callback" + (n > 1 ? "s" : "") + " on Live's clock mid-take: Live moved on, which looks like a jump, so the take's pattern now starts "
                   + juce::String (n * kBeatsPerBlock, 3) + " beats after Live's bar line, for the rest of the take");
            CHECK (notes.size() == 1 && notes[0].step == stepAt (at - n * kBeatsPerBlock),
                   juce::String (n == 1 ? "today: a note after it is recorded 0.021 beats early against Live's grid (10.7 ms)"
                                        : "today: a note after them is recorded 1.07 beats early against Live's grid: on the wrong steps"));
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
    // A measurement: the numbers are printed, and only what must always hold is checked.
    struct Soak
    {
        int callbacks = 0, missed = 0, longest = 0;        // the data lock
        int played = 0, lost = 0, recorded = 0;            // pad hits: in callbacks that ran, in missed ones, in the pattern
        int flams = 0, flamsLost = 0;                      // the hits 21 ms after another, and those of them lost
        int64_t dropped = 0;                               // refused by a full queue (counted by the processor)
        int sampled = 0, captureMissed = 0, captureLongest = 0;   // callbacks while sampling; those the take left out
        double slowestMs = 0.0;
        int savesOn = 0, savesOff = 0;
        bool stillRecording = false;
    };
    Soak soak (double seconds, bool saves)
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

        std::atomic<bool> go { true };
        std::thread audio ([&]
        {
            const auto period = std::chrono::duration_cast<Clock::duration> (std::chrono::duration<double> (kBlock / kRate));
            auto next = Clock::now();
            int streak = 0, captureStreak = 0;
            for (int i = 0; go.load(); ++i)
            {
                juce::MidiBuffer m;
                // a pad about 8 times a second, every other one followed 2 callbacks (21 ms) later by
                // another (a flam): the second lands while the first is being taken in
                const bool flam = i % 24 == 2;
                const bool hit = i % 12 == 0 || flam;
                if (hit) m.addEvent (juce::MidiMessage::noteOn (1, root + (flam ? 3 : (i / 12) % 3), (juce::uint8) 100), 0);
                if (i % 12 == 5) for (int n = 0; n < 4; ++n) m.addEvent (juce::MidiMessage::noteOff (1, root + n), 0);
                if (flam) ++k.flams;
                const bool sampling = r.p.getRecState() == SliceLabProcessor::RecState::recording;
                const int length = r.p.getRecLength();
                const auto before = Clock::now();
                const bool ran = r.block (m);
                k.slowestMs = juce::jmax (k.slowestMs, std::chrono::duration<double, std::milli> (Clock::now() - before).count());
                if (hit) ++(ran ? k.played : k.lost);
                if (flam && ! ran) ++k.flamsLost;
                streak = ran ? 0 : streak + 1;
                k.longest = juce::jmax (k.longest, streak);
                if (sampling && r.p.getRecState() == SliceLabProcessor::RecState::recording)
                {
                    const bool captured = r.p.getRecLength() == length + kBlock;
                    ++k.sampled;
                    captureStreak = captured ? 0 : captureStreak + 1;
                    k.captureMissed += captured ? 0 : 1;
                    k.captureLongest = juce::jmax (k.captureLongest, captureStreak);
                }
                next += period;
                std::this_thread::sleep_until (next);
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
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
        go = false;
        audio.join();
        saver.join();
        r.tick();
        k.savesOff = savesOff.load();
        k.callbacks = r.callbacks - callbacksBefore;
        k.missed = r.missed - missedBefore;
        k.dropped = (int64_t) r.p.getDroppedRecordedInput();
        for (const auto& lane : r.sq.trackWork.lanes) k.recorded += (int) lane.hits.size();
        k.stillRecording = r.sq.getTakeState() == seq::TakeState::recording && r.sq.isRunning();
        return k;
    }

    void naturalMisses()
    {
        std::cout << "\nTransport: callbacks that miss a lock by themselves, in a paced recording (J45)\n";
        double seconds = 2.0;
        if (const char* asked = std::getenv ("SLICELAB_TRANSPORT_SOAK")) seconds = juce::jlimit (0.5, 290.0, juce::String (asked).getDoubleValue());
        for (const bool saves : { false, true })
        {
            const juce::String name (saves ? "recording with the editor open and a save a second from each thread" : "recording with the editor open");
            const auto k = soak (seconds, saves);
            CHECK (k.callbacks > 0 && k.stillRecording, name + ": the take records to the end");
            CHECK (k.recorded == k.played - (int) k.dropped,
                   name + ": every pad hit of a callback that ran is in the pattern once (or counted as dropped)");
            CHECK (k.lost == 0 || k.missed > 0, name + ": hits are lost only in callbacks that missed the lock");
            note (name + ", " + juce::String (seconds, 1) + " s: " + juce::String (k.callbacks) + " callbacks, " + juce::String (k.missed)
                  + " missed the data lock (longest run " + juce::String (k.longest) + "); pad hits: " + juce::String (k.played + k.lost) + " played, "
                  + juce::String (k.lost) + " lost in missed callbacks (" + juce::String (k.flamsLost) + " of them among the " + juce::String (k.flams)
                  + " hits 21 ms after another), " + juce::String ((int) k.dropped) + " dropped by a full queue, "
                  + juce::String (k.recorded) + " recorded; sampling: " + juce::String (k.captureMissed) + " of " + juce::String (k.sampled)
                  + " callbacks missed the capture lock (longest run " + juce::String (k.captureLongest) + "); slowest callback "
                  + juce::String (k.slowestMs, 2) + " ms of 10.67"
                  + (saves ? "; saves: " + juce::String (k.savesOn) + " on the message thread, " + juce::String (k.savesOff) + " off it" : juce::String()));
        }
    }

    //==============================================================================
    // The rules proposed for steps 2.2-2.4, as a small model. DESIGN FOR REVIEW: no production
    // code uses it, and it goes when the real Transport's own tests replace it. It is here so the
    // plan's claims (docs/phase2-plan.md, "2A-R") are run, not only argued:
    //  - every operation is told apart: requested, accepted, effective, finished, cancelled, superseded;
    //  - a later operation being confirmed says nothing about an earlier one (no single acknowledgement);
    //  - Rec then Stop can't leave a recording or a count-in behind, however the threads interleave;
    //  - one clock a callback, and a take never moves from one timeline to another.
    namespace model
    {
        using Id = uint32_t;   // an operation's identity. 0 = none. Only ever compared for equality, so a wrap is harmless.
        enum class Phase { requested, accepted, effective, finished, cancelled, superseded };
        enum class Take { idle, waiting, recording };   // waiting: armed for a bar line, or counting in
        enum PartName { runPart, recordPart, clickPart, samplingPart, numParts };

        /** What the message thread asks for: the outcome of every command so far, applied in order.
            One value, published whole; a callback reads the latest whole. Commands never reach the
            audio thread one by one, so two that cancel out never reach it at all. */
        struct Desired
        {
            std::array<Id, numParts> id {};
            bool playing = false, record = false, fromStop = false, click = true, sampling = false;
        };
        /** What the audio thread did with one part of the request. `ended`: the last operations it
            had accepted and has since left, newest first, with whether each had taken effect. */
        struct Ended { Id id = 0; bool wasEffective = false; };
        struct Part
        {
            Id accepted = 0, effective = 0;
            std::array<Ended, 4> ended {};
            void accept (Id next)
            {
                if (accepted != 0)
                {
                    for (size_t i = ended.size() - 1; i > 0; --i) ended[i] = ended[i - 1];
                    ended[0] = { accepted, effective == accepted };
                }
                accepted = next;
            }
        };
        /** What the audio thread publishes, whole, at the end of a callback. */
        struct Audio
        {
            std::array<Part, numParts> part;
            bool playing = false, click = true, sampling = false;
            Take take = Take::idle;
            double beat = 0.0, takeStart = 0.0;
        };

        /** One callback: `d` is the request it read at its start. */
        void callback (Audio& a, const Desired& d, double beats)
        {
            if (auto& p = a.part[clickPart]; p.accepted != d.id[clickPart]) { p.accept (d.id[clickPart]); a.click = d.click; p.effective = p.accepted; }
            if (auto& p = a.part[samplingPart]; p.accepted != d.id[samplingPart]) { p.accept (d.id[samplingPart]); a.sampling = d.sampling; p.effective = p.accepted; }
            bool newTake = false;
            if (auto& p = a.part[recordPart]; p.accepted != d.id[recordPart])
            {
                p.accept (d.id[recordPart]);
                a.take = d.record ? Take::waiting : Take::idle;   // whatever was waiting or recording ends with its operation
                newTake = d.record;
                if (! d.record) p.effective = p.accepted;         // "no recording" takes effect at once
            }
            if (auto& p = a.part[runPart]; p.accepted != d.id[runPart])
            {
                p.accept (d.id[runPart]);
                if (d.playing) a.beat = 0.0;   // from the top
                a.playing = d.playing;
                p.effective = p.accepted;
            }
            if (! a.playing) { a.take = Take::idle; return; }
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
                a.part[recordPart].effective = a.part[recordPart].accepted;
            }
            a.beat = end;
        }

        /** The message thread's side: commands in the order they were given, and what became of each. */
        struct Transport
        {
            Desired desired;
            Id last = 0;
            /** An operation, and the part that decides where it stands: the one that takes longest
                (a take's downbeat; else what it asked for, which a callback does at once). */
            struct Op { Id id = 0; PartName part = runPart; bool seenAccepted = false, seenEffective = false, ended = false; };
            std::vector<Op> ops;

            explicit Transport (Id firstId = 0) : last (firstId) {}
            Id next() { if (++last == 0) ++last; return last; }
            /** What the audio thread last published, noted against each operation. Every command
                does this before it changes the request, so no operation's fate goes unseen. */
            void look (const Audio& a)
            {
                for (auto& op : ops)
                {
                    const auto& p = a.part[(size_t) op.part];
                    if (p.accepted == op.id) { op.seenAccepted = true; op.seenEffective = op.seenEffective || p.effective == op.id; }
                    for (const auto& e : p.ended)
                        if (e.id == op.id) { op.seenAccepted = op.ended = true; op.seenEffective = op.seenEffective || e.wasEffective; }
                }
            }
            Id add (PartName deciding, std::initializer_list<PartName> parts)
            {
                const Id id = next();
                for (const auto k : parts) desired.id[(size_t) k] = id;
                ops.push_back ({ id, deciding });
                return id;
            }
            Id play (const Audio& a)  { look (a); if (desired.playing) return 0; desired.playing = true; return add (runPart, { runPart }); }
            Id stop (const Audio& a)
            {
                // Stop is one operation on every part it ends (D16: playback, a pattern recording, sampling)
                look (a);
                const bool hadTake = desired.record, hadSampling = desired.sampling;
                desired.playing = desired.record = desired.sampling = false;
                if (hadTake && hadSampling) return add (runPart, { runPart, recordPart, samplingPart });
                if (hadTake) return add (runPart, { runPart, recordPart });
                if (hadSampling) return add (runPart, { runPart, samplingPart });
                return add (runPart, { runPart });
            }
            Id rec (const Audio& a)
            {
                look (a);
                if (desired.record)
                {
                    // Rec again. A take that is recording finishes and playback carries on; one still
                    // waiting for its downbeat is cancelled, and playback goes back to what it was
                    const bool recording = a.part[recordPart].effective == desired.id[recordPart];
                    desired.record = false;
                    if (recording || ! desired.fromStop) return add (recordPart, { recordPart });
                    desired.playing = false;
                    return add (recordPart, { runPart, recordPart });
                }
                desired.record = true;
                desired.fromStop = ! desired.playing;
                if (! desired.fromStop) return add (recordPart, { recordPart });
                desired.playing = true;
                return add (recordPart, { runPart, recordPart });
            }
            Id toggleClick (const Audio& a) { look (a); desired.click = ! desired.click; return add (clickPart, { clickPart }); }
            Id sample (const Audio& a, bool on) { look (a); desired.sampling = on; return add (samplingPart, { samplingPart }); }

            /** Where an operation stands. `settled`: a callback that started after the latest command
                has published, so no older request can still be accepted. */
            Phase phase (Id id, const Audio& a, bool settled) const
            {
                const auto op = std::find_if (ops.begin(), ops.end(), [id] (const Op& o) { return o.id == id; });
                const auto& p = a.part[(size_t) op->part];
                if (p.accepted == id) return p.effective == id ? Phase::effective : Phase::accepted;
                bool accepted = op->seenAccepted, effective = op->seenEffective;
                for (const auto& e : p.ended) if (e.id == id) { accepted = true; effective = effective || e.wasEffective; }
                if (accepted) return effective ? Phase::finished : Phase::cancelled;
                if (desired.id[(size_t) op->part] == id) return Phase::requested;
                return settled ? Phase::superseded : Phase::requested;   // replaced: its fate is known a callback later
            }
        };

        //==========================================================================
        // The clock: chosen once at the top of a callback, and what a change of it does to a take.
        enum class Clock { none, internal, host, offline };
        enum class Change { none, gap, wrap, seek, liveStarted, liveStopped };
        struct Host { bool playing = false, hasPosition = true, looping = false; double ppq = 0.0, loopStart = 0.0, loopEnd = 0.0; };
        struct Clocked
        {
            Clock clock = Clock::none;
            bool ownPlay = false, offline = false;
            double own = 0.0, lastEnd = 0.0, takeShift = 0.0;   // a take's time = the clock's time + takeShift
            Take take = Take::idle;
            Clock takeClock = Clock::none;
            int takesEnded = 0, missedSince = 0;
        };
        struct BlockClock { Clock clock = Clock::none; double start = 0.0; Change change = Change::none; };

        BlockClock choose (Clocked& s, const Host& h, double beats)
        {
            BlockClock b;
            const bool follow = h.playing && h.hasPosition;
            b.clock = s.offline ? Clock::offline : follow ? Clock::host : s.ownPlay ? Clock::internal : Clock::none;
            if (b.clock == Clock::host || b.clock == Clock::offline)
            {
                b.start = h.ppq;
                if (s.clock != b.clock) b.change = Change::liveStarted;
                else
                {
                    // where Live should be if nothing jumped: the last callback's end, plus the callbacks that never ran
                    const double expected = s.lastEnd + s.missedSince * beats;
                    const double length = h.loopEnd - h.loopStart;
                    if (std::abs (h.ppq - expected) <= 0.01) b.change = s.missedSince > 0 ? Change::gap : Change::none;
                    else if (h.looping && length > 0.0 && expected > h.loopEnd - 0.01 && std::abs (h.ppq - (expected - length)) <= 0.01) b.change = Change::wrap;
                    else b.change = Change::seek;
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
                if (b.clock != s.takeClock || b.change == Change::seek) { s.take = Take::idle; ++s.takesEnded; }
                else if (b.change == Change::wrap) s.takeShift += h.loopEnd - h.loopStart;
            }
            if (b.clock == Clock::host && s.clock != Clock::host) s.ownPlay = false;   // Live took over: its Stop will stop SliceLab
            s.clock = b.clock;
            s.missedSince = 0;
            if (b.clock != Clock::none) { s.lastEnd = b.start + beats; if (b.clock == Clock::internal) s.own = s.lastEnd; }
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
            CHECK (t.phase (rec, a, false) == Phase::requested, "model: Rec while playing is requested until a callback reads it");
            callback (a, t.desired, block);
            CHECK (t.phase (rec, a, true) == Phase::accepted && a.take == Take::waiting && near (a.takeStart, 4.0),
                   "model: the next callback accepts it: armed for the bar line at beat 4, not yet recording");
            const Id click = t.toggleClick (a);
            const Id sampling = t.sample (a, true);
            callback (a, t.desired, block);
            CHECK (t.phase (click, a, true) == Phase::effective && t.phase (sampling, a, true) == Phase::effective && ! a.click && a.sampling,
                   "model: Click and sampling, asked for later, are both in effect one callback on");
            CHECK (t.phase (rec, a, true) == Phase::accepted && a.take == Take::waiting,
                   "model: and Rec is still only accepted: their confirmation says nothing about it");
            Id newestConfirmed = 0;
            for (const auto& p : a.part) newestConfirmed = juce::jmax (newestConfirmed, p.effective);
            CHECK (newestConfirmed == sampling && newestConfirmed > rec && a.part[recordPart].effective != rec,
                   "model: a single 'everything up to operation N is done' number would now call Rec done; one answer a part doesn't");
            int callbacks = 0;
            while (a.take != Take::recording && callbacks < 1000) { callback (a, t.desired, block); ++callbacks; }
            CHECK (t.phase (rec, a, true) == Phase::effective && a.beat >= 4.0 && a.beat - block < 4.0 && callbacks > 100,
                   "model: Rec takes effect in the callback that holds its downbeat, " + juce::String (callbacks) + " callbacks later");
            CHECK (t.phase (play, a, true) == Phase::effective, "model: Play has been in effect throughout");
            const Id stop = t.stop (a);
            callback (a, t.desired, block);
            t.look (a);
            CHECK (t.phase (rec, a, true) == Phase::finished && t.phase (sampling, a, true) == Phase::finished && t.phase (stop, a, true) == Phase::effective
                   && a.take == Take::idle && ! a.playing && ! a.sampling,
                   "model: Stop is one operation on playback, the take and sampling (D16): the take and the sampling are finished, kept");
        }
        // Rec then Stop: nothing left to record or to count in, wherever the callbacks fall.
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
            CHECK (a.take == Take::idle && ! a.playing && t.phase (stop, a, true) == Phase::effective,
                   "model: Rec from a stop, then Stop, " + when + ": nothing records or plays");
            CHECK (t.phase (rec, a, true) == (between == 0 ? Phase::superseded : Phase::cancelled) && everTake == (between > 0),
                   "model: " + when + ": Rec is " + phaseName (between == 0 ? Phase::superseded : Phase::cancelled)
                   + (between == 0 ? " (the audio thread never saw it)" : " (it was counting in)"));
            t.play (a);
            callback (a, t.desired, block);
            CHECK (a.playing && near (a.beat, block) && a.take == Take::idle,
                   "model: Play after it starts at the pattern's first step: there is no flag for a count-in to be left in (J28)");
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
            CHECK (t.phase (rec, a, true) == Phase::accepted && a.take == Take::waiting && near (a.beat, -4.0 + block),
                   "model: Stop then Rec with no callback between: the order is kept, and Rec counts in from a stop");
            Transport u;
            Audio b;
            const Id first = u.rec (b);
            const Id again = u.rec (b);
            callback (b, u.desired, block);
            CHECK (u.phase (first, b, true) == Phase::superseded && u.phase (again, b, true) == Phase::effective && b.take == Take::idle && ! b.playing,
                   "model: Rec and Rec again with no callback between: no take ever exists, and nothing starts playing");
        }
        // Any order of commands, callbacks (reading the request at their start, publishing at their
        // end, with commands landing in between) and looks: no phantom take, no stale count-in, and
        // every operation's fate is told exactly. Operation ids start just below their wrap.
        {
            juce::Random random (20261218);
            int phantom = 0, stale = 0, wrong = 0, operations = 0, neverSeen = 0;
            for (int run = 0; run < 400; ++run)
            {
                Transport t (0xfffffff0u);
                Audio published, working;
                Desired readAtStart;
                bool inCallback = false;
                struct Truth { Id id; PartName part; bool accepted = false; };
                std::vector<Truth> truth;
                auto note = [&] (Id id) { if (id != 0) truth.push_back ({ id, t.ops.back().part }); };
                auto seen = [&] (const Audio& a) { for (auto& tr : truth) tr.accepted = tr.accepted || a.part[(size_t) tr.part].accepted == tr.id; };
                auto finish = [&]
                {
                    callback (working, readAtStart, block);
                    if (working.take != Take::idle && ! readAtStart.record) ++phantom;
                    if (working.playing && working.beat < 0.0 && ! (readAtStart.record && readAtStart.fromStop)) ++stale;
                    seen (working);
                    published = working;
                    inCallback = false;
                };
                for (int step = 0; step < 60; ++step)
                {
                    switch (random.nextInt (9))
                    {
                        case 0: note (t.play (published)); break;
                        case 1: note (t.stop (published)); break;
                        case 2: case 3: note (t.rec (published)); break;
                        case 4: note (t.toggleClick (published)); break;
                        case 5: note (t.sample (published, random.nextBool())); break;
                        case 6: t.look (published); break;
                        default:
                            if (inCallback) finish();
                            else { working = published; readAtStart = t.desired; inCallback = true; }
                            break;
                    }
                }
                if (inCallback) finish();
                for (int i = 0; i < 2; ++i) { working = published; readAtStart = t.desired; finish(); }
                t.look (published);
                for (const auto& tr : truth)
                {
                    ++operations;
                    const auto ph = t.phase (tr.id, published, true);
                    if ((ph == Phase::superseded) == tr.accepted) ++wrong;   // superseded = the audio thread never accepted it, exactly
                    neverSeen += tr.accepted ? 0 : 1;
                }
            }
            CHECK (phantom == 0, "model: 400 random orders of commands and callbacks: a take exists only while the request a callback read asks for one");
            CHECK (stale == 0, "model: and a count-in runs only for the take that asked for it");
            CHECK (wrong == 0 && operations > 5000 && neverSeen > 500 && operations - neverSeen > 500,
                   "model: every one of " + juce::String (operations) + " operations is told apart exactly: superseded (" + juce::String (neverSeen)
                   + " of them) only if no callback ever accepted it, with ids wrapping past zero");
        }

        // The clock: one a callback, and no take moved between timelines.
        {
            Clocked s;
            Host h;
            s.ownPlay = true;
            for (int i = 0; i < 30; ++i) choose (s, h, block);
            s.take = Take::recording; s.takeClock = Clock::internal;
            h.playing = true; h.ppq = 100.0;
            auto b = choose (s, h, block);
            CHECK (b.clock == Clock::host && b.change == Change::liveStarted && s.take == Take::idle && s.takesEnded == 1,
                   "model: Live starts during a take on SliceLab's clock: Live is the clock from that callback, and the take ends (kept) instead of moving (D19)");
            h.ppq += block;
            h.playing = false;
            b = choose (s, h, block);
            CHECK (b.clock == Clock::none && b.change == Change::liveStopped, "model: Live stops: SliceLab stops; its own Play was given up when Live took over");

            // under Live: a gap, a loop's wrap and a seek are three different things
            Clocked u;
            Host live;
            live.playing = true; live.ppq = 32.0; live.looping = true; live.loopStart = 32.0; live.loopEnd = 40.0;
            choose (u, live, block);
            u.take = Take::recording; u.takeClock = Clock::host;
            auto run = [&] (int n) { BlockClock last; for (int i = 0; i < n; ++i) { live.ppq += block; last = choose (u, live, block); } return last; };
            run (10);
            live.ppq += 50 * block;   // 50 callbacks never ran
            u.missedSince = 50;
            b = run (1);
            CHECK (b.change == Change::gap && u.take == Take::recording && near (u.takeShift, 0.0),
                   "model: 50 missed callbacks under Live: a gap, not a jump. The take stays on Live's bar lines");
            while (u.lastEnd < live.loopEnd) run (1);
            live.ppq -= live.loopEnd - live.loopStart;   // Live's loop: the next callback starts 8 beats back
            b = run (1);
            CHECK (b.change == Change::wrap && u.take == Take::recording && near (u.takeShift, 8.0, 1.0e-6),
                   "model: Live's loop wraps: the take carries on, counting its own beats (the loop's 8 added)");
            live.ppq += 37.3;
            b = run (1);
            CHECK (b.change == Change::seek && u.take == Take::idle && u.takesEnded == 1,
                   "model: Live seeks: the take ends (kept) instead of being slid 1.3 beats off Live's bar lines");
            live.hasPosition = false;
            b = run (1);
            CHECK (b.clock == Clock::none && b.change == Change::liveStopped, "model: Live's position goes missing: as Live stopping");

            // random host behaviour: a take's own time never jumps, and its clock never changes
            juce::Random random (571);
            int jumps = 0, clockChanges = 0, twoClocks = 0;
            for (int runIndex = 0; runIndex < 300; ++runIndex)
            {
                Clocked c;
                Host x;
                x.looping = random.nextBool(); x.loopStart = 16.0; x.loopEnd = 24.0;
                double takeTime = 0.0;
                for (int i = 0; i < 400; ++i)
                {
                    const int what = random.nextInt (60);
                    if (what == 0) x.playing = ! x.playing;
                    if (what == 1) x.ppq = random.nextInt (64) * 0.37;                       // a seek
                    if (what == 2) x.hasPosition = ! x.hasPosition;
                    if (what == 3) c.ownPlay = ! c.ownPlay;
                    if (what == 4) { const int n = 1 + random.nextInt (50); c.missedSince = n; if (x.playing) x.ppq += n * block; }
                    if (x.playing && x.looping && x.ppq >= x.loopEnd && x.ppq < x.loopEnd + block) x.ppq -= x.loopEnd - x.loopStart;   // Live's loop
                    const bool had = c.take != Take::idle;
                    const int gap = c.missedSince;
                    const auto bc = choose (c, x, block);
                    if (had && c.take != Take::idle)
                    {
                        if (bc.clock != c.takeClock) ++clockChanges;
                        const double now = bc.start + c.takeShift;
                        const double expected = takeTime + (bc.clock == Clock::host ? gap * block : 0.0);
                        if (std::abs (now - expected) > 0.011) ++jumps;
                    }
                    if (c.take == Take::idle && bc.clock != Clock::none && what > 50) { c.take = Take::recording; c.takeClock = bc.clock; c.takeShift = 0.0; }   // Rec
                    if (c.take != Take::idle) takeTime = bc.start + block + c.takeShift;
                    if ((bc.clock == Clock::host) != (x.playing && x.hasPosition)) ++twoClocks;
                    if (x.playing) x.ppq += block;
                }
            }
            CHECK (jumps == 0 && clockChanges == 0,
                   "model: 300 random runs of Live starting, stopping, seeking, looping, losing its position and callbacks going missing: no take's time ever jumps, and none changes clock");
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
    proposedRules();
    naturalMisses();
}
