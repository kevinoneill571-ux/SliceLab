#include "TestCommon.h"

// Editor parts: Number of Slices, host options (SliceBox), skins
void testEditorParts()
{
    {
        std::cout << "\nNumber of Slices field\n";
        juce::Component page;
        DataField other ("Other"), slices ("Number of Slices");
        slices.setRange (2, 128, 1);
        slices.setWheelStep (1.0);
        slices.setWheelNeedsClick (true);
        slices.setValue (16);
        page.setBounds (0, 0, 400, 60);
        other.setBounds (0, 0, 190, 60);
        slices.setBounds (200, 0, 190, 60);
        page.addAndMakeVisible (other);
        page.addAndMakeVisible (slices);

        const auto event = [&] (juce::Component& c)
        {
            const juce::Point<float> point { 10.0f, 10.0f };
            const auto time = juce::Time::getCurrentTime();
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), point,
                                     juce::ModifierKeys::leftButtonModifier, {}, {}, {}, {}, {},
                                     &c, &c, time, point, time, 1, false);
        };
        const auto notch = [] (float dy) { juce::MouseWheelDetails w {}; w.deltaY = dy; w.isSmooth = false; return w; };

        other.mouseDown (event (other));   // another field is selected
        slices.mouseWheelMove (event (slices), notch (0.05f));
        CHECK (slices.getValue() == 16, "scrolling before clicking leaves the slice count alone");
        slices.mouseDown (event (slices));
        slices.mouseUp (event (slices));
        slices.mouseWheelMove (event (slices), notch (0.05f));
        slices.mouseWheelMove (event (slices), notch (0.05f));
        CHECK (slices.getValue() == 18, "after a click, each small wheel notch adds one slice");
        slices.mouseWheelMove (event (slices), notch (-0.3f));
        CHECK (slices.getValue() == 17, "scrolling down takes one slice away per notch");
        for (int i = 0; i < 200; ++i) slices.mouseWheelMove (event (slices), notch (-0.1f));
        CHECK (slices.getValue() == 2, "the count stops at 2");
    }

    {
        std::cout << "\nHost options (SliceBox)\n";
        auto findButton = [] (juce::Component& c, const juce::String& text) -> juce::Button*
        {
            for (auto* child : c.getChildren())
                if (auto* b = dynamic_cast<juce::Button*> (child); b != nullptr && b->getButtonText() == text) return b;
            return nullptr;
        };
        {
            SliceLabProcessor p;
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            auto* import = findButton (*ed, "Import");
            CHECK (import == nullptr || ! import->isVisible(), "the plugin has no Import button");
        }
        {
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("SliceLabImport-" + juce::Uuid().toString());
            dir.createDirectory();
            const auto wavFile = dir.getChildFile ("Card loop.wav");
            {
                const auto audio = makeSine (220.0, 22050);
                auto stream = std::unique_ptr<juce::OutputStream> (wavFile.createOutputStream());
                auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions{}
                    .withSampleRate (SR).withNumChannels (1).withBitsPerSample (24));
                writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
            }
            SliceLabProcessor p;
            p.prepareToPlay (SR, 512);
            p.viewMode = 2;   // the Edit page's Sample tab
            int asked = 0;
            SliceLabHostOptions o;
            o.importSamples = [&] (SliceLabHostOptions::AddSamples add) { ++asked; add ({ wavFile }); };
            o.recordSamplesFromToolbar = true;
            const int before = p.getNumLibraryPrograms();
            SliceLabEditor ed (p, o);
            ed.setSize (1340, 800);
            auto* import = findButton (ed, "Import");
            CHECK (import != nullptr && import->isVisible(), "with importSamples, Import sits beside Export");
            if (import != nullptr) import->onClick();
            CHECK (asked == 1 && p.getNumLibraryPrograms() == before && p.getData().numSamples() == 22050 && p.viewMode.load() == 0,
                   "Import puts the picked sample in the empty program and opens the Edit page");
            auto* chop = findButton (ed, "Chop");
            CHECK (chop != nullptr && chop->getToggleState(), "on its Chop tab");
            if (import != nullptr) import->onClick();
            CHECK (p.getNumLibraryPrograms() == before + 1, "a second import adds a program ("
                     + std::to_string (p.getNumLibraryPrograms()) + ")");

            auto* sampleTab = findButton (ed, "Sample");
            CHECK (sampleTab != nullptr && sampleTab->isVisible(), "the Edit page has a Sample tab");
            if (sampleTab != nullptr) sampleTab->onClick();
            CHECK (p.viewMode.load() == 2 && sampleTab != nullptr && sampleTab->getToggleState()
                   && chop != nullptr && ! chop->getToggleState(), "Sample opens the Sample tab, and Chop is off");
            // the Sample tab's own Import, first in its panel
            juce::Button* tabImport = nullptr;
            for (auto* child : ed.getChildren())
                if (auto* panel = dynamic_cast<SamplerPanel*> (child))
                    for (auto* b : panel->getChildren())
                        if (auto* tb = dynamic_cast<juce::TextButton*> (b); tb != nullptr && tb->getButtonText() == "Import") tabImport = tb;
            CHECK (tabImport != nullptr && tabImport->isVisible() && tabImport->getParentComponent()->isVisible(), "the Sample tab shows Import");
            if (tabImport != nullptr)
            {
                tabImport->onClick();
                CHECK (asked == 3 && p.getNumLibraryPrograms() == before + 2 && p.viewMode.load() == 0 && chop != nullptr && chop->getToggleState(),
                       "the Sample tab's Import adds a program and opens Chop");
                sampleTab->onClick();
            }
            juce::AudioBuffer<float> io (2, 512);
            juce::MidiBuffer none;
            auto* rec = findButton (ed, "Rec");
            CHECK (rec != nullptr && rec->isEnabled(), "on the Sample tab, Rec is on");
            if (rec != nullptr)
            {
                rec->onClick();
                for (int k = 0; k < 4; ++k) { io.clear(); p.processBlock (io, none); }
                CHECK (p.getRecState() == SliceLabProcessor::RecState::recording && p.getRecLength() > 0
                       && p.getSequencer().getTakeState() == seq::TakeState::idle,
                       "Rec on the Sample tab records audio, not a pattern");
                rec->onClick();
                io.clear(); p.processBlock (io, none);
                CHECK (p.getRecState() == SliceLabProcessor::RecState::done, "Rec again stops the take");

                // the toolbar's Stop (and the panel's Stop key, which presses it) stops sampling too,
                // and keeps what was recorded for Keep or Discard
                rec->onClick();
                for (int k = 0; k < 4; ++k) { io.clear(); p.processBlock (io, none); }
                auto* stop = findButton (ed, "Stop");
                CHECK (p.getRecState() == SliceLabProcessor::RecState::recording && stop != nullptr && stop->isEnabled(),
                       "while sampling, Stop is on");
                if (stop != nullptr) stop->onClick();
                io.clear(); p.processBlock (io, none);
                CHECK (p.getRecState() == SliceLabProcessor::RecState::done && p.getRecLength() > 0,
                       "Stop ends the sampling take, and the audio is kept to review");
                // armed (waiting for sound), Stop disarms
                p.armRecording();
                CHECK (p.getRecState() == SliceLabProcessor::RecState::armed, "armed");
                if (stop != nullptr) stop->onClick();
                CHECK (p.getRecState() == SliceLabProcessor::RecState::idle, "Stop disarms an armed recording");
            }
            dir.deleteRecursively();
        }
        {
            SliceLabProcessor p;
            p.prepareToPlay (SR, 512);
            p.viewMode = 2;
            SliceLabEditor ed (p);
            auto* rec = findButton (ed, "Rec");
            if (rec != nullptr && rec->isEnabled()) rec->onClick();
            CHECK (p.getRecState() == SliceLabProcessor::RecState::idle, "without the option, Rec on the Sample tab doesn't sample");
        }
        {
            // the host's unsaved-changes mark on the Project button
            SliceLabProcessor p;
            bool changed = false;
            SliceLabHostOptions o;
            o.projectMenu = [] (juce::Component&) {};
            o.projectHasChanges = [&changed] { return changed; };
            SliceLabEditor ed (p, o);
            ed.setSize (1340, 800);
            auto* project = findButton (ed, "Project");
            CHECK (project != nullptr && project->isVisible() && ! ed.showsProjectChanged(), "the Project button, unmarked");
            changed = true;
            ed.showProjectChanged (o.projectHasChanges());
            CHECK (ed.showsProjectChanged() && project != nullptr && project->getButtonText().startsWith ("Project ")
                   && project->getButtonText().length() > 7, "unsaved changes: marked with a dot");
            changed = false;
            ed.showProjectChanged (o.projectHasChanges());
            CHECK (project != nullptr && project->getButtonText() == "Project", "saved: back to plain");
        }
        {
            // Quantize On/Off: in the toolbar's Quantize menu (it used to be on buttons that were never laid out)
            SliceLabProcessor p;
            SliceLabEditor ed (p);
            ed.setSize (1340, 800);
            juce::Button* q = nullptr;
            for (auto* c : ed.getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText().startsWith ("Quantize")) q = b;
            auto& sq = p.getSequencerUnlocked();
            CHECK (q != nullptr && q->isVisible() && ! q->getBounds().isEmpty() && sq.quantizeOn.load(), "the toolbar's Quantize, on");
            ed.chooseQuantize (SliceLabEditor::quantizeToggleId);
            CHECK (! sq.quantizeOn.load() && q != nullptr && q->getButtonText().startsWith ("Quantize Off"),
                   "its menu switches recorded hits' quantize off, and the button says so");
            p.undo();
            CHECK (sq.quantizeOn.load(), "one undo step");
            ed.chooseQuantize (8);
            CHECK (sq.quantizeDivision.load() == 8 && sq.quantizeOn.load() && q != nullptr && q->getButtonText().startsWith ("Quantize 1/8"),
                   "a note value sets the grid");
        }
    }

    {
        std::cout << "\nSkins\n";
        const juce::Colour studioRed (0xffe5203a);   // Studio Dark's red, whatever skin is saved on this machine
        CHECK (theme::skins().size() == 7 && theme::skins()[0].name == "Studio Dark", "seven skins, Studio Dark first");
        bool allDistinct = true;
        for (int i = 0; i < (int) theme::skins().size(); ++i)
        {
            theme::applySkin (i);
            std::set<juce::uint32> seen;
            int n = 0;
            #define SLICELAB_TEST_COLOUR(name, argb) seen.insert (theme::name.getARGB()); ++n;
            SLICELAB_THEME_COLOURS (SLICELAB_TEST_COLOUR)
            #undef SLICELAB_TEST_COLOUR
            allDistinct = allDistinct && (int) seen.size() == n;
        }
        CHECK (allDistinct, "no two colours of a skin are equal, so a skin change can always map one to the next");
        theme::applySkin (0);
        CHECK (theme::red == studioRed && theme::corners == 1.0f && theme::fontName == "Avenir Next Condensed",
               "Studio Dark is the look SliceLab had before skins");
        theme::applySkin (2);
        CHECK (theme::corners == 0.0f && theme::fontName == "Menlo", "Phosphor is square and monospaced");
        theme::applySkin (0);
    }

    {
        std::cout << "\nA track's MIDI channel (the Tracks page's MIDI ch field)\n";
        SliceLabProcessor p;
        p.prepareToPlay (SR, 512);
        slicelab::SampleData d;
        d.audio = makeSine (220.0, 44100);
        d.sampleRate = SR;
        for (int i = 0; i < 4; ++i) { slicelab::Slice sl; sl.start = i * 11025; sl.end = (i + 1) * 11025; d.slices.push_back (sl); }
        p.addProgramFromAudio (std::move (d), "Loop");
        juce::String err;
        for (int i = 0; i < SliceLabProcessor::kMaxTracks; ++i) p.sliceToNewTrack (err);
        TrackPanel panel (p);
        juce::String said;
        bool saidError = false;
        panel.onStatus = [&] (const juce::String& s, bool e) { said = s; saidError = e; };
        auto fieldOf = [] (TrackPanel& tp) -> DataField*
        {
            for (auto* c : tp.getChildren())
                if (auto* f = dynamic_cast<DataField*> (c); f != nullptr && f->getLabel() == "MIDI ch") return f;
            return nullptr;
        };
        auto* ch = fieldOf (panel);
        auto show = [&] (int t) { p.currentTrack = t; panel.refresh(); return ch->getText(); };
        auto choose = [&] (int channel) { ch->setValue (TrackPanel::choiceOfChannel (channel), true); };
        CHECK (ch != nullptr && p.getNumTracks() == 16, "16 tracks, and the field");
        // channels 2-15 go to tracks 1-13 (not the Drums' 10 or the Bass's 16); tracks 14-16 get none
        CHECK (show (0) == "2" && show (8) == "11" && show (12) == "15" && p.getTrack (13).midiChannel == 0,
               "channels given out as tracks are made show as themselves: " + show (0) + ", " + show (8) + ", " + show (12));
        CHECK (show (15) == "None" && show (13) == "None", "a track with no channel shows None (not 2): " + show (15));
        show (15);
        choose (2);
        CHECK (p.getTrack (15).midiChannel == 2 && show (15) == "2" && said.startsWith ("Track 16 now listens on MIDI channel 2")
               && said.contains ("shared with track 1") && saidError,
               "channel 2 can be chosen for a track that had none, and the clash is said: " + said);
        choose (0);
        CHECK (p.getTrack (15).midiChannel == 0 && show (15) == "None" && said.contains ("has no MIDI channel of its own") && ! saidError,
               "and None takes it away again: " + said);
        show (3);
        choose (10);
        CHECK (p.getTrack (3).midiChannel == 10 && said.contains ("the Drums' channel too") && saidError, "a clash with the Drums is said: " + said);
        choose (5);
        CHECK (p.getTrack (3).midiChannel == 5 && said == "Track 4 now listens on MIDI channel 5" && ! saidError,
               "back on its own channel: no clash (" + said + ")");
        bool every = true;
        for (int c = 2; c <= 16; ++c)
        {
            show (14);
            choose (c);
            every = every && p.getTrack (14).midiChannel == c && show (14) == juce::String (c);
        }
        CHECK (every, "every channel 2-16 chosen in the field is the channel the track gets, and shows as itself");
        show (14);
        choose (0);
        juce::MemoryBlock m;
        p.getStateInformation (m);
        SliceLabProcessor q;
        q.setStateInformation (m.getData(), (int) m.getSize());
        TrackPanel again (q);
        q.currentTrack = 14;
        again.refresh();
        CHECK (q.getTrack (14).midiChannel == 0 && fieldOf (again)->getText() == "None" && q.getTrack (3).midiChannel == 5,
               "saved and opened again: None stays None, chosen channels stay");
        CHECK (TrackPanel::loadedText (q, 14, "Hats.slicetrack").contains ("with no MIDI channel of its own")
               && TrackPanel::loadedText (q, 3, "Hats.slicetrack") == "Loaded Hats.slicetrack as track 4 on MIDI channel 5",
               "loading a track file says the channel it got, or that it got none (not \"channel 0\")");
    }

    {
        std::cout << "\nPad steps on the Seq page: the pads program the bar on show\n";
        SliceLabProcessor p;
        p.setPlayConfigDetails (0, 2, SR, 512);
        p.prepareToPlay (SR, 512);
        p.viewMode = SliceLabProcessor::kSeqPage;
        SequencerView sv (p);
        sv.setSize (1300, 760);
        sv.showPatternSlots (true);
        juce::String said;
        sv.onStatus = [&] (const juce::String& s, bool) { said = s; };
        auto& sq = p.getSequencerUnlocked();
        const int lane = 1;   // the kick
        p.editSequencer ([] (seq::Sequencer& s) { s.pattern().length = 128; }, false);   // 8 bars
        sv.refresh();
        sv.selectLane (lane);
        auto on = [&] (int step) { return sq.pattern().lanes[(size_t) lane].steps[(size_t) step].on; };
        auto stepsOn = [&]
        {
            juce::Array<int> v;
            for (int i = 0; i < seq::kMaxSteps; ++i) if (on (i)) v.add (i);
            return v;
        };
        auto pressPad = [&] (int pad)   // a pad, as MIDI on the screen channel, then the page's timer
        {
            juce::AudioBuffer<float> out (2, 512);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, p.getRootNote() + pad, 1.0f), 0);
            midi.addEvent (juce::MidiMessage::noteOff (1, p.getRootNote() + pad), 1);
            p.processBlock (out, midi);
            sv.tick();
        };
        auto button = [&] (const juce::String& text) -> juce::TextButton*
        {
            for (auto* c : sv.getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->isVisible() && b->getButtonText() == text) return b;
            return nullptr;
        };
        auto click = [&] (const juce::String& text)
        {
            auto* b = button (text);
            if (b == nullptr) return false;
            if (b->getClickingTogglesState()) b->setToggleState (! b->getToggleState(), juce::dontSendNotification);
            b->onClick();
            return true;
        };
        std::function<void (juce::Component&, std::vector<StepCells*>&)> collect = [&] (juce::Component& c, std::vector<StepCells*>& out)
        {
            for (auto* child : c.getChildren())
            {
                if (auto* cells = dynamic_cast<StepCells*> (child)) out.push_back (cells);
                collect (*child, out);
            }
        };
        auto bracketed = [&]   // the bars bracketed on screen, on any lane
        {
            std::vector<StepCells*> all;
            collect (sv, all);
            juce::Array<int> v;
            for (auto* c : all)
                if (c->padPage >= 0 && std::find (c->pages.begin(), c->pages.end(), c->padPage) != c->pages.end()) v.add (c->padPage);
            return v;
        };
        const auto next = juce::String::fromUTF8 ("\xe2\x96\xb6"), prev = juce::String::fromUTF8 ("\xe2\x97\x80");

        CHECK (click ("Pad steps") && p.seqStepMode.load() && sv.getPadBar() == 0 && bracketed() == juce::Array<int> { 0 },
               "Pad steps on an 8-bar pattern: bar 1, bracketed on the selected lane");
        sv.tick();
        // the review's case: on-screen ▶ to bar 2, then pad 1
        CHECK (click (next) && sv.getPadBar() == 1 && bracketed() == juce::Array<int> { 1 } && said.contains ("bar 2"),
               "the on-screen next-bar arrow shows bar 2, and the pads go with it: " + said);
        pressPad (0);
        CHECK (stepsOn() == juce::Array<int> { 16 }, "pad 1 is then step 17 (not step 1)");
        click (prev);
        pressPad (0);
        CHECK (sv.getPadBar() == 0 && stepsOn() == juce::Array<int> ({ 0, 16 }), "the previous-bar arrow back to bar 1: pad 1 is step 1");
        // the pad bank (the pad grid's A-H, or the panel's bank keys): bars 1-8
        p.padBank = 5;
        sv.tick();
        CHECK (sv.getPadBar() == 5 && bracketed() == juce::Array<int> { 5 } && button ("Bar 6 of 8") != nullptr,
               "bank F: bar 6, on show and bracketed");
        pressPad (2);
        CHECK (on (5 * 16 + 2), "pad 3 there is step 83");
        // all 16 bars: bank keys step on past bar 8 (SliceBox's bank keys call movePadBar)
        sv.movePadBar (10);
        CHECK (sv.getPadBar() == 15 && sq.pattern().length == 128 && bracketed().isEmpty(),
               "the bank keys reach bar 16, past the 8-bar pattern's end (nothing on show to bracket yet)");
        sv.refresh();
        CHECK (sv.getPadBar() == 15, "a refresh keeps a bar picked past the end");
        pressPad (3);
        CHECK (sq.pattern().length == 256 && on (15 * 16 + 3) && sv.getPadBar() == 15 && bracketed() == juce::Array<int> { 15 }
               && button ("Bar 16 of 16") != nullptr, "pad 4 there makes the pattern 16 bars, turns step 244 on, and shows bar 16");
        sv.movePadBar (5);
        CHECK (sv.getPadBar() == 15, "no bar past 16");
        // another pattern: the pads program the bar on show there
        const int first = sq.current.load();
        sv.getPatternSlots()->openSlot (6);
        sv.tick();
        CHECK (sq.current.load() == 6 && sv.getPadBar() == 0 && sq.pattern().length == 16, "another (1-bar) pattern: bar 1");
        pressPad (1);
        CHECK (sq.patterns[6].length == 16 && sq.patterns[6].lanes[(size_t) sv.getSelectedLane()].steps[1].on,
               "pad 2 is its step 2, and it stays 1 bar long (not 16)");
        sv.getPatternSlots()->openSlot (first);
        sv.tick();
        sv.selectLane (lane);
        // a shorter pattern: the bar the pads program is gone, so the first bar on show
        sv.setPadBar (12);
        p.editSequencer ([] (seq::Sequencer& s) { s.pattern().length = 64; });
        sv.tick();
        CHECK (sv.getPadBar() == 0 && bracketed() == juce::Array<int> { 0 }, "the pattern made 4 bars: the pads move to bar 1, on show");
        // several bars on show (4 bars or fewer): the one brought into view is programmed, and bracketed
        CHECK (click ("17-32") && sv.getPadBar() == 1 && bracketed() == juce::Array<int> { 1 }, "17-32 turned on: bars 1 and 2 on show, bar 2 bracketed");
        pressPad (5);
        CHECK (on (16 + 5) && ! on (5), "pad 6 is step 22 (the bracketed bar)");
        p.padBank = 0;
        sv.tick();
        CHECK (sv.getPadBar() == 0 && bracketed() == juce::Array<int> { 0 }, "bank A: bar 1, both still on show, bar 1 bracketed");
        click ("33-48");
        CHECK (sv.getPadBar() == 2, "33-48 turned on: bar 3");
        click ("33-48");
        CHECK (sv.getPadBar() == 0 && bracketed() == juce::Array<int> { 0 }, "33-48 hidden again: the pads go to the first bar on show");
        // the selected lane: the bracket moves with it
        sv.selectLane (2);
        std::vector<StepCells*> all;
        collect (sv, all);
        int marked = 0;
        for (auto* c : all) marked += c->padPage >= 0 ? 1 : 0;
        CHECK (marked == 1, "one lane bracketed: the selected one");
        // Pad steps off: the pads play, nothing is bracketed; on again: the first bar on show
        CHECK (click ("Pad steps") && ! p.seqStepMode.load() && bracketed().isEmpty(), "Pad steps off: no bracket");
        const auto before = stepsOn();
        pressPad (7);
        CHECK (stepsOn() == before, "and the pads don't program steps");
        click ("1-16");   // bars 1 and 2 were on show: now bar 2 alone
        CHECK (click ("Pad steps") && sv.getPadBar() == 1 && bracketed() == juce::Array<int> { 1 },
               "Pad steps on again with only bar 2 on show: bar 2");
    }
}
