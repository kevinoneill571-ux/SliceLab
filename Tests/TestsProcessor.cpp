#include "TestCommon.h"

// The processor and editor: chopping, pads, tracks, patterns, recording
void testProcessor()
{
    std::cout << "Processor\n";
    {
        const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("slicelab_test.wav");
        {
            const auto loop = makeDrumLoop ({ 0, 11025, 22050, 33075 }, 44100);
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (tmp);
            static_cast<juce::FileOutputStream*> (os.get())->setPosition (0);
            static_cast<juce::FileOutputStream*> (os.get())->truncate();
            juce::WavAudioFormat wav;
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (SR).withNumChannels (2).withBitsPerSample (24));
            w->writeFromAudioSampleBuffer (loop, 0, loop.getNumSamples());
        }

        SliceLabProcessor p;
        p.setPlayConfigDetails (0, 2, SR, 512);
        p.prepareToPlay (SR, 512);

        juce::String err;
        {
            // a fresh sample is already chopped the way the Chop tab is set: 16 Regions by default
            SliceLabProcessor fresh;
            juce::String ferr;
            CHECK (fresh.chopSettings.mode == ChopMode::regions && fresh.chopSettings.regions == 16,
                   "new sessions default to 16 Regions");
            CHECK (fresh.loadFile (tmp, ferr) && fresh.getData().slices.size() == 16,
                   "a loaded sample shows 16 Regions slices straight away (" + std::to_string (fresh.getData().slices.size()) + ")");
            ChopSettings manual = fresh.chopSettings; manual.mode = ChopMode::manual;
            fresh.chopSettings = manual;
            CHECK (fresh.loadFile (tmp, ferr) && fresh.getData().slices.size() == 1, "in Manual a loaded sample is one slice");
        }
        CHECK (p.loadFile (tmp, err), "load wav " + err.toStdString());
        ChopSettings s; s.mode = ChopMode::threshold; s.sensitivity = 50.0f;
        p.chop (s);
        CHECK (p.getData().slices.size() == 4, "chop loop into 4 slices (" + std::to_string (p.getData().slices.size()) + ")");

        p.setSliceParams (2, [] (Slice& sl) { sl.reverse = true; sl.tuneSemis = 7.0f; sl.muteGroup = 3; });

        juce::AudioBuffer<float> out (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 36 + 1, 1.0f), 10);
        p.processBlock (out, midi);
        CHECK (out.getMagnitude (0, 0, 10) == 0.0f && out.getMagnitude (0, 10, 502) > 0.01f,
               "note 37 triggers slice 2 sample-accurately");

        midi.clear();
        midi.addEvent (juce::MidiMessage::noteOn (1, 90, 1.0f), 0); // no slice there
        for (int i = 0; i < 200; ++i) { midi.clear(); p.processBlock (out, midi); }
        CHECK (out.getMagnitude (0, 512) == 0.0f, "one-shot slice finishes and voice frees");

        p.undo();
        CHECK (p.getData().slices.size() == 4 && ! p.getData().slices[2].reverse, "undo the most recent pad setting before the chop");
        p.undo();
        CHECK (p.getData().slices.size() == 16, "undo chop -> back to the 16 Regions slices it loaded with");
        p.redo();
        CHECK (p.getData().slices.size() == 4, "redo chop");
        p.redo();
        CHECK (p.getData().slices[2].reverse, "redo the pad setting after the chop");

        {
            p.setSelectedSlice (1);
            const auto original = p.getData();
            std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
            auto buttonNamed = [] (auto&& self, juce::Component& parent, const juce::String& label) -> juce::Button*
            {
                for (auto* child : parent.getChildren())
                {
                    if (auto* button = dynamic_cast<juce::Button*> (child); button != nullptr && button->getButtonText() == label)
                        return button;
                    if (auto* button = self (self, *child, label)) return button;
                }
                return nullptr;
            };
            auto* undo = buttonNamed (buttonNamed, *editor, "Undo");
            auto* redo = buttonNamed (buttonNamed, *editor, "Redo");
            auto* process = buttonNamed (buttonNamed, *editor, "Process");
            auto* normalize = buttonNamed (buttonNamed, *editor, "Normalize");
            auto* crop = buttonNamed (buttonNamed, *editor, "Crop");
            auto* applyCrop = buttonNamed (buttonNamed, *editor, "Apply crop");
            auto* cancelCrop = buttonNamed (buttonNamed, *editor, "Cancel");
            auto* wave = [&]() -> WaveformView*
            {
                for (auto* child : editor->getChildren())
                    if (auto* waveform = dynamic_cast<WaveformView*> (child)) return waveform;
                return nullptr;
            }();
            CHECK (undo && redo && process && crop && applyCrop && cancelCrop && wave,
                   "the waveform, crop and edit history controls are present");
            if (undo && redo && process && crop && applyCrop && cancelCrop && wave)
            {
                process->onClick();
                CHECK (normalize != nullptr && normalize->isVisible(), "Normalize is available on the Process page");
                if (normalize != nullptr)
                {
                    auto expected = original;
                    ops::normalise (expected, 0, expected.numSamples());
                    normalize->onClick();
                    const auto& normalized = p.getData().audio;
                    bool wholeSampleNormalized = normalized.getNumSamples() == expected.numSamples();
                    for (int ch = 0; wholeSampleNormalized && ch < normalized.getNumChannels(); ++ch)
                    {
                        const auto* start = normalized.getReadPointer (ch);
                        wholeSampleNormalized = std::equal (start, start + normalized.getNumSamples(),
                                                            expected.audio.getReadPointer (ch));
                    }
                    CHECK (wholeSampleNormalized && undo->isEnabled(),
                           "Normalize uses the whole sample with Slice selected");
                    undo->onClick();
                }
                editor->setSize (1000, 800);
                CHECK (undo->isVisible() && redo->isVisible() && undo->getWidth() >= 48 && redo->getWidth() >= 48
                       && editor->getLocalBounds().contains (undo->getBoundsInParent())
                       && editor->getLocalBounds().contains (redo->getBoundsInParent())
                       && ! undo->getBoundsInParent().intersects (redo->getBoundsInParent()),
                       "Undo and Redo fit on the Process page at minimum window size");
                const auto undoBounds = undo->getBounds();
                const auto redoBounds = redo->getBounds();
                auto* navigation = [&]() -> SegmentedControl*
                {
                    for (auto* child : editor->getChildren())
                        if (auto* tabs = dynamic_cast<SegmentedControl*> (child)) return tabs;
                    return nullptr;
                }();
                CHECK (navigation != nullptr && undoBounds.getY() >= navigation->getBottom()
                       && undoBounds.getY() == redoBounds.getY(), "edit history sits directly below the top navigation");
                if (navigation != nullptr)
                {
                    // Dig (page 1) opens a web view, which needs a display, so it is left out here.
                    for (const int page : { 3, 4, 5, 6, 7, 8, 2 })
                    {
                        navigation->setSelected (pageButton (page), true);
                        CHECK (undo->isVisible() && redo->isVisible()
                               && undo->getBounds() == undoBounds && redo->getBounds() == redoBounds,
                               "Undo and Redo stay anchored on page " + std::to_string (page));
                    }
                }
                auto dragMarker = [wave] (juce::Point<float> from, juce::Point<float> to)
                {
                    const auto mouse = juce::Desktop::getInstance().getMainMouseSource();
                    const auto now = juce::Time::getCurrentTime();
                    const juce::ModifierKeys mods (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::commandModifier);
                    wave->mouseDown ({ mouse, from, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, wave, wave, now, from, now, 1, false });
                    wave->mouseDrag ({ mouse, to, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, wave, wave, now, from, now, 1, true });
                    wave->mouseUp ({ mouse, to, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, wave, wave, now, from, now, 1, true });
                };
                wave->zoomToFit();
                const auto width = (float) wave->getWidth();
                const auto lineY = (float) (wave->getHeight() / 2);
                dragMarker ({ 13.0f, 32.0f }, { width * 0.12f, 32.0f });
                CHECK (p.getData().slices.front().start > 0 && p.getData().numSamples() == original.numSamples(),
                       "dragging the first numbered tab moves its start from zero");
                undo->onClick();
                CHECK (p.getData().slices.front().start == 0, "one Undo restores the first slice marker");
                const int shared = original.slices[1].start;
                const auto sharedX = width * (float) shared / (float) original.numSamples();
                dragMarker ({ sharedX, lineY }, { sharedX + width * 0.05f, lineY });
                const bool movedShared = p.getData().slices[1].start > shared;
                CHECK (movedShared && p.getData().slices[0].end == p.getData().slices[1].start,
                       "dragging a linked line moves both sides of the boundary");
                if (movedShared) undo->onClick();
                CHECK (p.getData().slices[1].start == shared, "one Undo restores the linked line");

                crop->onClick();
                CHECK (wave->isCropMode() && applyCrop->isVisible() && ! applyCrop->isEnabled(),
                       "Crop starts at the full sample and requires an adjustment before applying");
                dragMarker ({ 15.0f, 32.0f }, { width * 0.10f, 32.0f });
                CHECK (wave->getCropRange().getStart() > 0 && p.getData().numSamples() == original.numSamples(),
                       "dragging the gold In tag previews an inward trim");
                cancelCrop->onClick();
                CHECK (! wave->isCropMode() && p.getData().numSamples() == original.numSamples(),
                       "Cancel leaves the sample intact");

                crop->onClick();
                dragMarker ({ width - 1.0f, lineY }, { width * 0.93f, lineY });
                CHECK (wave->getCropRange().getEnd() < original.numSamples(), "the Out marker drags inward from the right edge");
                const int cropStart = original.slices.front().length() / 2;
                wave->setCropEdge (true, cropStart);
                const auto cropRange = wave->getCropRange();
                applyCrop->onClick();
                const int croppedLength = p.getData().numSamples();
                CHECK (croppedLength == cropRange.getLength() && undo->isEnabled() && ! redo->isEnabled(),
                       "applying both crop edges enables Undo immediately");
                CHECK (p.getData().slices.size() == original.slices.size() && p.getData().slices.front().start == 0
                       && p.getData().slices[1].start == shared - cropStart && p.getData().slices.back().end == croppedLength
                       && std::equal (p.getData().audio.getReadPointer (0), p.getData().audio.getReadPointer (0) + croppedLength,
                                      original.audio.getReadPointer (0, cropStart)),
                       "crop keeps audio across slices and rebases the remaining chop boundaries");
                undo->onClick();
                const auto& restoredAudio = p.getData().audio;
                const auto& restoredSlices = p.getData().slices;
                const bool restoredBoundaries = std::equal (restoredSlices.begin(), restoredSlices.end(),
                                                            original.slices.begin(), original.slices.end(),
                    [] (const Slice& a, const Slice& b)
                    {
                        return a.start == b.start && a.end == b.end && a.reverse == b.reverse
                            && a.muteGroup == b.muteGroup && juce::approximatelyEqual (a.tuneSemis, b.tuneSemis);
                    });
                CHECK (p.getData().numSamples() == original.numSamples() && restoredBoundaries
                       && std::equal (restoredAudio.getReadPointer (0), restoredAudio.getReadPointer (0) + restoredAudio.getNumSamples(),
                                      original.audio.getReadPointer (0))
                       && redo->isEnabled(), "Undo restores the waveform and slices after cropping");
                redo->onClick();
                CHECK (p.getData().numSamples() == croppedLength, "Redo reapplies the crop");
                undo->onClick();
            }
        }

        juce::MemoryBlock state;
        p.getStateInformation (state);
        SliceLabProcessor q;
        q.setStateInformation (state.getData(), (int) state.getSize());
        const auto& qd = q.getData();
        CHECK (qd.numSamples() == 44100 && qd.slices.size() == 4, "state restores audio and slices");
        CHECK (qd.slices[2].reverse && qd.slices[2].tuneSemis == 7.0f && qd.slices[2].muteGroup == 3,
               "state restores per-slice settings");
        const float diff = std::abs (qd.audio.getSample (0, 12000) - p.getData().audio.getSample (0, 12000));
        CHECK (diff < 1e-5f, "embedded audio round-trips (state " + std::to_string (state.getSize() / 1024) + " KB)");

        // Drag and drop: as a file list (Finder / Splice / Live) and as a file:// URL in text
        {
            // a 10 s file, long enough that the overview strip uses the peak cache
            const auto longFile = tmp.getSiblingFile ("slicelab_long.wav");
            {
                longFile.deleteFile();
                const auto loop = makeDrumLoop ({ 0, 100000, 200000, 300000 }, 441000);
                std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (longFile);
                juce::WavAudioFormat wav;
                auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (SR).withNumChannels (2).withBitsPerSample (16));
                w->writeFromAudioSampleBuffer (loop, 0, loop.getNumSamples());
            }
            SliceLabProcessor r;
            std::unique_ptr<juce::AudioProcessorEditor> ed (r.createEditor());
            auto* target = dynamic_cast<juce::FileDragAndDropTarget*> (ed.get());
            CHECK (target != nullptr && target->isInterestedInFileDrag ({ longFile.getFullPathName() }), "editor accepts file drags");
            target->filesDropped ({ longFile.getFullPathName() }, 10, 10);
            CHECK (r.getData().numSamples() == 441000, "dropping a file loads it");
            longFile.deleteFile();
            // Regression: Live crashed when the editor repainted right after a drop, before its timer ran
            ed->setSize (1080, 720);
            const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
            CHECK (img.isValid(), "repaint straight after a drop doesn't crash");

            SliceLabProcessor t;
            std::unique_ptr<juce::AudioProcessorEditor> ed2 (t.createEditor());
            auto* textTarget = dynamic_cast<juce::TextDragAndDropTarget*> (ed2.get());
            const auto url = juce::URL (tmp).toString (false);
            CHECK (textTarget != nullptr && textTarget->isInterestedInTextDrag (url), "editor accepts file:// text drags");
            textTarget->textDropped (url, 10, 10);
            CHECK (t.getData().numSamples() == 44100, "dropping a file:// URL loads it");
            CHECK (! textTarget->isInterestedInTextDrag ("hello"), "ignores plain text drags");
            CHECK (t.isAudioFileExtension (juce::File ("/x/Kick.AIF")), "recognises aif extensions");
           #if JUCE_MAC   // m4a is read by Core Audio; JUCE has no m4a reader elsewhere
            CHECK (t.isAudioFileExtension (juce::File ("/x/a.m4a")), "recognises m4a extensions");
           #endif
        }

        std::cout << "Pitch and tempo in the plugin\n";
        {
            SliceLabProcessor pp;
            pp.setPlayConfigDetails (0, 2, SR, 512);
            pp.prepareToPlay (SR, 512);
            juce::String perr;
            pp.loadFile (tmp, perr);
            ChopSettings ps; ps.mode = ChopMode::regions; ps.regions = 4;
            pp.chop (ps);
            CHECK (! pp.isTuneActive(), "a new sample plays at its own tempo and pitch");
            pp.setOriginalBpm (120.0);
            pp.setOriginalKey (makeKey (9, true));
            pp.setTargetBpm (60.0);
            CHECK (pp.waitForRender (10000), "tempo change renders in the background");
            pp.setSemitones (2);
            CHECK (pp.getCurrentKey() == makeKey (11, true), "A min +2 st plays in B min");
            pp.setPreserveKey (false);
            CHECK (std::abs (pp.getPitchShiftSemis() - (2.0 - 12.0)) < 1e-9, "Preserve key off: half speed is an octave down");
            pp.setPreserveKey (true);
            CHECK (pp.waitForRender (10000) && pp.getCurrentKey() == makeKey (11, true), "Preserve key on: key stays B min at any tempo");

            // slice 2 now starts at 2x its edited position in the half-speed render
            juce::AudioBuffer<float> pout (2, 512);
            juce::MidiBuffer m;
            m.addEvent (juce::MidiMessage::noteOn (1, 37, 1.0f), 0);
            pp.processBlock (pout, m);
            const auto& sl = pp.getData().slices[1];
            int head = -1;
            for (auto& v : pp.voicePlayheads) if (v.load() >= 0) head = v.load();
            CHECK (head >= sl.start && head < sl.start + 512, "playhead is shown at the slice's place in the edited sample");
            int len = 0;
            for (int i = 0; i < 400; ++i)
            {
                juce::MidiBuffer none;
                pp.processBlock (pout, none);
                if (pout.getMagnitude (0, 512) > 1e-4f) len += 512; else if (len > 0) break;
            }
            CHECK (len > (sl.end - sl.start) * 2 - 4000, "slice plays twice as long at half the tempo (" + std::to_string (len) + " samples)");

            juce::String terr2;
            const int ti = pp.sliceToNewTrack (terr2);
            CHECK (ti == 0 && pp.getTrack (0).sample.numSamples() == 88200
                   && pp.getTrack (0).sample.slices[1].start == sl.start * 2,
                   "slice to new track keeps the tempo and pitch you hear");

            juce::MemoryBlock pst;
            pp.getStateInformation (pst);
            SliceLabProcessor pq;
            pq.setStateInformation (pst.getData(), (int) pst.getSize());
            const auto& qt = pq.getTune();
            CHECK (qt.originalBpm == 120.0 && qt.targetBpm == 60.0 && qt.semitones == 2 && qt.preserveKey
                   && qt.originalKey == makeKey (9, true), "key, tempo and pitch are saved with the set");
            CHECK (pq.waitForRender (10000), "reopened set re-renders");

            pp.setSemitones (60);
            CHECK (pp.getTune().semitones == 48, "pitch stops at +4 octaves");
            pp.setSemitones (-60);
            CHECK (pp.getTune().semitones == -48, "pitch stops at -4 octaves");
            pp.setTargetBpm (5.0);
            CHECK (std::abs (pp.getTune().targetBpm - 12.0) < 1e-9, "tempo stops at 10% of the original (120 -> 12 BPM)");
            pp.setTargetBpm (500.0);
            CHECK (std::abs (pp.getTune().targetBpm - 240.0) < 1e-9, "tempo stops at 200% of the original (120 -> 240 BPM)");
            pp.setSemitones (2);
            pp.setTargetBpm (60.0);
            {
                // the strip's dials drive the same settings
                pp.viewMode = 0;   // the Edit page's Chop tab (a fresh start opens on the Sample tab)
                std::unique_ptr<juce::AudioProcessorEditor> ped (pp.createEditor());
                TuneStrip* strip = nullptr;
                for (auto* c : ped->getChildren()) if (auto* ts = dynamic_cast<TuneStrip*> (c)) strip = ts;
                std::vector<Dial*> dials;
                if (strip != nullptr)
                    for (auto* c : strip->getChildren()) if (auto* d = dynamic_cast<Dial*> (c)) dials.push_back (d);
                CHECK (strip != nullptr && strip->isVisible() && dials.size() == 2, "sample edit view shows the key and tempo strip with 2 dials");
                if (dials.size() == 2)
                {
                    CHECK (dials[0]->getValue() == 2.0 && std::abs (dials[1]->getValue() - 60.0) < 1e-9
                           && dials[1]->getHome() == 120.0, "dials show the current pitch and tempo; tempo's 12 o'clock is the original BPM");
                    dials[0]->setValue (-7, true);
                    dials[1]->setValue (180, true);
                    CHECK (pp.getTune().semitones == -7 && pp.getTune().targetBpm == 180.0, "turning the dials sets pitch and tempo");
                    CHECK (std::abs (dials[1]->getTurn() - 0.5) < 1e-9, "180 BPM on a 120 BPM sample is halfway right");
                    dials[1]->setValue (66, true);
                    CHECK (std::abs (dials[1]->getTurn() + 0.5) < 1e-9, "66 BPM (55%) is halfway left");
                    dials[1]->setValue (1, true);
                    CHECK (pp.getTune().targetBpm == 12.0, "the tempo dial stops at 10%");
                    dials[0]->setValue (99, true);
                    CHECK (pp.getTune().semitones == 48, "the pitch dial stops at +48");
                }
            }
            pp.resetTune();
            CHECK (! pp.isTuneActive() && pp.waitForRender (1000), "reset goes back to the original");
            pp.setTargetBpm (90.0);
            pp.applyEdit ([] (SampleData& d) { ops::reverse (d, 0, d.numSamples()); });
            CHECK (pp.waitForRender (10000), "editing the sample re-renders it at the new tempo");
        }

        std::cout << "Tracks\n";
        {
            SliceLabProcessor tp;
            tp.setPlayConfigDetails (0, 2, SR, 512);
            tp.prepareToPlay (SR, 512);
            juce::String terr;
            tp.loadFile (tmp, terr);
            ChopSettings ts; ts.mode = ChopMode::threshold; ts.sensitivity = 50.0f;
            tp.chop (ts);
            tp.setSliceParams (1, [] (Slice& sl) { sl.tuneSemis = 5.0f; });

            CHECK (tp.sliceToNewTrack (terr) == 0 && tp.getNumTracks() == 1, "slice to new track creates track 1");
            const auto& t0 = tp.getTrack (0);
            bool inOrder = true;
            for (int i = 0; i < 4; ++i)
                inOrder = inOrder && t0.padChop[(size_t) i] == i && t0.pads[(size_t) i].start == tp.getData().slices[(size_t) i].start;
            CHECK (inOrder && ! t0.padHasChop (4), "chops go on pads 1-4 in order, pad 5 empty");
            CHECK (t0.pads[1].tuneSemis == 5.0f, "pads keep each chop's settings");
            CHECK (t0.midiChannel == 2, "track 1 listens on MIDI channel 2 (channel 1 plays what's on screen)");
            CHECK (tp.sliceToNewTrack (terr) == 1 && tp.getTrack (1).midiChannel == 3, "track 2 gets MIDI channel 3");

            juce::AudioBuffer<float> tout (2, 512);
            auto play = [&] (int ch, int note)
            {
                juce::MidiBuffer m;
                m.addEvent (juce::MidiMessage::noteOn (ch, note, 1.0f), 0);
                tp.processBlock (tout, m);
                juce::MidiBuffer off;
                off.addEvent (juce::MidiMessage::allNotesOff (ch), 0);
                tp.processBlock (tout, off);
            };
            const auto c0 = tp.getTriggerCount (0, 2), c1 = tp.getTriggerCount (1, 2), ce = tp.getTriggerCount (-1, 2);
            play (2, 38);
            CHECK (tp.getTriggerCount (0, 2) == c0 + 1 && tp.getTriggerCount (1, 2) == c1 && tp.getTriggerCount (-1, 2) == ce,
                   "note on ch 2 plays track 1 pad 3 only");
            play (3, 38);
            CHECK (tp.getTriggerCount (1, 2) == c1 + 1 && tp.getTriggerCount (0, 2) == c0 + 1, "note on ch 3 plays track 2");
            play (5, 38);
            CHECK (tp.getTriggerCount (-1, 2) == ce + 1, "an unused channel plays the sample editor");
            play (1, 38);
            CHECK (tp.getTriggerCount (-1, 2) == ce + 2 && tp.getTriggerCount (0, 2) == c0 + 1,
                   "in Sample edit, your pads (ch 1) play the program on screen, not track 1");
            tp.viewMode = 1;
            tp.currentTrack = 1;
            play (1, 38);
            CHECK (tp.getTriggerCount (1, 2) == c1 + 2 && tp.getTriggerCount (0, 2) == c0 + 1,
                   "on the Tracks page, your pads play the track shown (track 2)");
            tp.currentTrack = 0;
            play (1, 38);
            CHECK (tp.getTriggerCount (0, 2) == c0 + 2, "and track 1 when it's shown");
            tp.viewMode = 0;

            {
                juce::MidiBuffer m;
                m.addEvent (juce::MidiMessage::noteOn (2, 36, 1.0f), 0);
                m.addEvent (juce::MidiMessage::noteOn (3, 36, 1.0f), 0);
                tout.clear();
                tp.processBlock (tout, m);
                int s0 = 0, s1 = 0;
                for (size_t v = 0; v < tp.voicePlayheads.size(); ++v)
                    if (tp.voicePlayheads[v].load() >= 0)
                    { if (tp.voiceSources[v].load() == 0) ++s0; if (tp.voiceSources[v].load() == 1) ++s1; }
                CHECK (s0 >= 1 && s1 >= 1 && tout.getMagnitude (0, 512) > 0.01f, "both tracks play at the same time");
                juce::MidiBuffer off;
                off.addEvent (juce::MidiMessage::allNotesOff (2), 0);
                tp.processBlock (tout, off);
            }

            const auto cu = tp.getTriggerCount (1, 3);
            tp.uiNoteOn (1, 3, 0.8f);
            tp.processBlock (tout, midi);
            tp.uiNoteOff (1, 3);
            tp.processBlock (tout, midi);
            CHECK (tp.getTriggerCount (1, 3) == cu + 1, "on-screen pad plays its own track");

            tp.assignChopToPad (0, 0, 3);
            tp.assignChopToPad (0, 7, 1);
            CHECK (tp.getTrack (0).padChop[0] == 3 && tp.getTrack (0).pads[0].start == tp.getTrack (0).sample.slices[3].start,
                   "reassign chop 4 to pad 1");
            CHECK (tp.getTrack (0).padHasChop (7), "put chop 2 on empty pad 8");
            tp.setTrackPadParams (0, 7, [] (Slice& sl) { sl.reverse = true; sl.gainDb = -6.0f; });
            tp.setTrackChannel (1, 10);
            tp.renameTrack (1, "Drums B");

            const float before = tp.getTrack (0).sample.audio.getSample (0, 100);
            tp.applyEdit ([] (SampleData& d) { ops::reverse (d, 0, d.numSamples()); });
            CHECK (tp.getTrack (0).sample.audio.getSample (0, 100) == before, "editing the sample later leaves tracks alone");

            juce::MemoryBlock st;
            tp.getStateInformation (st);
            SliceLabProcessor tq;
            tq.setStateInformation (st.getData(), (int) st.getSize());
            CHECK (tq.getNumTracks() == 2, "state restores both tracks");
            if (tq.getNumTracks() == 2)
            {
                const auto& a = tq.getTrack (0);
                const auto& b = tq.getTrack (1);
                CHECK (a.padChop[0] == 3 && a.padChop[7] == 1 && a.pads[7].reverse && a.pads[7].gainDb == -6.0f,
                       "state restores pad assignments and pad settings");
                CHECK (b.midiChannel == 10 && b.name == "Drums B" && b.sample.numSamples() == 44100,
                       "state restores track name, channel and audio");
            }
            {
                // sets saved before channel 1 played the screen: a track on channel 1 moves to a free one
                auto root = juce::ValueTree::readFromData (st.getData(), st.getSize());
                root.getChildWithName ("TRACKS").getChild (0).setProperty ("channel", 1, nullptr);
                juce::MemoryBlock old;
                juce::MemoryOutputStream mos (old, false);
                root.writeToStream (mos);
                mos.flush();
                SliceLabProcessor to;
                to.setStateInformation (old.getData(), (int) old.getSize());
                CHECK (to.getNumTracks() == 2 && to.getTrack (0).midiChannel == 2 && to.getTrack (1).midiChannel == 10,
                       "an older set's track on channel 1 moves to channel 2");
            }

            const auto tf = tmp.getSiblingFile ("slicelab_test.slicetrack");
            tf.deleteFile();
            CHECK (tp.saveTrackToFile (0, tf, terr) && tf.existsAsFile(), "save track to .slicetrack file");
            const int li = tp.loadTrackFromFile (tf, terr);
            CHECK (li == 2 && tp.getNumTracks() == 3, "load .slicetrack as track 3");
            if (li == 2)
            {
                const auto& l = tp.getTrack (2);
                CHECK (l.padChop[0] == 3 && l.pads[7].reverse && l.sample.slices.size() == 4
                       && std::abs (l.sample.audio.getSample (0, 12000) - tp.getTrack (0).sample.audio.getSample (0, 12000)) < 1e-5f,
                       "loaded track matches the saved one");
                CHECK (l.midiChannel == 3, "loaded track takes the next free channel (3)");
            }
            const auto junk = tmp.getSiblingFile ("slicelab_junk.slicetrack");
            junk.replaceWithText ("nope");
            CHECK (tp.loadTrackFromFile (junk, terr) < 0 && tp.getNumTracks() == 3, "rejects a bad track file");
            junk.deleteFile();
            tf.deleteFile();

            tp.deleteTrack (0);
            CHECK (tp.getNumTracks() == 2 && tp.getTrack (0).name == "Drums B", "delete track 1");
            for (int i = 0; i < 20; ++i) tp.sliceToNewTrack (terr);
            CHECK (tp.getNumTracks() == SliceLabProcessor::kMaxTracks && terr.isNotEmpty(), "stops at 16 tracks");
            {
                // channels: 16 tracks, 15 track channels, and the Drums (10) and Bass (16) listen on two of them
                const auto conflicts = tp.midiChannelConflicts();
                CHECK (conflicts.joinIntoString ("|").contains ("Track 1 is on the Drums' MIDI ch 10"),
                       "a track put on the Drums' channel is reported (" + conflicts.joinIntoString ("; ").toStdString() + ")");
                SliceLabProcessor mp;
                mp.loadFile (tmp, terr);
                mp.chop (ts);
                for (int i = 0; i < SliceLabProcessor::kMaxTracks; ++i) mp.sliceToNewTrack (terr);
                std::set<int> seen;
                bool distinct = true, clearOfDrumsAndBass = true;
                int without = 0;
                for (int i = 0; i < mp.getNumTracks(); ++i)
                {
                    const int ch = mp.getTrack (i).midiChannel;
                    if (ch == 0) { ++without; continue; }
                    distinct = distinct && seen.insert (ch).second;
                    clearOfDrumsAndBass = clearOfDrumsAndBass && ch != mp.drumChannel.load() && ch != mp.bassChannel.load();
                }
                CHECK (mp.getNumTracks() == 16 && distinct && clearOfDrumsAndBass && without == 3,
                       "new tracks never share a channel or take the Drums' or Bass's: 13 get one, 3 get none ("
                       + std::to_string (without) + " without)");
                CHECK (mp.trackChannelText (15) == "no MIDI channel" && mp.trackChannelText (0) == "MIDI ch 2",
                       "the screen says which tracks have no channel");
                CHECK (mp.midiChannelConflicts().size() == 3, "and lists them");
                CHECK (mp.trackChannelClash (0).isEmpty() && mp.trackChannelClash (15).isEmpty(),
                       "a track on its own channel, or on none, clashes with nothing");
                mp.setTrackChannel (1, mp.drumChannel.load());
                mp.setTrackChannel (2, mp.getTrack (0).midiChannel);
                CHECK (mp.trackChannelClash (1).contains ("the Drums' channel too")
                           && mp.trackChannelClash (2) == "shared with track 1: its notes play them all"
                           && mp.trackChannelClash (0).contains ("track 3"),
                       "choosing a channel says what it clashes with: " + mp.trackChannelClash (1).toStdString()
                           + " / " + mp.trackChannelClash (2).toStdString());
                juce::MemoryBlock saved;
                mp.getStateInformation (saved);
                SliceLabProcessor back;
                back.setStateInformation (saved.getData(), (int) saved.getSize());
                CHECK (back.getNumTracks() == 16 && back.getTrack (15).midiChannel == 0 && back.getTrack (12).midiChannel == 15,
                       "no channel saves and loads as no channel");
            }

            // the editor's SLICE TO NEW TRACK button
            SliceLabProcessor ep;
            ep.loadFile (tmp, terr);
            ep.chop (ts);
            std::unique_ptr<juce::AudioProcessorEditor> eed (ep.createEditor());
            for (auto* c : eed->getChildren())
                if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getButtonText() == "Slice to new track")
                    b->onClick();
            CHECK (ep.getNumTracks() == 1 && ep.viewMode == 1, "SLICE TO NEW TRACK button makes a track and shows it");
            const auto timg = eed->createComponentSnapshot (eed->getLocalBounds(), true, 1.0f);
            CHECK (timg.isValid(), "tracks view paints");
            ep.deleteTrack (0);
            const auto timg2 = eed->createComponentSnapshot (eed->getLocalBounds(), true, 1.0f);
            CHECK (timg2.isValid() && ep.getNumTracks() == 0, "tracks view paints with no tracks");
        }

        std::cout << "Shared playback controls\n";
        {
            SliceLabProcessor tp;
            tp.setPlayConfigDetails (0, 2, SR, 512);
            tp.prepareToPlay (SR, 512);
            juce::String error;
            CHECK (tp.loadFile (tmp, error) && tp.sliceToNewTrack (error) == 0 && tp.sliceToNewTrack (error) == 1,
                   "load two tracks for the shared transport");
            if (tp.getNumTracks() == 2)
            {
                const int first = tp.getTrack (0).uid, second = tp.getTrack (1).uid;
                tp.currentTrack = 1;
                tp.viewMode = 1;
                auto trackLane = [] (int uid)
                {
                    seq::Lane lane;
                    lane.kind = seq::LaneKind::trackPad;
                    lane.trackUid = uid;
                    lane.steps[0].on = true;
                    return lane;
                };
                tp.editSequencer ([&] (seq::Sequencer& s)
                {
                    s.pattern().lanes.push_back (trackLane (first));
                    s.pattern().lanes.push_back (trackLane (second));
                    s.pattern().lanes[1].steps[0].on = true;
                    s.patterns[1].lanes.push_back (trackLane (first));
                });
                tp.editSequencer ([&] (seq::Sequencer& s)
                {
                    for (auto& row : s.song.rows)
                        if (row.kind == seq::RowKind::track && row.trackUid == first) row.blocks.push_back ({ 1, 0, 1 });
                });
                std::unique_ptr<juce::AudioProcessorEditor> editor (tp.createEditor());
                juce::Button *playButton = nullptr, *stopButton = nullptr, *undoButton = nullptr;
                SegmentedControl* pages = nullptr;
                for (auto* child : editor->getChildren())
                {
                    if (auto* button = dynamic_cast<juce::Button*> (child))
                    {
                        if (button->getButtonText() == "Play") playButton = button;
                        if (button->getButtonText() == "Stop") stopButton = button;
                        if (button->getButtonText() == "Undo") undoButton = button;
                    }
                    if (pages == nullptr) pages = dynamic_cast<SegmentedControl*> (child);
                }
                CHECK (playButton && stopButton && undoButton && pages, "the shared controls are in the editor banner");
                if (playButton && stopButton && undoButton && pages)
                {
                    juce::AudioBuffer<float> out (2, 512);
                    juce::MidiBuffer midi;
                    const auto playBounds = playButton->getBounds(), stopBounds = stopButton->getBounds();
                    CHECK (playBounds.getY() == undoButton->getY() && stopBounds.getY() == undoButton->getY(),
                           "Play and Stop sit beside Undo in the banner");
                    // on Tracks the master Play loops the selected track's working pattern (empty here)
                    playButton->onClick();
                    tp.processBlock (out, midi);
                    CHECK (tp.getSequencer().getSongBeat() < 0.0 && tp.getSequencer().isRunning() && tp.getTriggerCount (0, 0) == 0
                           && tp.getTriggerCount (1, 0) == 0, "Play on Tracks loops the track's working pattern, not the Grid");
                    stopButton->onClick();
                    tp.processBlock (out, midi);
                    // the Grid page's Play plays the arrangement, and it keeps playing on other pages
                    pages->setSelected (pageButton (8), true);
                    playButton->onClick();
                    tp.processBlock (out, midi);
                    CHECK (tp.getSequencer().getSongBeat() >= 0.0 && tp.getTriggerCount (0, 0) == 1 && tp.getTriggerCount (1, 0) == 0,
                           "Play on the Grid plays the arrangement, not the selected track");
                    for (int page : { 4, 5 })
                    {
                        pages->setSelected (pageButton (page), true);
                        CHECK (playButton->getBounds() == playBounds && stopButton->getBounds() == stopBounds
                               && stopButton->isEnabled() && tp.getSequencer().toolbarTarget() == seq::Sequencer::toolbarGrid,
                               "the Grid keeps playing across Bass and Drums");
                    }
                    stopButton->onClick();
                    tp.processBlock (out, midi);
                    CHECK (! tp.getSequencer().isRunning() && out.getMagnitude (300, 212) < 1.0e-6f,
                           "banner Stop cuts the sequenced audio");
                    pages->setSelected (pageButton (5), true);
                    playButton->onClick();
                    tp.processBlock (out, midi);
                    CHECK (tp.getSequencer().getSongBeat() < 0.0 && tp.getSequencer().isRunning() && tp.getSequencer().toolbarTarget() == 0
                           && tp.getTriggerCount (0, 0) == 1 && playButton->getToggleState() == false,
                           "Play on Drums loops its working pattern, not the Grid (even with the Grid empty of drums)");
                    stopButton->onClick();
                    tp.processBlock (out, midi);

                    pages->setSelected (pageButton (8), true);
                    CHECK (playButton->getBounds() == playBounds && stopButton->getBounds() == stopBounds,
                           "Grid uses the same banner buttons");
                    playButton->onClick();
                    tp.processBlock (out, midi);
                    CHECK (tp.getSequencer().getSongBeat() >= 0.0 && tp.getTriggerCount (0, 0) == 2
                           && tp.getTriggerCount (1, 0) == 0,
                           "Grid Play emits the arranged pattern without adding the selected track's hits");
                    stopButton->onClick();
                    tp.processBlock (out, midi);
                    CHECK (! tp.getSequencer().isRunning(), "banner Stop stops the Grid arrangement");

                    auto& sq = tp.getSequencerUnlocked();
                    std::array<seq::Event, 8> events {};
                    CHECK (sq.process (512, SR, 120, true, 0, events.data(), 8) == 0,
                           "a stopped Grid stays silent while Live runs");
                    playButton->onClick();
                    CHECK (sq.process (512, SR, 120, true, 0, events.data(), 8) == 1 && events[0].trackUid == first,
                           "Grid Play resumes the arrangement with Live's clock");
                }
            }
        }

        std::cout << "Banner recording source\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            juce::String error;
            p.loadFile (tmp, error);
            p.sliceToNewTrack (error);
            p.sliceToNewTrack (error);
            CHECK (p.getNumTracks() == 2, "created two tracks for the recording source checks");
            if (p.getNumTracks() == 2)
            {
                const int first = p.getTrack (0).uid;
                const int second = p.getTrack (1).uid;
                p.currentTrack = 1;
                p.viewMode = 1;
                p.editSequencer ([second] (seq::Sequencer& s)
                {
                    s.takeBars = 1;
                    auto& lanes = s.pattern().lanes;
                    seq::Lane track;
                    track.kind = seq::LaneKind::trackPad;
                    track.trackUid = second;
                    for (int step = 0; step < 16; ++step) track.steps[(size_t) step].on = true;
                    lanes.push_back (track);
                });
                std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
                juce::Button *rec = nullptr, *playButton = nullptr, *stopButton = nullptr;
                SegmentedControl* pages = nullptr;
                for (auto* child : editor->getChildren())
                {
                    if (auto* button = dynamic_cast<juce::Button*> (child))
                    {
                        if (button->getButtonText() == "Rec") rec = button;
                        if (button->getButtonText() == "Play") playButton = button;
                        if (button->getButtonText() == "Stop") stopButton = button;
                    }
                    if (pages == nullptr) pages = dynamic_cast<SegmentedControl*> (child);
                }
                CHECK (rec && playButton && stopButton && pages && rec->getY() == stopButton->getY(),
                       "Rec sits next to Play and Stop on the banner");
                if (rec && playButton && stopButton && pages)
                {
                    auto& sq = p.getSequencerUnlocked();
                    juce::AudioBuffer<float> io (2, 512);
                    auto advance = [&] (seq::TakeState target)
                    {
                        for (int block = 0; block < 600 && sq.getTakeState() != target; ++block)
                        {
                            juce::MidiBuffer none;
                            p.processBlock (io, none);
                        }
                        return sq.getTakeState() == target;
                    };
                    auto sendMixedHits = [&]
                    {
                        juce::MidiBuffer midi;
                        midi.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0);
                        midi.addEvent (juce::MidiMessage::noteOn (2, 36, 1.0f), 16);
                        midi.addEvent (juce::MidiMessage::noteOn (3, 36, 1.0f), 32);
                        midi.addEvent (juce::MidiMessage::noteOn (10, 36, 1.0f), 48);
                        midi.addEvent (juce::MidiMessage::noteOn (16, 48, 1.0f), 64);
                        midi.addEvent (juce::MidiMessage::noteOff (1, 36), 256);
                        midi.addEvent (juce::MidiMessage::noteOff (16, 48), 272);
                        p.processBlock (io, midi);
                        p.drainRecordedHits();
                    };
                    auto onlyPart = [&] (seq::RowKind kind, int uid)
                    {
                        const auto parts = seq::partsOf (sq.patterns[(size_t) sq.lastTake.load()]);
                        return parts.size() == 1 && parts[0].kind == kind && parts[0].trackUid == uid;
                    };

                    juce::MidiBuffer empty;
                    CHECK (playButton->isEnabled(), "on Tracks the master Play is on even with nothing on the Grid (it loops the working pattern)");
                    pages->setSelected (pageButton (4), true);
                    CHECK (rec->isEnabled(), "Bass has access to banner Rec");
                    rec->onClick();
                    CHECK (advance (seq::TakeState::recording), "the Bass take counts in and records");
                    sendMixedHits();
                    const auto bassParts = seq::partsOf (sq.bassWork);   // the Bass page records into its working pattern
                    CHECK (bassParts.size() == 1 && bassParts[0].kind == seq::RowKind::bass, "the Bass take excludes drums and track input");
                    CHECK (! sq.recordCutoff (80), "a Bass take cannot capture drum cutoff automation");
                    rec->onClick();   // the Bass page's Rec overdubs until Rec again
                    p.processBlock (io, empty);
                    CHECK (sq.getTakeState() == seq::TakeState::idle && sq.isRunning() && sq.toolbarTarget() == 0,
                           "Rec again ends the recording, and the pattern keeps looping without a Play click");
                    pages->setSelected (pageButton (5), true);
                    CHECK (stopButton->isEnabled(), "Stop is enabled while the pattern loops");
                    stopButton->onClick();
                    p.processBlock (io, empty);
                    CHECK (! sq.isRunning(), "Stop ends the automatic loop directly");

                    CHECK (p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::drum, 0 }) >= 0
                           && advance (seq::TakeState::recording), "the live-drums recording option arms a take");
                    sendMixedHits();
                    CHECK (onlyPart (seq::RowKind::drums, 0), "the live Drums take excludes bass and track input");
                    stopButton->onClick();
                    p.processBlock (io, empty);

                    pages->setSelected (pageButton (8), true);
                    p.currentTrack = 0;
                    rec->onClick();
                    CHECK (advance (seq::TakeState::recording), "the Grid can arm a take for the selected track");
                    p.currentTrack = 1;
                    pages->setSelected (pageButton (3), true);
                    sendMixedHits();
                    CHECK (onlyPart (seq::RowKind::track, first), "the track take stays locked after changing tracks");
                    stopButton->onClick();
                }
            }
        }

        std::cout << "Edit page Rec: the sample becomes a track\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            juce::String error;
            p.loadFile (tmp, error);
            p.viewMode = 0;
            std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
            juce::Button* rec = nullptr;
            for (auto* child : editor->getChildren())
                if (auto* button = dynamic_cast<juce::Button*> (child); button != nullptr && button->getButtonText() == "Rec") rec = button;
            CHECK (rec != nullptr && p.getNumTracks() == 0 && rec->isEnabled(), "on the Edit page, Rec is there for a chopped sample with no tracks yet");
            if (rec != nullptr)
            {
                rec->onClick();
                const auto source = p.getSequencer().getRecordingSource();
                CHECK (p.getNumTracks() == 1 && p.viewMode.load() == 1 && p.currentTrack.load() == 0
                       && p.getSequencer().getTakeState() != seq::TakeState::idle
                       && source && source->kind == seq::LaneKind::trackPad && source->trackUid == p.getTrack (0).uid,
                       "Rec makes a track of the sample and records its pads on the Tracks page");
                p.getSequencerUnlocked().stopTake();
            }
            CHECK (p.trackOfSampleOnScreen (error) == 0 && p.getNumTracks() == 1,
                   "Rec again uses the track that already plays the sample, rather than making another");
        }

        std::cout << "Rec on the Tracks page records for the Rec menu's take length\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            juce::String error;
            p.loadFile (tmp, error);
            p.sliceToNewTrack (error);
            if (p.getNumTracks() == 1)
            {
                auto& sq = p.getSequencerUnlocked();
                const int uid = p.getTrack (0).uid;
                p.currentTrack = 0;
                p.setTrackWorkMode (true);
                p.editSequencer ([] (seq::Sequencer& s) { s.trackWork.length = 64; });   // a 4-bar page pattern
                sq.takeBars = 8;
                CHECK (p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::trackPad, uid }) == sq.trackWorkIndex()
                       && seq::patternBars (sq.trackWork) == 8, "an 8-bar take makes the empty page pattern 8 bars");
                juce::AudioBuffer<float> io (2, 512);
                juce::MidiBuffer none, hit;
                for (int b = 0; b < 600 && sq.getTakeState() != seq::TakeState::recording; ++b) p.processBlock (io, none);
                hit.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0);
                hit.addEvent (juce::MidiMessage::noteOff (1, 36), 100);
                p.processBlock (io, hit);
                p.drainRecordedHits();
                sq.stopTake();
                const int slot = sq.trackWorkFrom.load();
                CHECK (slot >= 0 && seq::patternBars (sq.patterns[(size_t) slot]) == 8, "the recorded pattern (the one Grid places) is 8 bars");

                // a 1-bar pattern with steps grows to a 2-bar take, repeating what it has; a longer one stays
                p.editSequencer ([] (seq::Sequencer& s) { s.trackWork.length = 16; });
                sq.takeBars = 2;
                p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::trackPad, uid });
                sq.stopTake();
                bool repeated = false;
                for (const auto& l : sq.trackWork.lanes)
                    if (l.trackUid == uid) repeated = l.steps[0].on && l.steps[16].on;
                CHECK (sq.trackWork.length == 32 && repeated, "a shorter pattern grows to the take length, repeating its steps");
                // (Phase 1.1O) that take recorded nothing: the pattern goes back as it was
                p.serviceRecording();
                CHECK (sq.trackWork.length == 16, "a take that recorded nothing gives the pattern back at its own length");
                p.editSequencer ([] (seq::Sequencer& edited) { edited.trackWork.length = 32; });
                sq.takeBars = 1;
                p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::trackPad, uid });
                sq.stopTake();
                CHECK (sq.trackWork.length == 32, "a shorter take never cuts a pattern down");
            }
        }

        std::cout << "The Tracks page's working pattern, one per track\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            juce::String error;
            p.loadFile (tmp, error);
            p.sliceToNewTrack (error);
            p.sliceToNewTrack (error);
            CHECK (p.getNumTracks() == 2, "two tracks");
            if (p.getNumTracks() == 2)
            {
                auto& sq = p.getSequencerUnlocked();
                const int first = p.getTrack (0).uid, second = p.getTrack (1).uid;
                p.currentTrack = 0;
                p.setTrackWorkMode (true);   // as the editor does on the Tracks page
                CHECK (&sq.pattern() == &sq.trackWork && sq.trackWorkUid.load() == first, "the Tracks page shows the selected track's working pattern");
                auto usedSlots = [&sq]
                {
                    int used = 0;
                    for (const auto& pat : sq.patterns) if (! seq::partsOf (pat).empty()) ++used;
                    return used;
                };

                // Rec: the track's pads go straight into a real pattern, the one Seq and Grid show
                sq.takeBars = 1;
                juce::AudioBuffer<float> io (2, 512);
                juce::MidiBuffer none;
                auto record = [&] (int note)
                {
                    CHECK (p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::trackPad, first }) == sq.trackWorkIndex(),
                           "Rec on Tracks records the track's pattern");
                    for (int b = 0; b < 600 && sq.getTakeState() != seq::TakeState::recording; ++b) p.processBlock (io, none);
                    juce::MidiBuffer hit;
                    hit.addEvent (juce::MidiMessage::noteOn (1, note, 1.0f), 0);
                    hit.addEvent (juce::MidiMessage::noteOff (1, note), 100);
                    p.processBlock (io, hit);
                    p.drainRecordedHits();
                    sq.stopTake();
                };
                auto lanesIn = [&sq, first] (int slot)
                {
                    int n = 0;
                    if (slot >= 0)
                        for (const auto& l : sq.patterns[(size_t) slot].lanes)
                            if (l.kind == seq::LaneKind::trackPad && l.trackUid == first) ++n;
                    return n;
                };
                record (36);
                const int a = sq.trackWorkFrom.load();
                CHECK (a >= 0 && usedSlots() == 1 && lanesIn (a) == 1 && seq::partsOf (sq.trackWork).size() == 1,
                       "the recording is a pattern at once: no saving");

                // Undo takes the whole recording back, pattern and all; Rec again starts afresh
                p.undo();
                CHECK (seq::partsOf (sq.trackWork).empty() && usedSlots() == 0, "Undo: the recording is gone from the page and from Seq");
                record (38);
                CHECK (sq.trackWorkFrom.load() >= 0 && usedSlots() == 1 && lanesIn (sq.trackWorkFrom.load()) == 1,
                       "Rec after Undo records a fresh pattern, not on top of the one taken back");
                const int fresh = sq.trackWorkFrom.load();

                // another pass overdubs that same pattern
                record (40);
                CHECK (sq.trackWorkFrom.load() == fresh && usedSlots() == 1 && lanesIn (fresh) == 2, "Rec again adds to the same pattern");

                // deleted on the Seq page: back on Tracks it's empty, and Rec starts again there
                p.setTrackWorkMode (false);
                p.editSequencer ([fresh] (seq::Sequencer& s) { s.deletePattern (fresh); });
                p.setTrackWorkMode (true);
                p.processBlock (io, none);   // the playback stopped with the page, as the audio thread sees it
                CHECK (seq::partsOf (sq.trackWork).empty() && usedSlots() == 0, "a pattern deleted on the Seq page is gone from Tracks too");
                record (36);
                CHECK (usedSlots() == 1 && lanesIn (sq.trackWorkFrom.load()) == 1, "Rec records afresh");
                const int one = sq.trackWorkFrom.load();

                // Start new pattern (Shift+Rec): an empty one; the first keeps its steps
                p.startNewWorkPattern();
                CHECK (sq.trackWorkFrom.load() == -1 && seq::partsOf (sq.trackWork).empty() && usedSlots() == 1 && lanesIn (one) == 1,
                       "Start new pattern: empty, taking no slot until something goes in; the last one stays");
                record (38);
                const int two = sq.trackWorkFrom.load();
                CHECK (two >= 0 && two != one && usedSlots() == 2 && lanesIn (two) == 1 && lanesIn (one) == 1, "recording it makes a second pattern");
                CHECK (p.loadTrackWork (one) && sq.trackWorkFrom.load() == one && seq::partsOf (sq.trackWork).size() == 1,
                       "the arrows open the first again");
                const int a2 = one, b2 = two;

                // a step drawn by hand goes in too
                p.editSequencer ([first] (seq::Sequencer& s)
                {
                    for (auto& l : s.trackWork.lanes)
                        if (l.trackUid == first) { l.steps[7].on = true; break; }
                });
                bool drawn = false;
                for (const auto& l : sq.patterns[(size_t) one].lanes) drawn = drawn || (l.trackUid == first && l.steps[7].on);
                CHECK (drawn, "an edit on the page is in the pattern at once");

                // Clear empties the pattern; it stays the same pattern
                p.clearTrackWork();
                CHECK (seq::partsOf (sq.trackWork).empty() && sq.trackWorkFrom.load() == one && lanesIn (one) == 0 && lanesIn (two) == 1,
                       "Clear empties this pattern only");
                p.undo();
                CHECK (lanesIn (one) == 1 && seq::partsOf (sq.trackWork).size() == 1, "and Undo brings it back");

                // Rec (not Overdub) always records a new pattern; Undo goes back to the one you were on
                {
                    const int usedBefore = usedSlots();
                    CHECK (p.recordNewPattern (error, seq::RecordingSource { seq::LaneKind::trackPad, first }) == sq.trackWorkIndex()
                           && sq.trackWorkFrom.load() == -1 && seq::partsOf (sq.trackWork).empty(), "Rec starts a new, empty pattern");
                    for (int b = 0; b < 600 && sq.getTakeState() != seq::TakeState::recording; ++b) p.processBlock (io, none);
                    juce::MidiBuffer hit;
                    hit.addEvent (juce::MidiMessage::noteOn (1, 40, 1.0f), 0);
                    hit.addEvent (juce::MidiMessage::noteOff (1, 40), 100);
                    p.processBlock (io, hit);
                    p.drainRecordedHits();
                    sq.stopTake();
                    const int made = sq.trackWorkFrom.load();
                    CHECK (made >= 0 && made != one && made != two && usedSlots() == usedBefore + 1 && lanesIn (made) == 1 && lanesIn (one) == 1,
                           "it records into a new pattern; the one you were on is untouched");
                    p.undo();
                    CHECK (sq.trackWorkFrom.load() == one && usedSlots() == usedBefore && seq::partsOf (sq.trackWork).size() == 1,
                           "one Undo takes it back, to the pattern you were on");
                }

                // another track has its own
                p.currentTrack = 1;
                p.syncTrackWork();
                CHECK (sq.trackWorkUid.load() == second && seq::partsOf (sq.trackWork).empty() && sq.trackWorkFrom.load() == -1,
                       "the next track starts on a new pattern of its own");
                p.editSequencer ([second] (seq::Sequencer& s)
                {
                    seq::Lane l;
                    l.kind = seq::LaneKind::trackPad;
                    l.trackUid = second;
                    l.index = 3;
                    l.steps[2].on = true;
                    s.trackWork.lanes.push_back (l);
                });
                const int b = sq.trackWorkFrom.load();
                CHECK (b >= 0 && b != a2 && b != b2 && seq::partsOf (sq.patterns[(size_t) b]).front().trackUid == second, "and its pattern is its own");
                CHECK (p.loadTrackWork (a2) && seq::partsOf (sq.trackWork).empty() && lanesIn (a2) == 1,
                       "the first track's pattern brings none of its pads here, and isn't changed");
                p.loadTrackWork (b);

                juce::MemoryBlock state;
                p.getStateInformation (state);

                p.currentTrack = 0;
                p.syncTrackWork();
                CHECK (sq.trackWorkUid.load() == first && seq::partsOf (sq.trackWork).size() == 1 && sq.trackWorkFrom.load() == one,
                       "back on the first track, it's on its pattern as it was");

                SliceLabProcessor q;
                q.setStateInformation (state.getData(), (int) state.getSize());
                auto& qs = q.getSequencerUnlocked();
                bool firstKept = false;
                for (const auto& w : qs.trackWorkParked) firstKept = firstKept || (w.uid == q.getTrack (0).uid && w.from == one);
                CHECK ((qs.trackWorkUid.load() == q.getTrack (1).uid && qs.trackWorkFrom.load() == b) && firstKept,
                       "a saved set keeps the pattern each track is on");

                p.setTrackWorkMode (false);
                CHECK (&sq.pattern() != &sq.trackWork, "leaving Tracks, the slots are on screen again");
            }
        }

        std::cout << "Erase: held pads clear their steps as the playhead passes\n";
        {
            // the Sequencer's part: one lane's step, its hits too, wrapped by the lane's length
            seq::Sequencer s;
            s.patterns[3].lanes = seq::Sequencer::defaultLanes();
            auto& kick = s.patterns[3].lanes[1];
            kick.length = 4;
            kick.steps[1].on = true;
            kick.addHit ({ 1, 0.2, 0.0, 1.0f, 36 });
            s.patterns[3].lanes[2].steps[1].on = true;
            CHECK (s.eraseStep ({ seq::LaneKind::drum, 0, 0, 3, 9 }) && ! kick.steps[1].on && kick.hitsAt (1).empty()
                   && s.patterns[3].lanes[2].steps[1].on, "step 9 of a 4-step kick lane is its step 1: cleared, hits and all; the snare keeps its own");
            CHECK (! s.eraseStep ({ seq::LaneKind::drum, 0, 0, 3, 9 }), "erasing an empty step changes nothing");
            CHECK (! s.eraseStep ({ seq::LaneKind::chop, 5, 0, 3, 0 }) && ! s.eraseStep ({ seq::LaneKind::drum, 0, 0, 99, 0 })
                   && ! s.eraseStep ({ seq::LaneKind::drum, 0, 0, s.drumWorkIndex(), 0 }),
                   "no lane, no pattern, or the working pattern while the Drums page is shut: nothing");

            // the processor's part: Erase held, a pad held while the pattern plays
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            p.viewMode = SliceLabProcessor::kDrumPage;   // every free channel plays the drums, from Low Key up
            p.editSequencer ([] (seq::Sequencer& q)
            {
                q.current = 0;
                auto& pat = q.patterns[0];
                pat = seq::Pattern{};
                pat.lanes = seq::Sequencer::defaultLanes();
                for (int i = 0; i < 16; ++i) pat.lanes[1].steps[(size_t) i].on = pat.lanes[2].steps[(size_t) i].on = true;
            }, false);
            auto& sq = p.getSequencerUnlocked();
            juce::AudioBuffer<float> io (2, 512);
            const int kickNote = p.getRootNote();   // pad 1: the kick
            auto run = [&] (int blocks, juce::MidiBuffer midi = {})
            {
                for (int b = 0; b < blocks; ++b) { p.processBlock (io, midi); midi.clear(); }
                p.drainErased();
            };
            auto kicks = [&]
            {
                juce::String on;
                for (int i = 0; i < 16; ++i) on << (sq.pattern().lanes[1].steps[(size_t) i].on ? "x" : ".");
                return on;
            };
            const juce::String full ("xxxxxxxxxxxxxxxx");

            p.setErase (true);
            juce::MidiBuffer press;
            press.addEvent (juce::MidiMessage::noteOn (2, kickNote, 1.0f), 0);
            run (1, press);
            CHECK (kicks() == full, "stopped, Erase does nothing");
            p.setErase (false);

            sq.setInternalPlay (true);
            run (2);
            const bool couldUndo = p.canUndo();
            p.setErase (true);
            const int firstStep = sq.getStep();
            run (1, press);
            const double samplesPerStep = SR * 60.0 / p.getPlayingBpm() / 4.0;
            run ((int) std::ceil (3.5 * samplesPerStep / 512.0));   // hold it for about 3 more steps
            juce::MidiBuffer release;
            release.addEvent (juce::MidiMessage::noteOff (2, kickNote), 0);
            run (1, release);
            const auto afterHold = kicks();
            run ((int) std::ceil (3.0 * samplesPerStep / 512.0));   // let go: no more erasing
            const int cleared = afterHold.removeCharacters ("x").length();
            CHECK (cleared >= 4 && cleared <= 6 && kicks() == afterHold, "holding the kick pad clears the kick steps it plays through, and stops when let go: " + afterHold);
            const int pressedOn = (afterHold + afterHold).indexOf (juce::String::repeatedString (".", cleared)) % 16;
            CHECK (pressedOn >= 0 && (pressedOn == firstStep % 16 || pressedOn == (firstStep + 1) % 16),
                   "in one run, from the step it was pressed on (" + juce::String (firstStep % 16) + ")");
            bool snaresKept = true;
            for (int i = 0; i < 16; ++i) snaresKept = snaresKept && sq.pattern().lanes[2].steps[(size_t) i].on;
            CHECK (snaresKept, "the snare, not held, keeps all its steps");

            p.setErase (false);
            CHECK (p.canUndo() && ! couldUndo, "letting go of Erase makes one undo step");
            p.undo();
            CHECK (kicks() == full && ! p.canUndo(), "Undo puts every erased step back at once");

            sq.setInternalPlay (true);   // (Undo stops playback)
            run (2);
            p.setErase (true);
            juce::MidiBuffer rec;
            rec.addEvent (juce::MidiMessage::noteOn (2, kickNote + 1, 1.0f), 0);   // the snare
            run (1, rec);
            p.setErase (false);
            int snares = 0;
            for (int i = 0; i < 16; ++i) snares += sq.pattern().lanes[2].steps[(size_t) i].on ? 1 : 0;
            CHECK (kicks() == full && snares == 15 && p.canUndo(), "a tap on another pad clears only its own step (snares left: " + juce::String (snares) + ")");
            sq.stop();
        }

        std::cout << "Capture programmed drum steps\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            p.viewMode = SliceLabProcessor::kDrumPage;
            p.setDrumWorkMode (true);   // as the editor does on the Drums page
            p.editSequencer ([] (seq::Sequencer& s)
            {
                auto& source = s.pattern();   // the working pattern
                source.length = 24;
                source.stepSize = seq::sixteenthTriplet;
                source.lanes[0].steps[0].on = true;
                auto& kick = source.lanes[1];
                kick.length = 12;
                kick.steps[0].on = true;
                kick.steps[0].flam = true;
                kick.steps[0].repeat = 2;
                kick.steps[0].prob = true;
                kick.addHit ({ 0, 0.4, 0.0, 0.5f, 36 });
                source.cutoff[5] = 140;
                seq::Lane chop;
                chop.kind = seq::LaneKind::chop;
                chop.steps[4].on = true;
                source.lanes.push_back (chop);

                // Neither a hidden step nor a Grid-referenced slot may be overwritten.
                s.patterns[1].lanes[2].steps[31].on = true;
                seq::SongRow row;
                row.blocks.push_back ({ 2, 0, 1 });
                s.song.rows.push_back (row);
                s.lastTake = 0;  // A cleared live take formerly used the free slot.
            }, false);
            auto& sq = p.getSequencerUnlocked();
            auto patternTree = [&sq] (int index)
            {
                return sq.toTree ([] (int) { return -1; }).getChild (index);
            };
            auto workTree = [&sq] { return sq.toTree ([] (int) { return -1; }).getChildWithName ("DRUM_WORK").getChildWithName ("PATTERN"); };
            const auto sourceBefore = workTree();
            sq.setInternalPlay (true);
            juce::AudioBuffer<float> output (2, 512);
            juce::MidiBuffer midi;
            p.processBlock (output, midi);

            std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
            juce::Button* rec = nullptr;
            for (auto* child : editor->getChildren())
                if (auto* button = dynamic_cast<juce::Button*> (child); button && button->getButtonText() == "Rec")
                    rec = button;
            CHECK (rec != nullptr, "the Drums page exposes Rec");
            auto* sle = dynamic_cast<SliceLabEditor*> (editor.get());
            if (rec && sle)
            {
                // the Drums page's pattern is a real pattern, kept as you edit: no save step
                const auto& kept = sq.patterns[0];
                const auto parts = seq::partsOf (kept);
                CHECK (sq.drumWorkFrom.load() == 0 && parts.size() == 1 && parts.front().kind == seq::RowKind::drums
                       && kept.length == 24 && kept.stepSize == seq::sixteenthTriplet
                       && kept.lanes[0].steps[0].on && kept.cutoff[5] == 140
                       && kept.lanes[1].length == 12 && kept.lanes[1].steps[0] == sq.pattern().lanes[1].steps[0]
                       && kept.lanes[1].hitsAt (0).size() == 1 && sq.patterns[1].lanes[2].steps[31].on
                       && sq.patternInSong (2) && seq::drumMachineOf (kept) == 0,
                       "the Drums page's pattern is kept, with its timing, step edits and automation, in the first free slot");

                sle->saveDrumPattern();   // Duplicate
                CHECK (sq.drumWorkMode.load() && sq.isInternalPlay() && sq.isRunning()
                       && sq.getTakeState() == seq::TakeState::idle && workTree().isEquivalentTo (sourceBefore)
                       && sq.drumWorkFrom.load() == 3 && seq::partsOf (sq.patterns[3]).size() == 1
                       && sq.patterns[3].lanes[1].steps[0] == kept.lanes[1].steps[0],
                       "Duplicate copies the pattern into a new one and moves you to it, still playing");
                CHECK (sq.lastTake.load() == -1, "a drum copy does not inherit the previous Delete Take target");
                const auto savedBeforeUndo = patternTree (3);
                p.undo();
                CHECK (seq::partsOf (sq.patterns[3]).empty() && sq.drumWorkFrom.load() == 0 && workTree().isEquivalentTo (sourceBefore),
                       "Undo removes the copy and goes back to the pattern you were on");
                p.redo();
                CHECK (patternTree (3).isEquivalentTo (savedBeforeUndo) && sq.drumWorkFrom.load() == 3, "Redo restores the copy");

                // edits now go into the copy; the first stays as it was
                p.editSequencer ([] (seq::Sequencer& s) { s.pattern().lanes[2].steps[8].on = true; }, false);
                CHECK (sq.patterns[3].lanes[2].steps[8].on && ! sq.patterns[0].lanes[2].steps[8].on,
                       "after Duplicate, edits go into the copy, leaving the first alone");

                // Rec records a new pattern; the one you were on stays as it was
                p.recordNewDrumPattern();
                CHECK (p.isDrumRecording() && sq.drumWorkFrom.load() == -1 && seq::partsOf (sq.drumWork).empty()
                       && sq.patterns[3].lanes[2].steps[8].on,
                       "Rec starts a new, empty drum pattern and records into it");
                p.stopDrumRecording();
                p.undo();
                CHECK (sq.drumWorkFrom.load() == 3 && sq.drumWork.lanes[2].steps[8].on, "Undo goes back to the pattern you were on");
            }

            juce::String error;
            p.clearDrumWork();
            CHECK (sq.drumWorkFrom.load() == 3 && seq::partsOf (sq.patterns[3]).empty(), "Clear empties the pattern you're on");
            CHECK (p.captureDrumPattern (error) < 0 && error.isNotEmpty(), "Duplicate reports when there are no drum steps");
            p.editSequencer ([] (seq::Sequencer& s)
            {
                s.drumWork.lanes[1].steps[0].on = true;
                for (auto& pattern : s.patterns) pattern.lanes[1].steps[0].on = true;
            }, false);
            CHECK (p.captureDrumPattern (error) == seq::kNumPatterns && sq.patternCount() == seq::kNumPatterns + 1
                       && sq.patterns.back().lanes[1].steps[0].on && sq.drumWork.lanes[1].steps[0].on,
                   "with every pattern in use, Duplicate adds a new pattern (no 16-pattern limit)");

            // Open shows another drum pattern; the knobs stay as they are
            {
                auto* level = p.apvts.getParameter ("drum_bd_level");
                const float keep = level->getValue();
                p.editSequencer ([] (seq::Sequencer& s)
                {
                    s.patterns[5] = seq::Pattern{};
                    s.patterns[5].lanes = seq::Sequencer::defaultLanes();
                    s.patterns[5].lanes[3].steps[2].on = true;
                }, false);
                CHECK (p.loadDrumWork (5) && sq.drumWork.lanes[3].steps[2].on && ! sq.drumWork.lanes[1].steps[0].on
                       && sq.drumWorkFrom.load() == 5 && level->getValue() == keep,
                       "Open shows a drum pattern on the Drums page and leaves the knobs as they are");
            }
        }

        std::cout << "Pattern bar: Delete and Quantize\n";
        {
            SliceLabProcessor p;
            p.setBassWorkMode (true);
            p.editSequencer ([] (seq::Sequencer& s)
            {
                seq::Lane line;
                line.kind = seq::LaneKind::bass;
                line.steps[0].on = true;
                s.bassWork.lanes.push_back (line);
            }, false);
            const auto& sq = p.getSequencer();
            const int bassPattern = sq.bassWorkFrom.load();
            CHECK (bassPattern >= 0 && ! seq::partsOf (sq.patterns[(size_t) bassPattern]).empty(), "a bass line is kept as a pattern");
            CHECK (p.deletePagePattern() && seq::partsOf (sq.patterns[(size_t) bassPattern]).empty() && seq::partsOf (sq.bassWork).empty(),
                   "Delete on the Bass page empties that pattern and the page");
            p.setBassWorkMode (false);
            p.editSequencer ([] (seq::Sequencer& s)
            {
                auto& kick = s.patterns[3].lanes[1];
                kick.steps[0].on = true;
                kick.addHit ({ 0, 0.4, 0.0, 0.8f, 36 });
                s.current = 3;
            }, false);
            CHECK (p.quantizePagePattern() == 1 && sq.patterns[3].lanes[1].hitsAt (0).front().phase == 0.0,
                   "Quantize on the Seq page snaps the pattern on screen's recorded hits");
        }

        std::cout << "Drums working pattern\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            auto setKnob = [&p] (const juce::String& id, float value)
            {
                if (auto* q = p.apvts.getParameter (id)) q->setValueNotifyingHost (q->convertTo0to1 (value));
            };
            setKnob ("drum_hybrid", 0.0f);
            setKnob ("drum_ch_level", 100.0f);
            p.setDrumWorkMode (true);
            p.editSequencer ([] (seq::Sequencer& s)
            {
                for (int i = 0; i < 16; ++i) s.pattern().lanes[1 + DrumSynth::closedHat].steps[(size_t) i].on = true;
            }, false);
            auto& sq = p.getSequencerUnlocked();
            CHECK (sq.drumWorkFrom.load() == 0 && sq.patterns[0].lanes[1 + DrumSynth::closedHat].steps[15].on
                   && ! sq.isRunning() && ! sq.isInternalPlay(), "a beat made from a stop is kept as a pattern without starting playback");

            // play the working pattern: the closed hat's Level knob changes what you hear, after Rec too
            auto loudness = [&]
            {
                sq.setInternalPlay (true);
                double e = 0.0;
                for (int b = 0; b < 40; ++b)
                {
                    juce::AudioBuffer<float> out (2, 512);
                    juce::MidiBuffer midi;
                    p.processBlock (out, midi);
                    e += out.getRMSLevel (0, 0, 512);
                }
                sq.setInternalPlay (false);
                for (int b = 0; b < 40; ++b) { juce::AudioBuffer<float> out (2, 512); juce::MidiBuffer midi; p.processBlock (out, midi); }
                return e;
            };
            const double full = loudness();
            setKnob ("drum_ch_level", 0.0f);
            const double off = loudness();
            setKnob ("drum_ch_level", 50.0f);
            const double half = loudness();
            CHECK (full > 0.01 && off < 0.001 * full && half > 0.2 * full && half < 0.8 * full,
                   "after Rec, the working pattern plays the closed hat's Level as it is now ("
                   + std::to_string (full) + " / " + std::to_string (half) + " / " + std::to_string (off) + ")");
            // leaving the Drums page stops the working pattern: nothing plays unless you start it (or the Grid)
            sq.setInternalPlay (true);
            p.setDrumWorkMode (false);
            CHECK (! sq.isInternalPlay() && &sq.pattern() == &sq.patterns[(size_t) sq.current.load()],
                   "leaving the Drums page stops the working pattern");

            // off the page, the pattern plays the knobs as they are too
            sq.current = 0;
            setKnob ("drum_ch_level", 100.0f);
            const double savedFull = loudness();
            setKnob ("drum_ch_level", 0.0f);
            const double savedOff = loudness();
            CHECK (savedFull > 0.01 && savedOff < 0.001 * savedFull, "the pattern plays the closed hat's Level as it is now, off the Drums page too");

            // the working pattern is saved with the set
            juce::MemoryBlock state;
            p.getStateInformation (state);
            SliceLabProcessor reopened;
            reopened.setStateInformation (state.getData(), (int) state.getSize());
            const auto& rs = reopened.getSequencer();
            CHECK (rs.drumWork.lanes[1 + DrumSynth::closedHat].steps[15].on && rs.drumWorkFrom.load() == 0
                   && seq::partsOf (rs.patterns[0]).size() == 1,
                   "the working pattern and what it was saved as come back with the set");

            // a set from before the working pattern starts it from the open pattern's drums
            auto old = sq.toTree ([] (int) { return -1; });
            while (old.getChildWithName ("DRUM_WORK").isValid()) old.removeChild (old.getChildWithName ("DRUM_WORK"), nullptr);
            seq::Sequencer older;
            older.fromTree (old, [] (int) { return -1; });
            CHECK (older.drumWork.lanes[1 + DrumSynth::closedHat].steps[3].on && older.drumWorkFrom.load() == older.current.load(),
                   "an older set's working pattern starts from the drums of the pattern that was open");

            // a set from when the working pattern was saved by hand: changed since its save, it becomes
            // a new pattern (the saved one stays as it was); unchanged, it is that pattern
            auto handSaved = [&sq] (bool changed)
            {
                auto tree = sq.toTree ([] (int) { return -1; });
                for (auto child : tree)
                    if (child.hasType ("DRUM_WORK"))
                    {
                        child.removeProperty ("bound", nullptr);
                        child.setProperty ("from", 0, nullptr);
                        if (changed && (int) child.getProperty ("machine") == 0)
                            child.getChildWithName ("PATTERN").setProperty ("length", 32, nullptr);
                    }
                seq::Sequencer s;
                s.fromTree (tree, [] (int) { return -1; });
                return s.drumWorkFrom.load();
            };
            CHECK (handSaved (true) == -1 && handSaved (false) == 0,
                   "an older set's changed working pattern becomes a new pattern; an unchanged one is the pattern it was saved as");
        }

        std::cout << "Holding a bass key\n";
        {
            // The report: holding a bass key while recording was sometimes cut to one step. The note
            // went into the take as a one-step note at once; quantized forward, the sequencer played
            // it back a moment later and that copy's end let go of the key still held.
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 64);
            p.prepareToPlay (SR, 64);
            auto& sq = p.getSequencerUnlocked();
            sq.takeBars = 4;
            sq.quantizeOn = true;
            sq.quantizeDivision = 4;   // quarter notes: a key pressed late in a beat snaps to the next one
            juce::String error;
            juce::AudioBuffer<float> io (2, 64);
            juce::MidiBuffer none;
            CHECK (p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::bass, 0 }) >= 0, "a Bass take arms");
            for (int b = 0; b < 20000 && sq.getTakeState() != seq::TakeState::recording; ++b) p.processBlock (io, none);
            // press late in a beat (past the middle, so it snaps forward)
            for (int b = 0; b < 2000; ++b)
            {
                const double beat = sq.beatAt (0);
                const double frac = beat - std::floor (beat);
                if (beat > 0.5 && frac > 0.6 && frac < 0.7) break;
                p.processBlock (io, none);
            }
            juce::MidiBuffer down;
            down.addEvent (juce::MidiMessage::noteOn (16, 40, 1.0f), 0);
            p.processBlock (io, down);
            p.drainRecordedHits();
            const int note = p.getBassNote();
            bool held = note >= 0;
            const int blocksPerBeat = (int) (SR * 0.5 / 64);   // 120 bpm
            for (int b = 0; b < 3 * blocksPerBeat; ++b)
            {
                p.processBlock (io, none);
                if (b % 8 == 0) p.drainRecordedHits();
                held = held && p.getBassNote() == note;
            }
            CHECK (held, "a bass key held while recording keeps sounding past the next step, until it is let go");
            juce::MidiBuffer up;
            up.addEvent (juce::MidiMessage::noteOff (16, 40), 0);
            p.processBlock (io, up);
            p.drainRecordedHits();
            p.processBlock (io, none);
            CHECK (p.getBassNote() == -1, "letting go of the key ends the note");
            const auto& lane = sq.patterns[(size_t) sq.patternIndex (sq.takePattern())].lanes;
            double hold = 0.0;
            for (const auto& l : lane)
                if (l.kind == seq::LaneKind::bass)
                    for (int i = 0; i < seq::kMaxSteps; ++i)
                        for (const auto& h : l.hitsAt (i)) hold = juce::jmax (hold, h.holdBeats);
            CHECK (hold > 1.4, "the take keeps the note as long as it was held (" + std::to_string (hold) + " beats)");
            sq.stopTake();
        }

        std::cout << "Bass patterns keep the octave they were recorded at\n";
        {
            // The report: a pattern recorded with the Octave dial turned up moved every other bass
            // pattern up with it. A note goes in at the pitch heard; the dial moves only what you play.
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 64);
            p.prepareToPlay (SR, 64);
            auto& sq = p.getSequencerUnlocked();
            sq.takeBars = 1;
            auto setParam = [] (SliceLabProcessor& sp, const char* id, float v)
            {
                auto* param = sp.apvts.getParameter (id);
                param->setValueNotifyingHost (param->convertTo0to1 (v));
            };
            setParam (p, "bass_octave", 1.0f);
            juce::String error;
            juce::AudioBuffer<float> io (2, 64);
            juce::MidiBuffer none;
            CHECK (p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::bass, 0 }) >= 0, "a Bass take arms");
            for (int b = 0; b < 40000 && sq.getTakeState() != seq::TakeState::recording; ++b) p.processBlock (io, none);
            juce::MidiBuffer down, up;
            down.addEvent (juce::MidiMessage::noteOn (16, 40, 1.0f), 0);
            up.addEvent (juce::MidiMessage::noteOff (16, 40), 0);
            p.processBlock (io, down);
            CHECK (p.getBassNote() == 52, "the dial moves the key you play up an octave");
            for (int b = 0; b < 100; ++b) p.processBlock (io, none);
            p.processBlock (io, up);
            p.drainRecordedHits();
            const int take = sq.patternIndex (sq.takePattern());
            sq.stopTake();
            auto notes = [&sq] (int index)
            {
                std::vector<int> n;
                for (const auto& l : sq.patterns[(size_t) index].lanes)
                    if (l.kind == seq::LaneKind::bass)
                        for (int i = 0; i < seq::kMaxSteps; ++i)
                            if (l.steps[(size_t) i].on) n.push_back (l.steps[(size_t) i].note);
                return n;
            };
            CHECK (notes (take) == std::vector<int> { 52 }, "the take holds the pitch heard (E2), not the key (E1)");

            // the dial back down: the pattern still plays the octave it was recorded at
            setParam (p, "bass_octave", 0.0f);
            int heard = -1;
            sq.auditionPlay (take);
            for (int b = 0; b < 8000 && heard < 0; ++b) { p.processBlock (io, none); heard = p.getBassNote(); }
            sq.auditionStop();
            CHECK (heard == 52, "turning the dial later doesn't move a recorded pattern (heard " + std::to_string (heard) + ")");

            // a set from before this: its bass notes played moved by the dial, and take that move on loading
            juce::MemoryBlock saved;
            p.getStateInformation (saved);
            auto tree = juce::ValueTree::readFromData (saved.getData(), saved.getSize());
            tree.getChildWithName ("SEQUENCER").removeProperty ("bassAsHeard", nullptr);
            for (auto c : tree.getChildWithName (p.apvts.state.getType()))
                if (c.getProperty ("id").toString() == "bass_octave") c.setProperty ("value", -1.0f, nullptr);
            juce::MemoryOutputStream old;
            tree.writeToStream (old);
            SliceLabProcessor q;
            q.setStateInformation (old.getData(), (int) old.getDataSize());
            std::vector<int> qn;
            for (const auto& l : q.getSequencer().patterns[(size_t) take].lanes)
                if (l.kind == seq::LaneKind::bass)
                    for (int i = 0; i < seq::kMaxSteps; ++i)
                        if (l.steps[(size_t) i].on) qn.push_back (l.steps[(size_t) i].note);
            CHECK (qn == std::vector<int> { 40 }, "an older set's bass notes take its dial's turn (-1 octave), so they sound as they did");
        }

        std::cout << "The Bass page's working pattern\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 64);
            p.prepareToPlay (SR, 64);
            auto& sq = p.getSequencerUnlocked();
            juce::String error;
            p.setBassWorkMode (true);   // as the editor does on the Bass page
            CHECK (&sq.pattern() == &sq.bassWork && sq.workIndex() == sq.bassWorkIndex(), "the Bass page edits its working pattern");
            CHECK (p.captureBassPattern (error) < 0 && error.isNotEmpty(), "nothing to duplicate without bass notes");

            auto addNote = [&p] (int step, int note)
            {
                p.editSequencer ([step, note] (seq::Sequencer& s)
                {
                    if (! s.selectInstrumentPattern ({ seq::RowKind::bass })) return;
                    auto& pat = s.pattern();
                    int li = -1;
                    for (int i = 0; i < (int) pat.lanes.size(); ++i) if (pat.lanes[(size_t) i].kind == seq::LaneKind::bass) li = i;
                    if (li < 0) { seq::Lane l; l.kind = seq::LaneKind::bass; pat.lanes.push_back (l); li = (int) pat.lanes.size() - 1; }
                    pat.lanes[(size_t) li].steps[(size_t) step] = { true };
                    pat.lanes[(size_t) li].steps[(size_t) step].note = (uint8_t) note;
                });   // with history, as a click on the step row has
            };
            auto bassOn = [] (const seq::Pattern& pat, int step)
            {
                for (const auto& l : pat.lanes) if (l.kind == seq::LaneKind::bass) return l.steps[(size_t) step].on;
                return false;
            };
            auto anyEmptySlotsUsed = [&sq]
            {
                int used = 0;
                for (const auto& pat : sq.patterns) if (! seq::partsOf (pat).empty()) ++used;
                return used;
            };
            addNote (0, 40);
            const int first = sq.bassWorkFrom.load();
            CHECK (bassOn (sq.bassWork, 0) && anyEmptySlotsUsed() == 1 && first >= 0 && bassOn (sq.patterns[(size_t) first], 0),
                   "a note goes straight into a real pattern: no saving");
            CHECK (seq::partsOf (sq.patterns[(size_t) first]).size() == 1 && seq::partsOf (sq.patterns[(size_t) first])[0].kind == seq::RowKind::bass,
                   "the pattern holds only the bass");
            const int second = p.captureBassPattern (error);
            CHECK (second >= 0 && second != first && sq.bassWorkFrom.load() == second, "Duplicate: a copy, and the page is on it");
            addNote (4, 43);
            CHECK (bassOn (sq.patterns[(size_t) second], 4) && ! bassOn (sq.patterns[(size_t) first], 4),
                   "changes go into the copy; the first stays as it was");

            p.clearBassWork();
            CHECK (! bassOn (sq.bassWork, 0) && sq.bassWorkFrom.load() == second && ! bassOn (sq.patterns[(size_t) second], 0)
                   && bassOn (sq.patterns[(size_t) first], 0), "Clear empties this pattern only");
            CHECK (p.loadBassWork (first) && bassOn (sq.bassWork, 0) && ! bassOn (sq.bassWork, 4) && sq.bassWorkFrom.load() == first,
                   "Load brings a saved bass pattern back into it");

            // the state keeps it
            juce::MemoryBlock state;
            p.getStateInformation (state);
            SliceLabProcessor q;
            q.setStateInformation (state.getData(), (int) state.getSize());
            const auto& qs = q.getSequencer();
            CHECK (bassOn (qs.bassWork, 0) && qs.bassWorkFrom.load() == first, "a saved set keeps the working pattern");

            // Rec: overdubs the pattern, with no new pattern slot
            const int before = anyEmptySlotsUsed();
            const int lengthBefore = sq.bassWork.length;
            sq.takeBars = 1;
            const int take = p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::bass, 0 });
            CHECK (take == sq.bassWorkIndex() && bassOn (sq.bassWork, 0) && sq.bassWork.length == lengthBefore,
                   "Rec records into the working pattern, keeping the notes drawn in and its length");
            juce::AudioBuffer<float> io (2, 64);
            juce::MidiBuffer none;
            for (int b = 0; b < 40000 && sq.getTakeState() != seq::TakeState::recording; ++b) p.processBlock (io, none);
            juce::MidiBuffer down, up;
            down.addEvent (juce::MidiMessage::noteOn (16, 45, 1.0f), 0);
            up.addEvent (juce::MidiMessage::noteOff (16, 45), 0);
            p.processBlock (io, down);
            for (int b = 0; b < 100; ++b) p.processBlock (io, none);
            p.processBlock (io, up);
            p.drainRecordedHits();
            bool got = false;
            for (const auto& l : sq.bassWork.lanes)
                if (l.kind == seq::LaneKind::bass)
                    for (int i = 0; i < 16; ++i) got = got || (l.steps[(size_t) i].on && l.steps[(size_t) i].note == 45);
            bool inSlot = false;
            for (const auto& l : sq.patterns[(size_t) first].lanes)
                if (l.kind == seq::LaneKind::bass)
                    for (int i = 0; i < 16; ++i) inSlot = inSlot || (l.steps[(size_t) i].on && l.steps[(size_t) i].note == 45);
            CHECK (got && inSlot && anyEmptySlotsUsed() == before, "the played note lands in the pattern itself; no other slot used");
            CHECK (bassOn (sq.bassWork, 0), "the drawn note is still there: Rec overdubs");
            for (int b = 0; b < 4000; ++b) p.processBlock (io, none);   // past the 1-bar take length
            CHECK (sq.getTakeState() == seq::TakeState::recording, "it keeps recording as the pattern loops, until Rec again");
            sq.stopTake();
            {
                // already playing: Rec records straight away, in step with the loop (no count-in)
                CHECK (p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::bass, 0 }) == sq.bassWorkIndex(), "Rec again");
                p.processBlock (io, none);
                CHECK (sq.getTakeState() == seq::TakeState::recording && sq.countInBeatsLeft() == 0,
                       "while it plays, Rec overdubs at once");
                sq.stopTake();
            }
            p.startNewWorkPattern();
            CHECK (sq.bassWorkFrom.load() == -1 && ! bassOn (sq.bassWork, 0) && bassOn (sq.patterns[(size_t) first], 0) && anyEmptySlotsUsed() == before,
                   "Start new pattern (Shift+Rec): an empty one, taking no slot yet; the last one stays");
            addNote (2, 50);
            const int third = sq.bassWorkFrom.load();
            CHECK (third >= 0 && third != first && anyEmptySlotsUsed() == before + 1, "its first note makes it a pattern (in the slot Clear emptied)");
            p.undo();
            CHECK (sq.bassWorkFrom.load() == -1 && anyEmptySlotsUsed() == before, "Undo takes it back");
            {
                // Rec (not Overdub) on a pattern with notes: a new pattern, the first untouched
                p.loadBassWork (first);
                p.processBlock (io, none);
                CHECK (p.recordNewPattern (error, seq::RecordingSource { seq::LaneKind::bass, 0 }) == sq.bassWorkIndex()
                       && sq.bassWorkFrom.load() == -1, "Rec on the Bass page starts a new pattern");
                for (int b = 0; b < 40000 && sq.getTakeState() != seq::TakeState::recording; ++b) p.processBlock (io, none);
                juce::MidiBuffer d, u;
                d.addEvent (juce::MidiMessage::noteOn (16, 52, 1.0f), 0);
                u.addEvent (juce::MidiMessage::noteOff (16, 52), 0);
                p.processBlock (io, d);
                for (int b = 0; b < 100; ++b) p.processBlock (io, none);
                p.processBlock (io, u);
                p.drainRecordedHits();
                sq.stopTake();
                const int made = sq.bassWorkFrom.load();
                CHECK (made >= 0 && made != first && anyEmptySlotsUsed() == before + 1 && bassOn (sq.patterns[(size_t) first], 0),
                       "the recording is a new bass pattern; the one you were on is untouched");
            }

            p.setBassWorkMode (false);
            CHECK (&sq.pattern() != &sq.bassWork, "leaving the Bass page, the slots are on screen again");
        }

        {
            // a key held over a sequenced note of the same pitch: the sequenced note's end doesn't cut the key
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 64);
            p.prepareToPlay (SR, 64);
            auto& sq = p.getSequencerUnlocked();
            p.editSequencer ([] (seq::Sequencer& s)
            {
                seq::Lane bass;
                bass.kind = seq::LaneKind::bass;
                bass.steps[0].on = true;
                bass.steps[0].note = 40;
                bass.steps[0].ties = 1;
                s.patterns[0].lanes.push_back (bass);
                s.current = 0;
            }, false);
            juce::AudioBuffer<float> io (2, 64);
            juce::MidiBuffer down, none;
            down.addEvent (juce::MidiMessage::noteOn (16, 40, 1.0f), 0);
            p.processBlock (io, down);
            const int note = p.getBassNote();
            sq.setInternalPlay (true);
            bool held = note >= 0;
            for (int b = 0; b < 2 * (int) (SR * 0.5 / 64); ++b)
            {
                p.processBlock (io, none);
                held = held && p.getBassNote() == note;
            }
            CHECK (held, "a sequenced bass note ending doesn't let go of the same key held by hand");
            sq.setInternalPlay (false);
        }

        std::cout << "Working pattern with the Grid\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            auto& sq = p.getSequencerUnlocked();
            p.editSequencer ([] (seq::Sequencer& s)
            {
                // a 4-bar Grid loop: a chop pattern, and an old drum pattern on the Drums row
                seq::Lane chop;
                chop.kind = seq::LaneKind::chop;
                chop.steps[0].on = true;
                s.patterns[0].lanes.push_back (chop);
                s.patterns[1].lanes[1 + DrumSynth::snare].steps[0].on = true;
            }, false);
            p.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& row : s.song.rows)
                {
                    if (row.kind == seq::RowKind::chops) row.blocks.push_back ({ 0, 0, 4 });
                    if (row.kind == seq::RowKind::drums) row.blocks.push_back ({ 1, 0, 4 });
                }
                s.song.loop = true;
                s.song.loopStart = 0;
                s.song.loopEnd = 3;
                // a 1-bar working beat: kick on 1 and 9
                s.drumWork.length = 16;
                s.drumWork.lanes[1].steps[0].on = true;
                s.drumWork.lanes[1].steps[8].on = true;
            }, false);
            p.setDrumWorkMode (true);
            CHECK (sq.drumWork.length == 16 && sq.drumWork.lanes[1].steps[8].on && sq.drumWorkFrom.load() == 2
                   && sq.patterns[2].lanes[1].steps[8].on,
                   "on the Drums page a beat keeps its own length: the 4-bar Grid loop doesn't change it");

            sq.playFromToolbar (seq::Sequencer::toolbarGrid);
            std::array<seq::Event, 64> events {};
            const int n = sq.process (512, SR, 120, false, 0, events.data(), 64);
            bool kick = false, chop = false, oldSnare = false;

            for (int i = 0; i < n; ++i)
            {
                kick = kick || (events[(size_t) i].pattern == sq.drumWorkIndex());
                chop = chop || events[(size_t) i].pattern == 0;
                oldSnare = oldSnare || events[(size_t) i].pattern == 1;
            }
            CHECK (kick && chop && ! oldSnare,
                   "with the Grid playing, the working pattern plays along in place of the Grid's Drums row");
            CHECK (sq.getStep() >= 0, "the working pattern's playhead moves with the Grid");
            p.setDrumWorkMode (false);
            const int m = sq.process (512, SR, 120, false, 0, events.data(), 64);
            bool workAfter = false;
            for (int i = 0; i < m; ++i) workAfter = workAfter || events[(size_t) i].pattern == sq.drumWorkIndex();
            CHECK (sq.isRunning() && ! workAfter, "leaving the Drums page puts the Grid's own Drums row back");
        }

        std::cout << "Drums rows per machine\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            auto& sq = p.getSequencerUnlocked();
            const auto rowOf = [&sq] (int machine) -> seq::SongRow*
            {
                for (auto& r : sq.song.rows) if (r.kind == seq::RowKind::drums && r.machine == machine) return &r;
                return nullptr;
            };
            p.editSequencer ([] (seq::Sequencer& s)
            {
                // pattern 1 saved on the Analog machine (snare), pattern 2 on the Hybrid one (kick)
                for (int i : { 1, 2 }) for (auto& l : s.patterns[(size_t) i].lanes) l.clear();
                s.patterns[1].lanes[1 + DrumSynth::snare].steps[0].on = true;
                s.patterns[2].lanes[1 + DrumSynth::kick].steps[0].on = true;
                s.patterns[1].drumMachine = 0;
                s.patterns[2].drumMachine = 1;
            }, false);
            int analogIndex = -1, hybridIndex = -1;
            for (int i = 0; i < (int) sq.song.rows.size(); ++i)
                if (sq.song.rows[(size_t) i].kind == seq::RowKind::drums)
                    (sq.song.rows[(size_t) i].machine == 0 ? analogIndex : hybridIndex) = i;
            CHECK (analogIndex >= 0 && hybridIndex == analogIndex + 1,
                   "the Grid has a Drums row for each machine, Analog then Hybrid side by side");

            // a set from before: both patterns on the one Drums row. The Hybrid one moves to its own row.
            p.editSequencer ([&] (seq::Sequencer&)
            {
                rowOf (0)->blocks = { { 1, 0, 4 }, { 2, 4, 4 } };
                rowOf (1)->blocks.clear();
            }, false);
            CHECK (rowOf (0)->blocks.size() == 1 && rowOf (0)->blocks[0].pattern == 1
                     && rowOf (1)->blocks.size() == 1 && rowOf (1)->blocks[0].pattern == 2 && rowOf (1)->blocks[0].start == 4,
                   "a Hybrid pattern on the Analog row moves to the Hybrid row, at the same bars");
            p.editSequencer ([&] (seq::Sequencer& s)
            {
                rowOf (1)->blocks = { { 2, 0, 4 } };   // layered on top of the Analog beat
                s.song.loop = true;
                s.song.loopStart = 0;
                s.song.loopEnd = 3;
                for (auto& l : s.drumWork.lanes) l.clear();
                s.drumWork.lanes[1 + DrumSynth::kick].steps[0].on = true;   // the Analog machine's working beat
            }, false);
            CHECK (seq::patternHasRow (sq.patterns[2], *rowOf (1)) && ! seq::patternHasRow (sq.patterns[2], *rowOf (0)),
                   "a Drums row's pattern list only offers patterns saved on its machine");

            // the bug this fixes: Grid playing, Drums page open, Hybrid selected to try a new beat
            p.apvts.getParameter ("drum_hybrid")->setValueNotifyingHost (1.0f);
            p.setDrumWorkMode (true);
            {
                bool any = false;
                for (const auto& l : sq.drumWork.lanes) for (int i = 0; i < seq::kMaxSteps; ++i) any = any || l.steps[(size_t) i].on;
                CHECK (sq.drumWorkMachine.load() == 1 && ! any && sq.drumWorkOther.lanes[1 + DrumSynth::kick].steps[0].on,
                       "picking Hybrid brings up Hybrid's own (empty) working pattern; the Analog beat waits on Analog");
            }
            p.editSequencer ([&] (seq::Sequencer& s)
            {
                s.drumWork.lanes[1 + DrumSynth::closedHat].steps[0].on = true;   // a new Hybrid beat being tried out
            }, false);
            sq.playFromToolbar (seq::Sequencer::toolbarGrid);
            p.setStemTap (true, 512);
            juce::AudioBuffer<float> out (2, 512);
            juce::MidiBuffer none;
            float analogPeak = 0.0f, hybridPeak = 0.0f;
            for (int b = 0; b < 8; ++b)
            {
                out.clear();
                p.processBlock (out, none);
                const auto& st = p.getStemBlock();
                analogPeak = juce::jmax (analogPeak, st.getMagnitude (2 * SliceLabProcessor::stemDrums, 0, 512));
                hybridPeak = juce::jmax (hybridPeak, st.getMagnitude (2 * SliceLabProcessor::stemHybridDrums, 0, 512));
            }
            CHECK (sq.drumWorkMachine.load() == 1, "the sequencer knows the Drums page has Hybrid selected");
            CHECK (analogPeak > 0.01f && hybridPeak > 0.01f,
                   "with Hybrid selected on the Drums page, the Analog row's beat keeps playing on Analog under the Hybrid beat being tried out ("
                   + std::to_string (analogPeak) + ", " + std::to_string (hybridPeak) + ")");

            std::array<seq::Event, 64> events {};
            sq.playFromToolbar (seq::Sequencer::toolbarGrid);
            const int n = sq.process (512, SR, 120, false, 0, events.data(), 64);
            bool analogRow = false, hybridRow = false, work = false;
            for (int i = 0; i < n; ++i)
            {
                const auto& e = events[(size_t) i];
                analogRow = analogRow || (e.pattern == 1 && e.machine == 0);
                hybridRow = hybridRow || e.pattern == 2;
                work = work || (e.pattern == sq.drumWorkIndex() && e.machine == 1);
            }
            CHECK (analogRow && work && ! hybridRow,
                   "the working pattern replaces only the Hybrid row; the Analog row plays on its own machine");
            p.setStemTap (false);

            // back to Analog: its beat is there as it was, and the Hybrid one waits for next time
            p.apvts.getParameter ("drum_hybrid")->setValueNotifyingHost (0.0f);
            p.syncDrumWorkMachine();
            CHECK (sq.drumWorkMachine.load() == 0 && sq.drumWork.lanes[1 + DrumSynth::kick].steps[0].on
                     && ! sq.drumWork.lanes[1 + DrumSynth::closedHat].steps[0].on
                     && sq.drumWorkOther.lanes[1 + DrumSynth::closedHat].steps[0].on,
                   "each machine keeps its own working pattern, like two tracks on one page");
            p.setDrumWorkMode (false);
            {
                juce::MemoryBlock saved;
                p.getStateInformation (saved);
                SliceLabProcessor r;
                r.setStateInformation (saved.getData(), (int) saved.getSize());
                const auto& rs = r.getSequencerUnlocked();
                CHECK (rs.drumWork.lanes[1 + DrumSynth::kick].steps[0].on && rs.drumWorkOther.lanes[1 + DrumSynth::closedHat].steps[0].on,
                       "a saved set keeps both machines' working patterns");
            }

            // saved and reloaded: each row keeps its machine
            juce::MemoryBlock state;
            p.getStateInformation (state);
            SliceLabProcessor q;
            q.setStateInformation (state.getData(), (int) state.getSize());
            int machines = 0, rows = 0;
            for (const auto& r : q.getSequencerUnlocked().song.rows)
                if (r.kind == seq::RowKind::drums)
                {
                    ++rows;
                    machines += r.machine;
                    if (r.machine == 1 && (r.blocks.size() != 1 || r.blocks[0].pattern != 2)) machines = -99;
                }
            CHECK (rows == 2 && machines == 1, "a saved set keeps both Drums rows and what's on them");
            CHECK (p.getStemName (SliceLabProcessor::stemDrums) == "Drums Analog"
                     && p.getStemName (SliceLabProcessor::stemHybridDrums) == "Drums Hybrid",
                   "each machine exports as its own stem");
        }

        std::cout << "Grid loop\n";
        {
            // a 1-bar drum pattern in bar 1 of the Grid, a 2-bar loop over bars 1-2: the kick comes every 2 bars
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            auto& sq = p.getSequencerUnlocked();
            p.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& ln : s.patterns[1].lanes) ln.clear();
                s.patterns[1].lanes[1].steps[0].on = true;
                s.syncRows ([] (int) { return true; }, {});
                for (auto& row : s.song.rows)
                    if (row.kind == seq::RowKind::drums) row.blocks = { { 1, 0, 1 } };
                s.song.loop = true;
                s.song.loopStart = 0;
                s.song.loopEnd = 1;
                s.songMode = true;
            }, false);
            const int barSamples = (int) (SR * 2.0);   // 120 bpm
            auto kicks = [&] (bool live)
            {
                std::array<seq::Event, 64> events {};
                int hits = 0;
                double ppq = 0.0;
                for (int done = 0; done < barSamples * 6 - 1024; done += 512)
                {
                    const int n = sq.process (512, SR, 120, live, ppq, events.data(), 64);
                    hits += n;
                    ppq += 512.0 / SR * 2.0;
                }
                return hits;
            };
            sq.playFromToolbar (seq::Sequencer::toolbarGrid);
            const int own = kicks (false);
            sq.stop();
            CHECK (own == 3, "playing by itself, the Grid loop repeats bars 1-2 (" + std::to_string (own) + " kicks in 6 bars)");
            const int withLive = kicks (true);
            CHECK (withLive == 3, "while Live plays, the Grid loop repeats too (" + std::to_string (withLive) + " kicks in 6 bars)");
            p.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& row : s.song.rows)
                    if (row.kind == seq::RowKind::drums) row.blocks = { { 1, 2, 1 } };
                s.song.loopStart = 2;
                s.song.loopEnd = 3;
            }, false);
            const int later = kicks (true);
            CHECK (later == 2, "Live starting before a later loop plays up to it, then round it (" + std::to_string (later) + ")");
            p.editSequencer ([] (seq::Sequencer& s) { s.song.loop = false; }, false);
            const int straight = kicks (true);
            CHECK (straight == 1, "with Loop off, Live plays the Grid straight through (" + std::to_string (straight) + ")");
        }

        std::cout << "Drum patterns play the knobs\n";
        for (const bool hybrid : { false, true })
        {
            SliceLabProcessor p;
            auto setKnob = [] (SliceLabProcessor& processor, const juce::String& id, float value)
            {
                if (auto* parameter = processor.apvts.getParameter (id))
                    parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
            };
            setKnob (p, "drum_hybrid", hybrid ? 1.0f : 0.0f);
            const juce::String prefix = hybrid ? "drumh_oh_" : "drum_oh_";
            setKnob (p, prefix + "level", 71.0f);
            p.setDrumWorkMode (true);
            p.editSequencer ([] (seq::Sequencer& s) { s.pattern().lanes[1 + DrumSynth::openHat].steps[0].on = true; }, false);
            p.setDrumWorkMode (false);
            const std::string name = hybrid ? "Hybrid" : "Analog";
            const auto& kept = p.getSequencer().patterns[0];
            CHECK (p.getSequencer().drumWorkFrom.load() == 0 && kept.lanes[1 + DrumSynth::openHat].steps[0].on
                   && seq::drumMachineOf (kept) == (hybrid ? 1 : 0),
                   name + ": the Drums page's pattern is kept as you edit, on its machine");

            p.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& row : s.song.rows)
                    if (row.kind == seq::RowKind::drums) row.blocks.push_back ({ 0, 0, 1 });
            }, false);
            juce::MemoryBlock state;
            p.getStateInformation (state);
            auto render = [&] (float level, bool grid)
            {
                SliceLabProcessor playback;
                playback.setPlayConfigDetails (0, 2, SR, 512);
                playback.prepareToPlay (SR, 512);
                playback.setStateInformation (state.getData(), (int) state.getSize());
                setKnob (playback, prefix + "level", level);
                auto& sequence = playback.getSequencerUnlocked();
                sequence.current = 0;
                sequence.songMode = grid;
                sequence.setInternalPlay (true);
                juce::AudioBuffer<float> block (2, 512);
                juce::MidiBuffer midi;
                playback.processBlock (block, midi);
                return block.getMagnitude (0, 512);
            };
            CHECK (render (71.0f, false) > .01f && render (0.0f, false) < 1.0e-6f,
                   name + ": a saved drum pattern plays the knobs as they are");
            CHECK (render (71.0f, true) > .01f && render (0.0f, true) < 1.0e-6f,
                   name + ": so does the Grid");
            {
                SliceLabProcessor reopened;
                reopened.setStateInformation (state.getData(), (int) state.getSize());
                reopened.viewMode = SliceLabProcessor::kGridPage;
                const float otherMachine = hybrid ? 0.0f : 1.0f;
                setKnob (reopened, "drum_hybrid", otherMachine);
                setKnob (reopened, prefix + "level", 5.0f);
                const auto value = [&reopened] (const juce::String& id)
                {
                    return reopened.apvts.getRawParameterValue (id)->load();
                };
                std::unique_ptr<juce::AudioProcessorEditor> editor (reopened.createEditor());
                if (auto* sle = dynamic_cast<SliceLabEditor*> (editor.get())) sle->openPatternPage (0);   // as a double-click on its Grid block
                CHECK (reopened.viewMode == SliceLabProcessor::kDrumPage
                       && reopened.getSequencer().drumWorkFrom.load() == 0
                       && reopened.getSequencer().drumWork.lanes[1 + DrumSynth::openHat].steps[0].on
                       && reopened.isDrumHybrid() == hybrid, name + ": Open shows the pattern on the Drums page, on its machine");
                CHECK (std::abs (value (prefix + "level") - 5.0f) < .001f, name + ": opening a pattern leaves the knobs as they are");
            }
            juce::String error;
            const int liveTake = p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::drum, 0 });
            CHECK (liveTake >= 0 && seq::drumMachineOf (p.getSequencer().patterns[(size_t) liveTake]) == (hybrid ? 1 : 0),
                   name + ": a drum take from the Seq page goes on the machine selected");
        }

        std::cout << "SliceLab's own tempo while Live is stopped\n";
        {
            struct FakeLive : juce::AudioPlayHead
            {
                double bpm = 90.0; bool playing = false; double ppq = 0.0;
                juce::Optional<PositionInfo> getPosition() const override
                {
                    PositionInfo info;
                    info.setBpm (bpm);
                    info.setIsPlaying (playing);
                    info.setPpqPosition (ppq);
                    return info;
                }
            } live;
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            p.setPlayHead (&live);
            juce::AudioBuffer<float> io (2, 512);
            auto block = [&] { juce::MidiBuffer none; p.processBlock (io, none); if (live.playing) live.ppq += 512.0 / SR * live.bpm / 60.0; };
            if (! p.isStandaloneApp())
            {
                block();
                CHECK (std::abs (p.getPlayingBpm() - 90.0) < 1e-9 && std::abs (p.getOwnTempo() - 90.0) < 1e-9 && ! p.isOwnTempoChosen(),
                       "until you set it, SliceLab's tempo follows Live's");
                p.chooseOwnTempo (70.0);
                block();
                CHECK (std::abs (p.getPlayingBpm() - 70.0) < 1e-9 && std::abs (p.getHostBpm() - 90.0) < 1e-9 && ! p.isLivePlaying(),
                       "with Live stopped, SliceLab plays at its own tempo (Live's stays Live's, for sample tempo and export)");
                live.playing = true;
                block();
                CHECK (std::abs (p.getPlayingBpm() - 90.0) < 1e-9 && p.isLivePlaying(), "Live's tempo takes over while Live plays");
                live.playing = false;
                block();
                CHECK (std::abs (p.getPlayingBpm() - 70.0) < 1e-9, "and SliceLab's comes back when Live stops");
                juce::MemoryBlock saved;
                p.getStateInformation (saved);
                SliceLabProcessor q;
                q.setStateInformation (saved.getData(), (int) saved.getSize());
                CHECK (std::abs (q.getOwnTempo() - 70.0) < 1e-9 && q.isOwnTempoChosen(), "SliceLab's tempo is saved with the set");

                // the sequencer runs at SliceLab's tempo while Live is stopped: a 1-bar pattern takes 4 beats at 70 BPM
                auto& sq = p.getSequencerUnlocked();
                sq.setInternalPlay (true);
                const int blocks = (int) std::lround (60.0 / 70.0 * SR / 512.0 * 2.0);   // two beats
                for (int i = 0; i < blocks; ++i) block();
                const int step = sq.getStep();
                CHECK (step >= 7 && step <= 8, "two beats at 70 BPM reach step 8 (" + std::to_string (step) + ")");
                sq.setInternalPlay (false);
            }
            p.setPlayHead (nullptr);
        }

        std::cout << "One take on a track makes one pattern\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            juce::String error;
            if (p.loadFile (tmp, error))
            {
                p.applyEdit ([] (SampleData& d) { d.slices = slicesFromBoundaries ({ d.numSamples() / 4, d.numSamples() / 2 }, d.numSamples()); });
                p.sliceToNewTrack (error);
            }
            CHECK (p.getNumTracks() == 1, "made a track to record");
            if (p.getNumTracks() == 1)
            {
                p.currentTrack = 0;
                p.viewMode = 1;
                auto& sq = p.getSequencerUnlocked();
                sq.countInBars = 1;
                sq.takeBars = 1;
                sq.setInternalPlay (true);
                juce::AudioBuffer<float> io (2, 512);
                auto run = [&] (int blocks) { for (int i = 0; i < blocks; ++i) { juce::MidiBuffer none; p.processBlock (io, none); p.drainRecordedHits(); } };
                run (2);
                const int take = p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::trackPad, p.getTrack (0).uid });
                sq.recording = true;
                for (int i = 0; i < 400 && sq.getTakeState() != seq::TakeState::recording; ++i) run (1);
                p.uiNoteOn (0, 0, 1.0f); run (20); p.uiNoteOff (0, 0);
                p.uiNoteOn (0, 1, 1.0f); run (20); p.uiNoteOff (0, 1);
                p.uiNoteOn (0, 0, 1.0f); run (20); p.uiNoteOff (0, 0);
                for (int i = 0; i < 400 && sq.getTakeState() != seq::TakeState::idle; ++i) run (1);
                int withHits = 0; std::string where;
                for (int i = 0; i < sq.patternCount(); ++i)
                {
                    const auto parts = seq::partsOf (sq.patterns[(size_t) i]);
                    if (parts.empty()) continue;
                    ++withHits;
                    where += " P" + std::to_string (i + 1) + ":" + std::to_string (parts.size()) + "parts/" + std::to_string (sq.patterns[(size_t) i].lanes.size()) + "lanes";
                }
                CHECK (take >= 0 && withHits == 1, "a take with two pads is one pattern (" + std::to_string (withHits) + where + ")");

                // Swing (Patterns page): the second of each pair of notes plays later
                {
                    seq::Pattern sp;
                    auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-9; };
                    CHECK (near (seq::swungBeat (sp, 0.25), 0.25), "swing 50% is straight");
                    sp.swing = 75;
                    CHECK (near (seq::swungBeat (sp, 0.0), 0.0) && near (seq::swungBeat (sp, 0.25), 0.375)
                               && near (seq::swungBeat (sp, 0.5), 0.5) && near (seq::swungBeat (sp, 3.75), 3.875),
                           "1/16 swing: the 'e' and 'a' move, the beats and '&'s don't");
                    sp.swing = 66;
                    CHECK (near (seq::swungBeat (sp, 0.125), 0.125 * 0.66 / 0.25 * 0.5)
                               && seq::swungBeat (sp, 0.3) > seq::swungBeat (sp, 0.25) && seq::swungBeat (sp, 0.3) < 0.5,
                           "a loosely played note moves in proportion and keeps its order");
                    sp.swing = 60;
                    sp.swingDivision = 8;
                    CHECK (near (seq::swungBeat (sp, 0.5), 0.6) && near (seq::swungBeat (sp, 1.0), 1.0), "1/8 swing moves the '&'s");

                    juce::ValueTree old ("SEQUENCER");
                    old.setProperty ("swing", 62, nullptr);
                    juce::ValueTree pt ("PATTERN");
                    pt.setProperty ("length", 16, nullptr);
                    pt.setProperty ("stepSize", (int) seq::eighth, nullptr);
                    old.appendChild (pt, nullptr);
                    seq::Sequencer back;
                    back.fromTree (old, [] (int) { return 0; });
                    CHECK (back.patterns[0].swing == 62 && back.patterns[0].swingDivision == 8,
                           "an old project's global swing becomes each pattern's, on its own step size");
                }

                // Quantize (Patterns page): played hits snap to the grid for good
                {
                    auto& pat = sq.patterns[(size_t) take];
                    for (auto& lane : pat.lanes) lane.clear();   // only the hits below
                    pat.lanes.front().steps[3].on = true;
                    pat.lanes.front().addHit ({ 3, 0.7, 0.0, 0.5f, 36 });   // late: belongs on the next step
                    pat.lanes.front().steps[4].on = true;
                    pat.lanes.front().addHit ({ 4, 0.2, 0.0, 0.9f, 36 });   // a little late: the same step, louder
                    pat.lanes.front().steps[15].on = true;
                    pat.lanes.front().addHit ({ 15, 0.8, 0.0, 1.0f, 36 });  // rounds past the end: the first step
                    pat.lanes.front().steps[9].on = true;                   // clicked in, no played hit
                    const int moved = sq.quantizePattern (take, 16);
                    const auto& l = pat.lanes.front();
                    CHECK (moved == 3 && l.hits.size() == 2 && l.hits[0].step == 0 && l.hits[1].step == 4
                               && l.hits[0].phase == 0.0 && l.hits[1].phase == 0.0 && l.hits[1].velocity == 0.9f,
                           "Quantize snaps played hits to 1/16, keeps the louder of two on one step, wraps past the end");
                    CHECK (l.steps[0].on && l.steps[4].on && ! l.steps[3].on && ! l.steps[15].on && l.steps[9].on,
                           "the steps follow their hits; a clicked-in step stays");
                    CHECK (sq.quantizePattern (take, 16) == 0, "quantizing again changes nothing");
                    // drag a step on the Patterns page: its notes move, on the grid
                    {
                        auto& lane = sq.patterns[(size_t) take].lanes.front();
                        lane.hits[1].phase = 0.4;   // a note left off the grid
                        lane.steps[4].ties = 1;
                        CHECK (sq.moveStep (take, 4, 6) && ! lane.steps[4].on && lane.steps[6].on
                                   && lane.hitsAt (6).size() == 1 && lane.hitsAt (6)[0].phase == 0.0 && lane.hitsAt (6)[0].velocity == 0.9f
                                   && lane.hitsAt (4).empty(),
                               "moving a step takes its note to the new step, on the grid, keeping its velocity");
                        CHECK (sq.moveStep (take, 6, 0) && lane.hitsAt (0).size() == 2 && lane.steps[0].on,
                               "moved onto a step that already has a note, both stay");
                        CHECK (sq.moveStep (take, 9, 10) && lane.steps[10].on && ! lane.steps[9].on, "a clicked-in step moves too");
                        CHECK (! sq.moveStep (take, 3, 5), "an empty step moves nothing");
                    }
                    sq.patterns[(size_t) take].lanes.front().addHit ({ 6, 0.3, 0.0, 1.0f, 36 });
                    sq.quantizePattern (take, 8);
                    CHECK (sq.patterns[(size_t) take].lanes.front().hits.back().step == 6 || sq.patterns[(size_t) take].lanes.front().hits.back().step == 8,
                           "a coarser grid snaps to eighths");
                }
            }
        }

        std::cout << "Record, edit on the Sequencer page, arrange on the Grid\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            juce::String error;
            if (p.loadFile (tmp, error))
            {
                p.applyEdit ([] (SampleData& d) { d.slices = slicesFromBoundaries ({ d.numSamples() / 4, d.numSamples() / 2 }, d.numSamples()); });
                p.sliceToNewTrack (error);
            }
            if (p.getNumTracks() == 1)
            {
                p.currentTrack = 0;
                p.viewMode = 1;
                auto& sq = p.getSequencerUnlocked();
                sq.countInBars = 1;
                sq.takeBars = 4;
                sq.setInternalPlay (true);
                juce::AudioBuffer<float> io (2, 512);
                auto run = [&] (int blocks) { for (int i = 0; i < blocks; ++i) { juce::MidiBuffer none; p.processBlock (io, none); p.drainRecordedHits(); } };
                run (2);
                const int take = p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::trackPad, p.getTrack (0).uid });
                sq.recording = true;
                for (int i = 0; i < 400 && sq.getTakeState() != seq::TakeState::recording; ++i) run (1);
                p.uiNoteOn (0, 0, 1.0f); run (20); p.uiNoteOff (0, 0);
                p.uiNoteOn (0, 1, 1.0f); run (20); p.uiNoteOff (0, 1);
                for (int i = 0; i < 1400 && sq.getTakeState() != seq::TakeState::idle; ++i) run (1);
                run (8);   // Rec finished the take; the pattern keeps playing

                // the Patterns page: drag the first note from step 1 to step 5
                {
                    p.viewMode = 7;
                    std::unique_ptr<juce::AudioProcessorEditor> pe (p.createEditor());
                    pe->setSize (1100, 880);
                    const auto& l0 = sq.patterns[(size_t) take].lanes.front();
                    int first = -1;
                    for (int i = 0; i < 16 && first < 0; ++i) if (l0.steps[(size_t) i].on) first = i;
                    p.editSequencer ([take, first] (seq::Sequencer& s) { s.moveStep (take, first, 4); });
                }

                // the Sequencer page: click step 13 of its first row on
                p.viewMode = 5;
                std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
                ed->setSize (1100, 880);
                std::vector<StepCells*> cells;
                std::function<void (juce::Component&)> findCells = [&] (juce::Component& c)
                {
                    for (auto* ch : c.getChildren())
                    {
                        if (auto* sc = dynamic_cast<StepCells*> (ch); sc != nullptr && sc->isVisible() && sc->getWidth() > 0) cells.push_back (sc);
                        findCells (*ch);
                    }
                };
                for (auto* c : ed->getChildren()) if (dynamic_cast<SequencerView*> (c) != nullptr) findCells (*c);
                const auto before = sq.patterns;
                const int shownBefore = sq.current.load();
                if (! cells.empty())
                {
                    auto* sc = cells.front();
                    const juce::Point<float> pt { sc->getWidth() * (12.5f / 16.0f), sc->getHeight() * 0.5f };
                    const auto time = juce::Time::getCurrentTime();
                    const juce::MouseEvent ev (juce::Desktop::getInstance().getMainMouseSource(), pt, juce::ModifierKeys::leftButtonModifier,
                                               {}, {}, {}, {}, {}, sc, sc, time, pt, time, 1, false);
                    sc->mouseDown (ev);
                    sc->mouseUp (ev);
                }
                run (40);
                std::string changed;
                for (int i = 0; i < sq.patternCount(); ++i)
                {
                    bool same = before[(size_t) i].lanes.size() == sq.patterns[(size_t) i].lanes.size();
                    for (size_t l = 0; same && l < before[(size_t) i].lanes.size(); ++l)
                        same = before[(size_t) i].lanes[l].steps == sq.patterns[(size_t) i].lanes[l].steps;
                    if (! same) changed += " P" + std::to_string (i + 1);
                }
                CHECK (! cells.empty() && changed == " P" + std::to_string (take + 1), "the Sequencer page edits the take's pattern");

                // the Grid: place the pattern on the track's row and play it
                ed.reset();
                p.viewMode = SliceLabProcessor::kGridPage;
                ed.reset (p.createEditor());
                ed->setSize (1100, 880);
                int trackRow = -1;
                for (int r = 0; r < (int) sq.song.rows.size(); ++r) if (sq.song.rows[(size_t) r].kind == seq::RowKind::track) trackRow = r;
                if (trackRow >= 0)
                    p.editSequencer ([trackRow, take] (seq::Sequencer& s)
                    {
                        s.song.rows[(size_t) trackRow].blocks.push_back ({ take, 0, seq::patternBars (s.patterns[(size_t) take]) });
                    });
                p.setToolbarPlayback (seq::Sequencer::toolbarGrid, true);
                run (40);
                sq.stop();
                sq.playFromToolbar (seq::Sequencer::toolbarGrid);
                std::array<seq::Event, 64> events {};
                int laneZeroAtStart = 0, laneZeroLater = 0;
                for (int done = 0; done < (int) (SR * 8.0); done += 512)
                {
                    const int n = sq.process (512, SR, 120, false, 0, events.data(), 64);
                    for (int e = 0; e < n; ++e)
                        if (events[(size_t) e].lane == 0)
                            ++((done + events[(size_t) e].offset) < (int) (SR * 0.1) ? laneZeroAtStart : laneZeroLater);
                }
                sq.stop();
                const auto& l0 = sq.patterns[(size_t) take].lanes.front();
                CHECK (! l0.steps[0].on && l0.steps[4].on && l0.steps[12].on, "the moved note and the clicked-in step stay in the pattern after the Grid plays");
                CHECK (laneZeroAtStart == 0 && laneZeroLater >= 2, "the Grid block plays the edited pattern, not the take as recorded ("
                       + std::to_string (laneZeroAtStart) + " at the old step, " + std::to_string (laneZeroLater) + " later)");
            }
        }

        std::cout << "The Grid keeps playing on every page\n";
        {
            struct FakeLive : juce::AudioPlayHead
            {
                double bpm = 120.0; bool playing = false; double ppq = 0.0;
                juce::Optional<PositionInfo> getPosition() const override
                {
                    PositionInfo info;
                    info.setBpm (bpm);
                    info.setIsPlaying (playing);
                    info.setPpqPosition (ppq);
                    return info;
                }
            } live;
            for (const bool withLive : { false, true })
            {
                SliceLabProcessor p;
                p.setPlayConfigDetails (0, 2, SR, 512);
                p.prepareToPlay (SR, 512);
                if (withLive) p.setPlayHead (&live);
                live.playing = false; live.ppq = 0.0;
                // a bass pattern with a note on every beat, on the Grid for 2 bars, looped
                p.editSequencer ([] (seq::Sequencer& s)
                {
                    auto& pat = s.patterns[0];
                    pat = seq::Pattern{};
                    seq::Lane bass;
                    bass.kind = seq::LaneKind::bass;
                    for (int i = 0; i < 16; i += 4) { bass.steps[(size_t) i].on = true; bass.steps[(size_t) i].note = 48; bass.steps[(size_t) i].ties = 2; }
                    pat.lanes.push_back (bass);
                    s.syncRows ([] (int) { return true; }, {});
                    for (auto& r : s.song.rows)
                        if (r.kind == seq::RowKind::bass) r.blocks.push_back ({ 0, 0, 2 });
                    s.song.loop = true;
                    s.song.loopStart = 0;
                    s.song.loopEnd = 1;
                    s.current = 1;   // the pattern on screen elsewhere is an empty one
                });
                p.viewMode = SliceLabProcessor::kGridPage;
                std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
                editor->setSize (1100, 880);
                SegmentedControl* pages = nullptr;
                for (auto* child : editor->getChildren())
                    if (auto* control = dynamic_cast<SegmentedControl*> (child); control && control->getSelected() == pageButton (8)) pages = control;
                CHECK (pages != nullptr, "found the page selector on the Grid page");
                if (pages == nullptr) continue;
                juce::AudioBuffer<float> io (2, 512);
                auto loudness = [&] (int blocks)
                {
                    float peak = 0.0f;
                    for (int i = 0; i < blocks; ++i)
                    {
                        juce::MidiBuffer none;
                        p.processBlock (io, none);
                        peak = juce::jmax (peak, io.getMagnitude (0, 512));
                        if (live.playing) live.ppq += 512.0 / SR * live.bpm / 60.0;
                    }
                    return peak;
                };
                if (withLive) live.playing = true;
                else p.setToolbarPlayback (seq::Sequencer::toolbarGrid, true);
                const std::string how = withLive ? "with Live playing" : "from SliceLab's Play";
                CHECK (loudness (100) > 0.01f, "the Grid plays " + how);
                const char* names[] = { "Sample tab of the Edit", "Dig", "Edit", "Tracks", "Bass", "Drums", "Sequencer", "Patterns", "Grid" };
                for (const int page : { 5, 0, 2, 3, 4, 6, 7, 1, 8, 5 })
                {
                    if (! SLICELAB_WITH_DIG && page == 1) continue;
                    if (page == 0)   // the Sampler is now the Edit page's Sample tab
                    {
                        for (auto* child : editor->getChildren())
                            if (auto* b = dynamic_cast<juce::Button*> (child); b != nullptr && b->getButtonText() == "Sample" && b->onClick)
                                b->onClick();
                    }
                    else pages->setSelected (pageButton (page), true);
                    if (page == 4)   // the Bass page's working pattern (empty here) plays in place of the Grid's Bass row
                        CHECK (loudness (100) < 0.001f, std::string ("on the Bass page its working pattern replaces the Grid's Bass row ") + how);
                    else
                        CHECK (loudness (100) > 0.01f, std::string ("the Grid keeps playing on the ") + names[page] + " page " + how);
                }
                // stopped, the other pages go back to playing their own pattern with Live
                if (withLive)
                {
                    live.playing = false;
                    loudness (4);
                    pages->setSelected (pageButton (6), true);
                    loudness (4);
                    CHECK (! p.getSequencer().playsSong(), "once Live stops, the Sequencer page plays its pattern again");
                }
                else
                {
                    p.setToolbarPlayback (seq::Sequencer::toolbarGrid, false);
                    loudness (200);
                    CHECK (loudness (20) < 0.001f, "Stop stops the Grid from another page");
                }
                p.setPlayHead (nullptr);
            }
        }

        std::cout << "Bank-aware typing shortcuts\n";
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            juce::String error;
            if (p.loadFile (tmp, error))
            {
                p.applyEdit ([] (SampleData& d)
                {
                    const Slice playable = d.slices.front();
                    d.slices.assign (SliceLabProcessor::kMaxSlices, playable);
                });
                p.sliceToNewTrack (error);
                p.sliceToNewTrack (error);
            }
            CHECK (p.getNumTracks() == 2, "created tracks for bank-aware typing playback");
            if (p.getNumTracks() == 2)
            {
                constexpr int a16 = 15, b16 = 31;
                p.setTrackPadParams (1, a16, [] (Slice& s) { s.mode = TriggerMode::noteOn; s.decayMs = 1.0f; });
                p.currentTrack = 1;
                p.viewMode = 1;
                std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
                SegmentedControl* pages = nullptr;
                for (auto* child : editor->getChildren())
                    if ((pages = dynamic_cast<SegmentedControl*> (child)) != nullptr) break;
                CHECK (pages != nullptr, "the editor exposes its page selector");
                const juce::KeyPress plainP ('p', {}, 'p');
                const juce::KeyPress modifiedP ('p', juce::ModifierKeys::shiftModifier, 'P');
                CHECK (! editor->keyPressed (modifiedP), "modified P stays available to the host");
                CHECK (editor->keyPressed (plainP), "Tracks handles P in bank A");
                p.padBank = 1;
                CHECK (editor->keyPressed (plainP), "an OS repeat is handled after changing banks");

                juce::AudioBuffer<float> output (2, 512);
                juce::MidiBuffer midi;
                p.processBlock (output, midi);
                CHECK (p.getTriggerCount (1, a16) == 1 && p.getTriggerCount (0, a16) == 0
                       && p.getTriggerCount (1, b16) == 0 && output.getMagnitude (0, 512) > 0.01f,
                       "holding P plays only the original A16 on the selected track");
                p.setRootNote (48);
                CHECK (editor->keyStateChanged (false), "releasing P sends the original pad's note-off");
                p.processBlock (output, midi);
                CHECK (output.getMagnitude (128, 384) < 1.0e-6f, "Note On releases after both bank and Low Key change");

                auto playsBank = [&] (int source, int bank)
                {
                    p.padBank = bank;
                    const std::string keys = "awsedftgyhujkolp";
                    bool handled = true;
                    for (const char key : keys)
                        handled = editor->keyPressed (juce::KeyPress (key, {}, (juce::juce_wchar) key)) && handled;
                    p.processBlock (output, midi);
                    editor->keyStateChanged (false);
                    p.processBlock (output, midi);
                    for (int i = 0; i < 16; ++i)
                        handled = handled && p.getTriggerCount (source, bank * 16 + i) == 1;
                    return handled;
                };
                CHECK (playsBank (1, 1), "all 16 typing keys play bank B on Tracks, including P for B16");

                if (pages != nullptr)
                {
                    pages->setSelected (pageButton (2), true);
                    constexpr int edit = SliceLabProcessor::kEditorSource;
                    CHECK (playsBank (edit, 7), "all 16 typing keys play bank H on Edit, including P for H16");
                    midi.addEvent (juce::MidiMessage::noteOn (1, p.getRootNote(), 1.0f), 0);
                    p.processBlock (output, midi);
                    CHECK (p.getTriggerCount (edit, 0) == 1, "incoming MIDI keeps its absolute Low Key mapping in bank H");
                    midi.clear();
                    pages->setSelected (pageButton (3), true);
                    p.padBank = 1;
                    p.assignChopToPad (1, b16, -1);
                    CHECK (editor->keyPressed (plainP), "empty B16 consumes P on Tracks");
                    p.processBlock (output, midi);
                    CHECK (p.getTriggerCount (1, b16) == 1 && p.getTriggerCount (1, a16) == 1,
                           "empty B16 cannot fall through to another pad");
                    pages->setSelected (pageButton (4), true);
                    CHECK (! editor->keyPressed (plainP), "P remains available to the host outside Edit and Tracks");
                }
            }
        }

        std::cout << "Keyboard\n";
        {
            SliceLabProcessor kp;
            kp.setPlayConfigDetails (0, 2, SR, 512);
            kp.prepareToPlay (SR, 512);
            juce::String kerr;
            kp.loadFile (tmp, kerr);
            ChopSettings ks; ks.mode = ChopMode::regions; ks.regions = 64;
            kp.chop (ks);
            juce::AudioBuffer<float> kout (2, 512);
            auto key = [&] (int ch, int note)
            {
                juce::MidiBuffer m;
                m.addEvent (juce::MidiMessage::noteOn (ch, note, 1.0f), 0);
                kp.processBlock (kout, m);
                juce::MidiBuffer off;
                off.addEvent (juce::MidiMessage::allNotesOff (ch), 0);
                kp.processBlock (kout, off);
            };
            // keys counted from the low key: 1-16 = bank A, 17 = bank B pad 1, 33 = bank C pad 1, ...
            bool allBanks = true;
            for (int k = 0; k < 64; ++k)
            {
                const auto before = kp.getTriggerCount (-1, k);
                key (1, 36 + k);
                allBanks = allBanks && kp.getTriggerCount (-1, k) == before + 1;
            }
            CHECK (allBanks, "keys 1-64 from C1 play pads A01-D16 in order");
            const auto b1 = kp.getTriggerCount (-1, 16);
            key (1, 36 + 16);
            CHECK (kp.getTriggerCount (-1, 16) == b1 + 1 && kp.getTriggerCount (-1, 0) > 0, "17th key plays bank B pad 1");
            const auto c1 = kp.getTriggerCount (-1, 32);
            key (3, 36 + 32);
            CHECK (kp.getTriggerCount (-1, 32) == c1 + 1, "any MIDI channel plays the pads (no tracks)");

            // a 25-key keyboard starting at C2 (48): learn it as the low key
            kp.startLowKeyLearn();
            const auto a5 = kp.getTriggerCount (-1, 12);
            key (1, 48);
            CHECK (kp.getRootNote() == 48 && ! kp.isLearningLowKey(), "learn sets the low key from the next key");
            CHECK (kp.getTriggerCount (-1, 12) == a5, "the learn key press doesn't play a pad");
            const auto a1 = kp.getTriggerCount (-1, 0), b1b = kp.getTriggerCount (-1, 16);
            key (1, 48);
            key (1, 48 + 16);
            CHECK (kp.getTriggerCount (-1, 0) == a1 + 1 && kp.getTriggerCount (-1, 16) == b1b + 1,
                   "after learning, the lowest key is A01 and the 17th is B01");

            juce::MemoryBlock ksState;
            kp.getStateInformation (ksState);
            SliceLabProcessor kq;
            kq.setStateInformation (ksState.getData(), (int) ksState.getSize());
            CHECK (kq.getRootNote() == 48, "low key is saved with the set");
            kp.setRootNote (200);
            CHECK (kp.getRootNote() == 127, "low key is clamped to MIDI range");
            kp.setRootNote (36);

            // pad section: opens on bank A, LEARN button arms learning, a hidden-bank hit doesn't switch banks
            kp.padBank = 3;
            std::unique_ptr<juce::AudioProcessorEditor> ked (kp.createEditor());
            CHECK (kp.padBank == 0, "plugin window opens on bank A");
            PadGrid* grid = nullptr;
            for (auto* c : ked->getChildren()) if (auto* pg = dynamic_cast<PadGrid*> (c)) grid = pg;
            juce::TextButton* learnBtn = nullptr;
            if (grid != nullptr)
                for (auto* c : grid->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == "Learn") learnBtn = b;
            CHECK (grid != nullptr && learnBtn != nullptr, "pad section has a LEARN button");
            if (grid != nullptr && learnBtn != nullptr)
            {
                learnBtn->setToggleState (true, juce::dontSendNotification);   // what a click does
                learnBtn->onClick();
                CHECK (kp.isLearningLowKey(), "LEARN waits for a key");
                key (1, 40);
                grid->tick();
                CHECK (kp.getRootNote() == 40 && ! learnBtn->getToggleState(), "LEARN takes the key and turns itself off");
                kp.setRootNote (36);
                key (1, 36 + 20);   // bank B pad 5
                grid->tick();
                kp.setSelectedSlice (40);
                grid->tick();
                CHECK (kp.padBank == 0, "keys and slice selection don't switch the shown bank");
            }

        }

        // Render the editor to a PNG for a visual check
        if (auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); snapshotPath.isNotEmpty())
        {
            ChopSettings rs; rs.mode = ChopMode::regions; rs.regions = 16;
            p.chop (rs);
            p.chopSettings = rs;
            p.setSelectedSlice (2);
            p.setOriginalBpm (92.0);
            p.setOriginalKey (makeKey (9, true));
            p.setSemitones (2);
            p.setTargetBpm (100.0);
            p.waitForRender (10000);
            p.viewMode = 0;   // the Chop tab
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            ed->setSize (1100, 880);
            juce::MidiBuffer hit;
            hit.addEvent (juce::MidiMessage::noteOn (1, 42, 1.0f), 0);
            p.processBlock (out, hit);
            auto snap = [&] (const juce::String& suffix)
            {
                const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
                juce::File f (snapshotPath + suffix + ".png");
                f.deleteFile();
                juce::FileOutputStream fos (f);
                juce::PNGImageFormat().writeImageToStream (img, fos);
                std::cout << "  wrote snapshot " << f.getFullPathName() << "\n";
            };
            auto clickTab = [&] (const juce::String& name)
            {
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getButtonText() == name && b->onClick)
                        b->onClick();
            };
            snap ("_chop");
            clickTab ("Pad");
            snap ("_pad");
            clickTab ("Process");
            snap ("_process");
            clickTab ("Sample");
            snap ("_sample");
            clickTab ("Process");

            // the touch layout, at the size SliceBox shows on the Pi's 10" screen (1920x1200 at 1.43)
            if (auto* sle = dynamic_cast<SliceLabEditor*> (ed.get()))
            {
                ed->setSize (1343, 839);
                sle->setTouchLayout (true);
                clickTab ("Chop");
                snap ("_touch_chop");
                clickTab ("Pad");
                snap ("_touch_pad");
                clickTab ("Sample");
                snap ("_touch_sample");
                // every page, by its button in the page switch
                for (auto* c : ed->getChildren())
                    if (auto* sw = dynamic_cast<SegmentedControl*> (c); sw != nullptr && sw->onChange && sw->getWidth() >= 500)
                    {
                        int overdubPages = 0;
                        for (int b = 0; b < 9; ++b)
                        {
                            sw->onChange (b);
                            snap ("_touch_page" + juce::String (b));
                            // Overdub sits in the toolbar, just left of Play (Rec, Stop, Play), where it shows at all
                            juce::Component *overdub = nullptr, *play = nullptr;
                            for (auto* k : ed->getChildren())
                                if (auto* tb = dynamic_cast<juce::TextButton*> (k); tb != nullptr && tb->isVisible())
                                {
                                    if (tb->getButtonText() == "Overdub") overdub = tb;
                                    if (tb->getButtonText() == "Play" && tb->getY() < 160) play = tb;
                                }
                            if (overdub != nullptr)
                            {
                                ++overdubPages;
                                CHECK (play != nullptr && overdub->getRight() <= play->getX() && play->getX() - overdub->getRight() <= 8
                                           && overdub->getY() == play->getY() && overdub->getHeight() == play->getHeight(),
                                       "touch layout: Overdub sits beside the toolbar's Play");
                            }
                        }
                        CHECK (overdubPages >= 2, "touch layout: Overdub is in the toolbar on the Drums and Bass pages");
                       #if SLICELAB_WITH_DIG
                        sw->onChange (1);   // back to Edit
                       #else
                        sw->onChange (0);
                       #endif
                        break;
                    }
                sle->setTouchLayout (false);
                CHECK (! theme::largeText, "the touch layout's larger text goes with it");
                ed->setSize (1100, 880);
                clickTab ("Process");
            }

            juce::String serr;
            p.setSliceParams (0, [] (Slice& sl) { sl.reverse = true; });
            p.sliceToNewTrack (serr);
            p.sliceToNewTrack (serr);
            p.assignChopToPad (1, 3, 9);
            p.setTrackPadParams (1, 4, [] (Slice& sl) { sl.reverse = true; });
            p.selectedTrackPad = 3;
            p.viewMode = 1;
            p.currentTrack = 1;
            std::unique_ptr<juce::AudioProcessorEditor> ted (p.createEditor());
            {
                // a key plays bank B while bank A is shown -> B lights blue
                juce::MidiBuffer hitB;
                hitB.addEvent (juce::MidiMessage::noteOn (2, 36 + 16 + 2, 1.0f), 0);
                p.processBlock (out, hitB);
                for (auto* c : ted->getChildren()) if (auto* pg = dynamic_cast<PadGrid*> (c)) pg->tick();
            }
            ted->setSize (1100, 880);
            ed = std::move (ted);
            juce::MidiBuffer hit2;
            hit2.addEvent (juce::MidiMessage::noteOn (2, 36 + 3, 1.0f), 0);
            p.processBlock (out, hit2);
            for (int i = 0; i < 20; ++i) { juce::MidiBuffer none; p.processBlock (out, none); }
            snap ("_tracks");

            // 40 slices: banks A-C have samples, bank C half empty; a key hits bank B while C is shown
            ChopSettings r40; r40.mode = ChopMode::regions; r40.regions = 40;
            p.viewMode = 0;
            p.chop (r40);
            p.setSelectedSlice (33);
            std::unique_ptr<juce::AudioProcessorEditor> bed (p.createEditor());
            bed->setSize (1100, 880);
            ed = std::move (bed);
            for (auto* c : ed->getChildren())
                if (auto* pg = dynamic_cast<PadGrid*> (c))
                {
                    pg->setBank (2);
                    juce::MidiBuffer hb;
                    hb.addEvent (juce::MidiMessage::noteOn (5, 36 + 17, 1.0f), 0);
                    p.processBlock (out, hb);
                    pg->tick();
                }
            snap ("_banks");
        }
        tmp.deleteFile();
    }

    {
        std::cout << "\nUnsaved changes and a host's own settings in Undo\n";
        // a stand-in for SliceBox's effects: one value, written only when it's set (as the effects are)
        struct FakeHook : SliceLabProcessor::ChannelHook
        {
            int value = 0, reads = 0;
            bool isActive() noexcept override { return false; }
            bool process (const Channel&, float*, float*, int) noexcept override { return false; }
            void writeState (juce::ValueTree& root) override
            {
                if (value == 0) return;
                juce::ValueTree t ("HOSTFX");
                t.setProperty ("value", value, nullptr);
                root.appendChild (t, nullptr);
            }
            void readState (const juce::ValueTree& root) override
            {
                const int v = root.getChildWithName ("HOSTFX").getProperty ("value", 0);
                if (v != value) { value = v; ++reads; }
            }
        };
        SliceLabProcessor p;
        p.prepareToPlay (SR, 512);
        FakeHook hook;
        p.setChannelHook (&hook, 512);
        const auto start = p.getEditMark();
        p.viewMode = SliceLabProcessor::kGridPage;
        p.selectedTrackPad = 3;
        CHECK (p.getEditMark() == start, "changing page or selection isn't a change to the set");
        {
            const SliceLabProcessor::HistoryEdit edit (p);
            p.chooseOwnTempo (97.0);
        }
        const auto tempoMark = p.getEditMark();
        CHECK (tempoMark != start, "an undoable edit is");
        {
            const SliceLabProcessor::HistoryEdit edit (p);
            hook.value = 7;
        }
        const auto fxMark = p.getEditMark();
        CHECK (p.canUndo() && fxMark != tempoMark, "a host setting changed inside an undo step is an undo step of its own");
        p.undo();
        CHECK (hook.value == 0 && p.getEditMark() == tempoMark, "Undo takes the host setting back (its part goes)");
        p.undo();
        CHECK (p.getEditMark() == start, "undone to where it started: no changes again");
        p.redo();
        p.redo();
        CHECK (hook.value == 7 && p.getEditMark() == fxMark, "Redo brings both back, to the same mark");
        const int readsBefore = hook.reads;
        {
            const SliceLabProcessor::HistoryEdit edit (p);
            p.chooseOwnTempo (101.0);
        }
        p.undo();
        CHECK (hook.reads == readsBefore && hook.value == 7, "an unrelated undo leaves the host's settings alone");

        juce::MemoryBlock saved;
        p.getStateInformation (saved);
        const auto tree = juce::ValueTree::readFromData (saved.getData(), saved.getSize());
        CHECK (tree.getChildWithName ("HOSTFX").isValid() && ! tree.getChildWithName ("CAPTURED_TAKE").isValid(),
               "a saved set has the host's settings, and no undo-only recording");
        SliceLabProcessor q;
        FakeHook hook2;
        q.setChannelHook (&hook2, 512);
        const auto before = q.getEditMark();
        q.setStateInformation (saved.getData(), (int) saved.getSize());
        CHECK (hook2.value == 7 && q.getEditMark() != before && ! q.canUndo(), "loading reads them back, at a new mark, with no history");
        q.setChannelHook (nullptr, 0);
        p.setChannelHook (nullptr, 0);

        // without a hook, a saved set has no undo-only recording either (it used to be written there)
        SliceLabProcessor plain;
        juce::MemoryBlock plainState;
        plain.getStateInformation (plainState);
        CHECK (! juce::ValueTree::readFromData (plainState.getData(), plainState.getSize()).getChildWithName ("CAPTURED_TAKE").isValid(),
               "no CAPTURED_TAKE in a saved set");
    }
    {
        std::cout << "\nRecorded notes are unsaved changes, whatever else changes during the take\n";
        // The review's case (Phase 1.1H): Rec on Bass or Tracks, a note, the Click setting changed,
        // a save while the take goes on, another note. The second note went into the take's undo
        // step behind the Click change, and the edit mark (unsaved work, recovery copies) stayed where
        // it was saved, so New went ahead and the note was lost. Every recorded change now moves the
        // mark, in the newest undo step.
        auto toggleClick = [] (SliceLabProcessor& proc)
        {
            const SliceLabProcessor::HistoryEdit edit (proc);   // as the Rec menu's Click does
            auto& s = proc.getSequencerUnlocked();
            s.clickWhileRecording = ! s.clickWhileRecording.load();
        };
        auto stateOf = [] (SliceLabProcessor& proc)
        {
            juce::MemoryBlock m;
            proc.getStateInformation (m);
            return m;
        };
        auto countOn = [] (const seq::Pattern& pat, seq::LaneKind kind)
        {
            int n = 0;
            for (const auto& l : pat.lanes)
                if (l.kind == kind)
                    for (int i = 0; i < pat.length; ++i) n += l.steps[(size_t) i].on ? 1 : 0;
            return n;
        };
        // a working-pattern take on Bass (`kind` bass) or Tracks (trackPad): notes a beat apart
        struct Take
        {
            SliceLabProcessor& p;
            seq::RecordingSource source;
            int channel;
            juce::AudioBuffer<float> io { 2, 64 };
            void run (int blocks)
            {
                for (int b = 0; b < blocks; ++b) { juce::MidiBuffer none; p.processBlock (io, none); }
            }
            bool start()
            {
                juce::String error;
                if (p.startRecordingTake (error, source) < 0) return false;
                for (int b = 0; b < 40000 && p.getSequencer().getTakeState() != seq::TakeState::recording; ++b) run (1);
                return p.getSequencer().getTakeState() == seq::TakeState::recording;
            }
            void note (int n)
            {
                juce::MidiBuffer down, up;
                down.addEvent (juce::MidiMessage::noteOn (channel, n, 1.0f), 0);
                up.addEvent (juce::MidiMessage::noteOff (channel, n), 0);
                p.processBlock (io, down);
                run (40);
                p.processBlock (io, up);
                p.drainRecordedHits();
                run (300);   // most of a beat on, so the next note lands on another step
            }
        };
        auto workOf = [] (SliceLabProcessor& proc, seq::LaneKind kind) -> const seq::Pattern&
        { return kind == seq::LaneKind::bass ? proc.getSequencer().bassWork : proc.getSequencer().trackWork; };

        for (const auto kind : { seq::LaneKind::bass, seq::LaneKind::trackPad })
        {
            const juce::String name (kind == seq::LaneKind::bass ? "Bass" : "Tracks");
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 64);
            p.prepareToPlay (SR, 64);
            auto& sq = p.getSequencerUnlocked();
            sq.takeBars = 4;
            seq::RecordingSource source { kind, 0 };
            int channel = 16, firstNote = 40;
            if (kind == seq::LaneKind::bass)
            {
                p.viewMode = SliceLabProcessor::kBassPage;
                p.setBassWorkMode (true);
            }
            else
            {
                slicelab::SampleData d;
                d.sampleRate = SR;
                d.audio.setSize (2, 44100);
                juce::Random r (3);
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < d.audio.getNumSamples(); ++i) d.audio.setSample (c, i, r.nextFloat() * 0.5f - 0.25f);
                for (int c = 0; c < 4; ++c) { slicelab::Slice sl; sl.start = c * 11025; sl.end = (c + 1) * 11025; d.slices.push_back (sl); }
                p.addProgramFromAudio (std::move (d), "Loop");
                juce::String error;
                p.sliceToNewTrack (error);
                p.currentTrack = 0;
                p.setTrackWorkMode (true);
                source.trackUid = p.getTrack (0).uid;
                channel = 1;
                firstNote = 36;
            }
            Take take { p, source, channel };
            const auto count = [&] { return countOn (workOf (p, kind), kind); };
            CHECK (take.start(), name + ": a working-pattern take records");
            take.note (firstNote);
            CHECK (count() == 1 && p.canUndo(), name + ": the first note is in");
            const bool clickWas = sq.clickWhileRecording.load();
            toggleClick (p);
            const auto saved = p.getEditMark();
            const auto savedState = stateOf (p);   // a save while the take goes on
            take.note (firstNote + 1);
            CHECK (count() == 2 && p.getEditMark() != saved,
                   name + ": a note recorded after a save, with the Click changed between, is an unsaved change");
            {
                SliceLabProcessor fromSave, fromNow;
                fromSave.setStateInformation (savedState.getData(), (int) savedState.getSize());
                const auto now = stateOf (p);
                fromNow.setStateInformation (now.getData(), (int) now.getSize());
                CHECK (countOn (workOf (fromSave, kind), kind) == 1 && countOn (workOf (fromNow, kind), kind) == 2,
                       name + ": the save has the first note, the set as it is now has both");
            }
            p.undo();
            CHECK (count() == 1 && p.getEditMark() == saved && sq.clickWhileRecording.load() != clickWas,
                   name + ": Undo takes back the note after the save first: back at the saved point, no changes");
            p.redo();
            CHECK (count() == 2 && p.getEditMark() != saved, name + ": Redo brings it back: changed again");
            p.undo();
            p.undo();
            CHECK (count() == 1 && sq.clickWhileRecording.load() == clickWas,
                   name + ": the Click change is an undo step of its own: undone, the first note stays");
            p.undo();
            CHECK (count() == 0, name + ": then the first note goes");

            // the root note (and a parameter in an undo step) changed during a take, the same way
            // (Undo ended the take above: today Undo stops pattern recording; Phase 2 decides that)
            CHECK (take.start(), name + ": a new take");
            take.note (firstNote + 2);
            p.setRootNote (p.getRootNote() + 1);
            const auto savedAgain = p.getEditMark();
            take.note (firstNote + 3);
            CHECK (count() == 2 && p.getEditMark() != savedAgain, name + ": after a root note change, a note is still an unsaved change");
            {
                const SliceLabProcessor::HistoryEdit edit (p);   // a knob moved in an undo step
                auto* level = p.apvts.getParameter ("master");
                level->setValueNotifyingHost (level->getValue() * 0.5f);
            }
            const auto afterKnob = p.getEditMark();
            take.note (firstNote + 4);
            CHECK (count() == 3 && p.getEditMark() != afterKnob, name + ": and after a parameter change");
            sq.stopTake();
            p.drainRecordedHits();
            const auto stopped = p.getEditMark();
            CHECK (stopped != afterKnob, name + ": stopping keeps the mark the last note made");
        }

        // Drums: a recording pass's undo step is made when it ends (or when another edit comes)
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            p.setOwnTempo (120.0);
            auto& sq = p.getSequencerUnlocked();
            juce::AudioBuffer<float> io (2, 512);
            auto run = [&] (int blocks, int note = -1)
            {
                for (int b = 0; b < blocks; ++b)
                {
                    juce::MidiBuffer midi;
                    if (note >= 0 && b == 0) midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
                    io.clear();
                    p.processBlock (io, midi);
                }
                p.drainDrumRecording();   // (the editor's timer does this)
            };
            auto hits = [&]
            {
                int n = 0;
                for (const auto& l : sq.drumWork.lanes)
                    if (l.kind == seq::LaneKind::drum)
                        for (int i = 0; i < sq.drumWork.length; ++i) n += l.steps[(size_t) i].on ? 1 : 0;
                return n;
            };
            const int snare = p.getRootNote() + DrumSynth::snare;
            p.viewMode = SliceLabProcessor::kDrumPage;
            p.setDrumWorkMode (true);
            sq.setInternalPlay (true);
            run (1);
            p.startDrumRecording();
            run (12, snare);
            CHECK (hits() == 1 && p.getEditMark() != 1, "Drums: a hit in an overdub moves the mark at once");
            const auto saved = p.getEditMark();
            p.stopDrumRecording();
            CHECK (p.getEditMark() == saved && p.canUndo(),
                   "Drums: stopping right after a save, with nothing more recorded, isn't a change (and the pass is one undo step)");
            p.undo();
            CHECK (hits() == 0 && p.getEditMark() != saved, "Drums: Undo takes the pass back");

            sq.setInternalPlay (true);   // (Undo stops playback)
            run (1);
            p.startDrumRecording();
            run (12, snare);
            const bool clickWas = sq.clickWhileRecording.load();
            toggleClick (p);
            const auto savedMid = p.getEditMark();
            run (12, snare);   // a later step
            CHECK (hits() == 2 && p.getEditMark() != savedMid, "Drums: a hit after a setting change and a save is unsaved");
            p.stopDrumRecording();
            p.undo();
            CHECK (hits() == 1 && p.getEditMark() == savedMid && sq.clickWhileRecording.load() != clickWas,
                   "Drums: Undo takes back the hits after the change first, and only them (back at the saved point)");
            p.undo();
            CHECK (hits() == 1 && sq.clickWhileRecording.load() == clickWas, "Drums: then the setting, on its own");
            p.undo();
            CHECK (hits() == 0, "Drums: then the hits before it");
            sq.stop();
        }

        // Erase: the same for a pass of held pads
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            p.viewMode = SliceLabProcessor::kDrumPage;
            p.editSequencer ([] (seq::Sequencer& q)
            {
                q.current = 0;
                auto& pat = q.patterns[0];
                pat = seq::Pattern{};
                pat.lanes = seq::Sequencer::defaultLanes();
                for (int i = 0; i < 16; ++i) pat.lanes[1].steps[(size_t) i].on = true;
            }, false);
            auto& sq = p.getSequencerUnlocked();
            juce::AudioBuffer<float> io (2, 512);
            auto run = [&] (int blocks, juce::MidiBuffer midi = {})
            {
                for (int b = 0; b < blocks; ++b) { p.processBlock (io, midi); midi.clear(); }
                p.drainErased();
            };
            sq.setInternalPlay (true);
            run (2);
            p.setErase (true);
            juce::MidiBuffer press, release;
            press.addEvent (juce::MidiMessage::noteOn (2, p.getRootNote(), 1.0f), 0);
            release.addEvent (juce::MidiMessage::noteOff (2, p.getRootNote()), 0);
            run (1, press);
            run (20);
            run (1, release);
            const auto saved = p.getEditMark();
            run (4);
            p.setErase (false);
            CHECK (p.getEditMark() == saved && p.canUndo(), "Erase: letting go right after a save, with nothing more erased, isn't a change");
            sq.stop();
        }
    }
}

//==============================================================================
// Phase 1.1M-P (the third review): recorded input is serviced by the processor and saved exactly
// once, drags never take recorded notes with them, an empty Overdub gives its pattern back, and the
// audio input's take starts and ends in step with the audio thread.
namespace
{
    struct Rig
    {
        SliceLabProcessor p;
        juce::AudioBuffer<float> io { 2, 512 };
        int mode = 0;   // the page: 1 Tracks, 3 Bass, 4 Drums
        Rig()
        {
            p.setPlayConfigDetails (2, 2, 48000, 512);
            p.prepareToPlay (48000, 512);
            p.setOwnTempo (120);
        }
        void block (int channel = 0, int key = 0, bool off = false)
        {
            juce::MidiBuffer m;
            for (int i = 0; i < 512; ++i)
                for (int ch = 0; ch < 2; ++ch) io.setSample (ch, i, 0.0f);
            if (channel > 0) m.addEvent (off ? juce::MidiMessage::noteOff (channel, key) : juce::MidiMessage::noteOn (channel, key, (juce::uint8) 100), 0);
            p.processBlock (io, m);
        }
        void blocks (int n) { while (n-- > 0) block(); }
        /** A take or Drums pass on `page`, running past its count-in. */
        bool begin (int page)
        {
            mode = page;
            p.viewMode = page;
            juce::String why;
            if (page == 1)
            {
                SampleData d;
                d.audio.setSize (2, 4096);
                d.audio.clear();
                d.audio.setSample (0, 0, .25f);
                d.sampleRate = 48000;
                Slice sl;
                sl.start = 0;
                sl.end = 4096;
                d.slices.push_back (sl);
                p.addProgramFromAudio (d, "test");
                if (p.sliceToNewTrack (why) < 0) return false;
                p.currentTrack = 0;
                p.setTrackWorkMode (true);
                if (p.recordNewPattern (why, { seq::LaneKind::trackPad, p.getTrack (0).uid }) < 0) return false;
            }
            if (page == 3)
            {
                p.setBassWorkMode (true);
                if (p.recordNewPattern (why, { seq::LaneKind::bass, 0 }) < 0) return false;
            }
            if (page == 4)
            {
                p.setDrumWorkMode (true);
                p.recordNewDrumPattern();
            }
            blocks (210);
            return true;
        }
        /** One note into the take (queued by the audio thread, not taken in yet). */
        void play (int n = 0)
        {
            if (mode == 3) block (16, 43 + n);
            else block (1, p.getRootNote() + n);
        }
        void service() { p.serviceRecording(); }
        /** What the processor's own 20 ms timer runs (this test binary runs no message loop;
            SliceBox's tests run the real one, with no editor). */
        void tick() { p.serviceRecording(); }
        int hitsOnPage() const
        {
            const auto& s = p.getSequencer();
            const auto& pat = mode == 4 ? s.drumWork : mode == 3 ? s.bassWork : s.trackWork;
            int n = 0;
            for (const auto& lane : pat.lanes)
                if (lane.kind != seq::LaneKind::accent)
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

    int hitsIn (const juce::MemoryBlock& state, int page)
    {
        SliceLabProcessor q;
        q.setStateInformation (state.getData(), (int) state.getSize());
        const auto& s = q.getSequencer();
        const auto& pat = page == 4 ? s.drumWork : page == 3 ? s.bassWork : s.trackWork;
        int n = 0;
        for (const auto& lane : pat.lanes)
            if (lane.kind != seq::LaneKind::accent)
                for (int i = 0; i < seq::kMaxSteps; ++i) n += lane.steps[(size_t) i].on ? 1 : 0;
        return n;
    }

    const char* pageName (int page) { return page == 1 ? "Tracks" : page == 3 ? "Bass" : "Drums"; }
}

void testRecordingSafety()
{
    std::cout << "\nRecorded input is taken in by the processor and saved exactly once (Phase 1.1M)\n";
    juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_VST3;
    for (const int page : { 1, 3, 4 })
    {
        const juce::String name (pageName (page));
        // no editor at all: the processor's own timer takes the notes in
        {
            Rig r;
            CHECK (r.begin (page), name + ": a take starts with no editor");
            r.play();
            CHECK (r.hitsOnPage() == 0, name + ": the note is queued, not yet in the pattern");
            r.tick();   // the processor's own 20 ms timer (no editor)
            CHECK (r.hitsOnPage() == 1, name + ": with no editor, the processor's timer takes it in");
            CHECK (hitsIn (r.save(), page) == 1, name + ": and a save holds it");
        }
        // a save the moment after the note, before any timer: the save takes it in, once
        {
            Rig r;
            r.begin (page);
            r.play();
            const auto saved = r.save();
            CHECK (hitsIn (saved, page) == 1, name + ": a save right after a note holds it");
            const auto mark = r.p.getEditMark();
            r.service();
            CHECK (r.hitsOnPage() == 1 && r.p.getEditMark() == mark, name + ": and it isn't taken in twice afterwards");
            r.play (1);
            r.service();
            CHECK (r.p.getEditMark() != mark && hitsIn (r.save(), page) == 2, name + ": a note after the save is a change, in the next save");
        }
        // The second queued hit belongs both to the work on screen and its bound slot.
        {
            Rig r;
            r.begin (page);
            r.play();
            r.service();
            r.blocks (60);
            r.play (1);
            const auto saved = r.saveOffThread();
            Rig loaded;
            loaded.mode = page;
            if (page == 1) loaded.begin (page);   // force different runtime track IDs
            loaded.p.setStateInformation (saved.getData(), (int) saved.getSize());
            const auto& sq = loaded.p.getSequencer();
            const int slot = page == 1 ? sq.trackWorkFrom.load() : page == 3 ? sq.bassWorkFrom.load() : sq.drumWorkFrom.load();
            CHECK (juce::isPositiveAndBelow (slot, sq.patternCount()) && loaded.hitsOnPage() == 2,
                   name + ": worker save restores both notes and a valid binding");
            { SliceLabEditor editor (loaded.p); }
            loaded.service();
            CHECK (loaded.hitsOnPage() == 2 && hitsIn (loaded.save(), page) == 2,
                   name + ": opening the editor and saving again keeps both bound notes");
            if (page == 1)
            {
                const auto uid = loaded.p.getTrack (0).uid;
                bool mapped = uid != r.p.getTrack (0).uid;
                for (const auto& lane : sq.trackWork.lanes)
                    if (lane.kind == seq::LaneKind::trackPad) mapped &= lane.trackUid == uid;
                CHECK (mapped, "Tracks: recorded lanes belong to the restored track");
            }
        }
        // a host saving from its own thread while the message thread is stalled
        {
            Rig r;
            r.begin (page);
            r.play();
            juce::Thread::sleep (60);   // no timer can run: this thread is the message thread
            const auto saved = r.saveOffThread();
            CHECK (r.hitsOnPage() == 0, name + ": a save off the message thread leaves the patterns and history alone");
            CHECK (hitsIn (saved, page) == 1, name + ": but its state holds the queued note");
            r.service();
            CHECK (r.hitsOnPage() == 1 && hitsIn (r.save(), page) == 1, name + ": taken in later, once, and saved once");
            CHECK (hitsIn (r.saveOffThread(), page) == 1, name + ": a second save off the thread, with nothing queued, holds it once");
        }
    }
    {
        // A queued drum strike was played on Analog, even if Hybrid is selected before intake.
        Rig r;
        r.begin (4);
        r.play();
        r.p.apvts.getParameter ("drum_hybrid")->setValueNotifyingHost (1.0f);
        r.p.syncDrumWorkMachine();
        const auto saved = r.saveOffThread();
        r.service();
        Rig loaded;
        loaded.mode = 4;
        loaded.p.setStateInformation (saved.getData(), (int) saved.getSize());
        for (auto* rig : { &r, &loaded })
        {
            CHECK (rig->p.getSequencer().drumWorkMachine.load() == 1 && rig->hitsOnPage() == 0,
                   "the new drum machine does not inherit an older queued hit");
            rig->p.apvts.getParameter ("drum_hybrid")->setValueNotifyingHost (0.0f);
            rig->p.syncDrumWorkMachine();
            CHECK (rig->hitsOnPage() == 1, "the original drum machine keeps its hit");
        }
    }
    {
        Rig r;
        r.begin (3);
        r.play();
        r.service();
        r.blocks (60);
        r.play (1);
        const auto saved = r.saveOffThread();
        struct SnapshotHook : SliceLabProcessor::ChannelHook
        {
            bool isActive() noexcept override { return false; }
            bool process (const Channel&, float*, float*, int) noexcept override { return false; }
            void writeState (juce::ValueTree&) override { if (writing) writing(); }
            void readState (const juce::ValueTree&) override { if (reading) reading(); }
            std::function<void()> writing, reading;
        } hook;
        Rig loaded;
        loaded.mode = 3;
        juce::MemoryBlock during;
        hook.reading = [&] { during = loaded.saveOffThread(); };
        loaded.p.setChannelHook (&hook, 512);
        loaded.p.setStateInformation (saved.getData(), (int) saved.getSize());
        loaded.p.setChannelHook (nullptr, 0);
        CHECK (hitsIn (during, 3) == 2 && loaded.hitsOnPage() == 2, "a concurrent snapshot during channel restore sees complete incoming work");
        r.blocks (60);
        hook.writing = [&] { r.play (2); };
        r.p.setChannelHook (&hook, 512);
        const auto cut = r.saveOffThread();
        r.p.setChannelHook (nullptr, 0);
        r.service();
        CHECK (hitsIn (cut, 3) == 2 && r.hitsOnPage() == 3, "a hit after the snapshot boundary waits for the next save");
    }
    {
        // a bass note-off still queued when a save is made off the thread: the note keeps its length
        Rig r;
        r.begin (3);
        r.block (16, 43);
        r.service();
        r.blocks (60);
        const auto whileDown = r.saveOffThread();
        CHECK (r.p.getSequencer().heldNote().note == 43, "saving the gate leaves the live key down");
        r.block (16, 43, true);
        const auto saved = r.saveOffThread();
        r.service();
        auto heldOf = [] (const seq::Pattern& pat)
        {
            for (const auto& l : pat.lanes)
                if (l.kind == seq::LaneKind::bass)
                    for (int i = 0; i < seq::kMaxSteps; ++i)
                        if (l.steps[(size_t) i].on) return std::pair<int, double> { l.steps[(size_t) i].ties, l.hitsAt (i).empty() ? 0.0 : l.hitsAt (i)[0].holdBeats };
            return std::pair<int, double> { -1, -1.0 };
        };
        SliceLabProcessor q;
        q.setStateInformation (saved.getData(), (int) saved.getSize());
        const auto live = heldOf (r.p.getSequencer().bassWork), loaded = heldOf (q.getSequencer().bassWork);
        CHECK (live.second > 0.0 && std::abs (live.second - loaded.second) < 1.0e-9 && live.first == loaded.first,
               "Bass: a note-off still queued at an off-thread save gives the saved note its length");
        q.setStateInformation (whileDown.getData(), (int) whileDown.getSize());
        const auto elapsed = heldOf (q.getSequencer().bassWork);
        CHECK (elapsed.second > 1.0 && std::abs (live.second - elapsed.second) < 1.0e-8,
               "a key still down at save has its exact elapsed gate up to the block boundary");
    }
    {
        Rig r;
        r.begin (3);
        r.play();
        r.service();
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (16, 43), 0);
        r.p.editSequencer ([&] (seq::Sequencer&)
        {
            std::thread audio ([&] { r.p.processBlock (r.io, off); });
            audio.join();
        }, false);
        r.blocks (1);
        r.service();
        CHECK (r.p.getSequencer().heldNote().note == -1 && r.hitsOnPage() == 1,
               "a release in a skipped audio block reaches the original key exactly once");
    }
    {
        Rig r;
        r.begin (3);
        r.p.beginHistoryEdit();
        r.p.chooseOwnTempo (140);
        auto* master = r.p.getParameters()[0];
        master->setValueNotifyingHost (0.3f);
        r.play();
        r.service();
        r.p.endHistoryEdit();
        r.p.finishRecording();
        r.p.undo();
        CHECK (std::abs (master->getValue() - 0.3f) < 1.0e-5 && r.hitsOnPage() == 1
               && std::abs (r.p.getOwnTempo() - 120.0) < 1.0e-6, "Undo of tempo preserves automation and the recorded note");
    }
    {
        Rig r;
        r.begin (3);
        r.play();
        r.p.finishRecording();
        r.p.setToolbarPlayback (0, false);
        r.block();
        auto& sq = r.p.getSequencerUnlocked();
        const int length = sq.bassWork.length;
        const auto prior = r.p.getEditMark();
        sq.takeBars = 8;
        juce::String error;
        r.p.startRecordingTake (error, seq::RecordingSource { seq::LaneKind::bass, 0 });
        r.p.beginHistoryEdit();
        r.p.chooseOwnTempo (145);
        r.p.endHistoryEdit();
        r.p.setToolbarPlayback (0, false);
        r.service();
        CHECK (sq.bassWork.length == length && r.p.getEditMark() != prior,
               "an empty overdub gives its extra bars back after a tempo change");
        r.p.undo();
        CHECK (sq.bassWork.length == length && r.p.getEditMark() == prior, "Undo of tempo returns to the original mark and length");
    }
    {
        // Erase still queued at an off-thread save
        Rig r;
        r.p.viewMode = SliceLabProcessor::kDrumPage;
        r.p.editSequencer ([] (seq::Sequencer& q)
        {
            q.current = 0;
            auto& pat = q.patterns[0];
            pat = seq::Pattern{};
            pat.lanes = seq::Sequencer::defaultLanes();
            for (int i = 0; i < 16; ++i) pat.lanes[1].steps[(size_t) i].on = true;
        }, false);
        r.p.getSequencerUnlocked().setInternalPlay (true);
        r.blocks (2);
        r.p.setErase (true);
        r.block (2, r.p.getRootNote());
        r.blocks (20);
        auto onIn = [] (const seq::Sequencer& s) { int n = 0; for (int i = 0; i < 16; ++i) n += s.patterns[0].lanes[1].steps[(size_t) i].on ? 1 : 0; return n; };
        const auto saved = r.saveOffThread();
        SliceLabProcessor q;
        q.setStateInformation (saved.getData(), (int) saved.getSize());
        r.p.drainErased();
        const int liveOn = onIn (r.p.getSequencer());
        CHECK (liveOn < 16 && onIn (q.getSequencer()) == liveOn, "Erase: steps cleared but still queued at an off-thread save are cleared in the save");
        r.p.setErase (false);
    }
    {
        // several saves at once from other threads, while the message thread takes notes in
        Rig r;
        r.begin (3);
        for (int i = 0; i < 4; ++i) { r.play (i); r.blocks (40); }
        std::vector<juce::MemoryBlock> states (3);
        std::vector<std::thread> writers;
        for (auto& st : states) writers.emplace_back ([&r, &st] { r.p.getStateInformation (st); });
        r.p.drainRecordedHits();   // (the timer's service skips while a save holds the queues: this waits)
        for (auto& w : writers) w.join();
        bool all = true;
        for (const auto& st : states) all = all && hitsIn (st, 3) == 4;
        CHECK (all && r.hitsOnPage() == 4, "saves from three threads at once, during the message thread's intake, each hold every note once");
    }
    {
        // a queue that fills while the message thread is stalled: what doesn't fit is counted, not guessed
        Rig r;
        r.mode = 4;
        r.p.viewMode = SliceLabProcessor::kDrumPage;
        r.p.setDrumWorkMode (true);
        r.p.startDrumRecording();
        r.blocks (210);
        juce::MidiBuffer m;
        for (int i = 0; i < 300; ++i) m.addEvent (juce::MidiMessage::noteOn (1, r.p.getRootNote() + (i % 4), (juce::uint8) 100), i);
        const auto before = r.p.getDroppedRecordedInput();
        r.p.processBlock (r.io, m);
        CHECK (r.p.getDroppedRecordedInput() - before == 300 - 255, "a full Drums queue (255 hits) counts the 45 it had no room for");
        const auto saved = r.saveOffThread();
        juce::ValueTree t = juce::ValueTree::readFromData (saved.getData(), saved.getSize());
        CHECK (! t.getChildWithName ("PENDING_RECORDING").isValid() && hitsIn (saved, 4) == 4,
               "all four voices in a full queue are saved as ordinary steps");
        r.p.processBlock (r.io, m);
        CHECK (r.p.getDroppedRecordedInput() - before == 345, "an off-thread save leaves all 255 queued hits for the live consumer");
        r.service();
        CHECK (hitsIn (r.save(), 4) == r.hitsOnPage() && r.hitsOnPage() == 4, "taken in once: four voices on one step");
    }
    {
        // the editor closed and opened again: the processor carries on taking notes in
        Rig r;
        r.p.viewMode = SliceLabProcessor::kDrumPage;
        {
            SliceLabEditor editor (r.p);
            editor.recordPagePattern (false);
            r.blocks (210);
            r.play();
            r.tick();
        }
        r.mode = 4;
        CHECK (r.hitsOnPage() == 1, "Drums: a note while the editor was open is in");
        r.play (1);
        r.tick();
        CHECK (r.hitsOnPage() == 2, "Drums: with the editor closed, the next note goes in too");
        {
            SliceLabEditor again (r.p);
            r.play (2);
            r.tick();
            CHECK (r.hitsOnPage() == 3 && hitsIn (r.save(), 4) == 3, "Drums: with a new editor, once each");
        }
    }
    {
        // a new set loaded while notes are queued: they stay with the old set
        Rig a, b;
        a.begin (3);
        a.play();
        const auto withPending = a.saveOffThread();
        b.begin (3);
        b.play (1);
        b.p.setStateInformation (withPending.getData(), (int) withPending.getSize());
        b.service();
        CHECK (b.hitsOnPage() == 1 && b.p.getSequencer().getTakeState() == seq::TakeState::idle,
               "loading a set: its own queued note comes in once, the old set's queued note doesn't");
    }
    juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;

    std::cout << "\nA drag during recording never takes a recorded note with it (Phase 1.1O)\n";
    for (const int page : { 1, 3, 4 })
    {
        const juce::String name (pageName (page));
        {
            // the review's case: a note, a tempo drag, a note during it, a save during it, the end
            Rig r;
            r.begin (page);
            r.play();
            r.service();
            r.blocks (60);
            r.p.beginHistoryEdit();
            r.p.chooseOwnTempo (140);
            r.play (1);
            r.service();
            r.p.closeOpenEdit();   // as a host noting a save point does (SliceBox's Save)
            const auto saved = r.save();
            const auto savedMark = r.p.getEditMark();
            r.p.chooseOwnTempo (150);   // the drag goes on after the save
            r.p.endHistoryEdit();
            r.p.finishRecording();
            CHECK (hitsIn (saved, page) == 2, name + ": the save during the drag holds both notes");
            r.p.undo();
            CHECK (r.hitsOnPage() == 2 && std::abs (r.p.getOwnTempo() - 140.0) < 1.0e-6 && r.p.getEditMark() == savedMark,
                   name + ": Undo takes back the rest of the drag (150 to 140), at the saved mark, with the notes");
            r.p.undo();
            CHECK (r.hitsOnPage() == 2 && std::abs (r.p.getOwnTempo() - 120.0) < 1.0e-6 && r.p.getEditMark() != savedMark,
                   name + ": the next Undo takes back the drag up to the save (120), keeping both notes: not the saved state");
            r.p.undo();
            CHECK (r.hitsOnPage() == 0 && std::abs (r.p.getOwnTempo() - 120.0) < 1.0e-6 && r.p.getEditMark() != savedMark,
                   name + ": the next takes back the take's notes, and only them");
            r.p.redo();
            CHECK (r.hitsOnPage() == 2 && std::abs (r.p.getOwnTempo() - 120.0) < 1.0e-6, name + ": Redo: the notes, at 120");
            r.p.redo();
            CHECK (r.hitsOnPage() == 2 && std::abs (r.p.getOwnTempo() - 140.0) < 1.0e-6 && r.p.getEditMark() == savedMark,
                   name + ": Redo: both notes at 140, the saved state again");
            r.p.redo();
            CHECK (std::abs (r.p.getOwnTempo() - 150.0) < 1.0e-6 && r.p.getEditMark() != savedMark, name + ": and the rest of the drag");
        }
        {
            // no save: a knob dragged while notes land; then a note after Undo
            Rig r;
            r.begin (page);
            auto* master = r.p.getParameters()[0];
            const float start = master->getValue();
            r.p.beginHistoryEdit ("master");
            master->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, start - 0.2f));
            r.play();
            r.service();
            master->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, start - 0.3f));
            r.p.endHistoryEdit();
            r.p.finishRecording();
            r.p.undo();
            CHECK (r.hitsOnPage() == 1 && std::abs (master->getValue() - start) < 1.0e-4,
                   name + ": Undo takes back the whole knob drag (one step), not the note recorded during it");
            r.p.undo();
            CHECK (r.hitsOnPage() == 0 && std::abs (master->getValue() - start) < 1.0e-4, name + ": then the note alone");
            r.p.redo();
            r.p.redo();
            CHECK (r.hitsOnPage() == 1 && std::abs (master->getValue() - juce::jlimit (0.0f, 1.0f, start - 0.3f)) < 1.0e-4,
                   name + ": Redo twice: the note and the knob where the drag ended");
        }
    }
    {
        // a drag that changes the pattern itself (its swing) while a note lands: what it did so far
        // closes as its own step first, so the note is still a step of its own
        Rig r;
        r.begin (3);
        r.p.beginHistoryEdit();
        r.p.editSequencer ([] (seq::Sequencer& q) { q.bassWork.swing = 60; }, false);
        r.play();
        r.service();
        r.p.editSequencer ([] (seq::Sequencer& q) { q.bassWork.swing = 65; }, false);
        r.p.endHistoryEdit();
        r.p.finishRecording();
        r.p.undo();
        CHECK (r.hitsOnPage() == 1 && r.p.getSequencer().bassWork.swing == 60, "a pattern drag with a note in it: Undo takes back the drag after the note");
        r.p.undo();
        CHECK (r.hitsOnPage() == 0 && r.p.getSequencer().bassWork.swing == 60, "then the note alone");
        r.p.undo();
        CHECK (r.hitsOnPage() == 0 && r.p.getSequencer().bassWork.swing == 50, "then the drag before it");
    }
    {
        // a knob turned (outside any undo step, as automation) while a take records: undoing the
        // notes leaves the knob where it is
        Rig r;
        r.begin (3);
        auto* master = r.p.getParameters()[0];
        master->setValueNotifyingHost (0.3f);
        r.play();
        r.service();
        r.p.finishRecording();
        r.p.undo();
        CHECK (r.hitsOnPage() == 0 && std::abs (master->getValue() - 0.3f) < 1.0e-4, "Undo of recorded notes leaves an automated knob alone");
    }
    {
        // a save in the middle of a drag with nothing recorded: the edit mark follows what was saved
        Rig r;
        r.p.beginHistoryEdit();
        r.p.chooseOwnTempo (133);
        r.p.closeOpenEdit();
        const auto saved = r.save();
        const auto savedMark = r.p.getEditMark();
        r.p.endHistoryEdit();
        CHECK (r.p.getEditMark() == savedMark, "a drag that stopped where it was saved is the saved state");
        r.p.undo();
        CHECK (std::abs (r.p.getOwnTempo() - 120.0) < 1.0e-6 && r.p.getEditMark() != savedMark, "Undo goes back past the save: a change");
        r.p.redo();
        CHECK (std::abs (r.p.getOwnTempo() - 133.0) < 1.0e-6 && r.p.getEditMark() == savedMark, "Redo: the saved state again");
    }
    {
        // Erase held, and a sequencer edit, during a drag
        Rig r;
        r.p.viewMode = SliceLabProcessor::kDrumPage;
        r.p.editSequencer ([] (seq::Sequencer& q)
        {
            q.current = 0;
            auto& pat = q.patterns[0];
            pat = seq::Pattern{};
            pat.lanes = seq::Sequencer::defaultLanes();
            for (int i = 0; i < 16; ++i) pat.lanes[1].steps[(size_t) i].on = true;
        }, false);
        auto onIn = [&r] { int n = 0; for (int i = 0; i < 16; ++i) n += r.p.getSequencer().patterns[0].lanes[1].steps[(size_t) i].on ? 1 : 0; return n; };
        r.p.getSequencerUnlocked().setInternalPlay (true);
        r.blocks (2);
        r.p.setErase (true);
        r.p.beginHistoryEdit();
        r.p.chooseOwnTempo (90);
        r.block (2, r.p.getRootNote());
        r.blocks (20);
        r.p.drainErased();
        const int erased = 16 - onIn();
        r.p.editSequencer ([] (seq::Sequencer& q) { q.patterns[0].swing = 60; });   // nested in the drag
        r.p.endHistoryEdit();
        r.block (2, r.p.getRootNote(), true);
        r.p.setErase (false);
        r.p.getSequencerUnlocked().stop();
        CHECK (erased > 0, "Erase cleared steps during the drag");
        r.p.undo();
        CHECK (onIn() == 16 - erased && r.p.getSequencer().patterns[0].swing == 50 && std::abs (r.p.getOwnTempo() - 120.0) < 1.0e-6,
               "Undo takes back the drag (the tempo and the swing edit inside it), keeping what Erase cleared during it");
        r.p.undo();
        CHECK (onIn() == 16 && std::abs (r.p.getOwnTempo() - 120.0) < 1.0e-6, "then the erase pass alone");
    }

    std::cout << "\nAn Overdub that records nothing gives the pattern back as it was (Phase 1.1O)\n";
    for (const int page : { 1, 3, 4 })
    {
        const juce::String name (pageName (page));
        auto lengthOf = [page] (const SliceLabProcessor& p)
        {
            const auto& s = p.getSequencer();
            return (page == 4 ? s.drumWork : page == 3 ? s.bassWork : s.trackWork).length;
        };
        auto overdub = [page] (Rig& r)
        {
            juce::String why;
            if (page == 4) { r.p.startDrumRecording(); return r.p.isDrumRecording(); }
            const seq::RecordingSource src { page == 3 ? seq::LaneKind::bass : seq::LaneKind::trackPad,
                                             page == 3 ? 0 : r.p.getTrack (0).uid };
            return r.p.startRecordingTake (why, src) >= 0;
        };
        auto stop = [page] (Rig& r)
        {
            if (page == 4) r.p.stopDrumRecording();
            else r.p.setToolbarPlayback (0, false);
            r.block();
        };
        Rig r;
        r.begin (page);
        r.play();
        r.p.finishRecording();
        r.p.setToolbarPlayback (0, false);
        r.block();
        r.p.getSequencerUnlocked().takeBars = 8;
        const int before = lengthOf (r.p);
        const auto savedMark = r.p.getEditMark();
        CHECK (overdub (r) && lengthOf (r.p) == 2 * before && r.p.getEditMark() != savedMark,
               name + ": Overdub at twice the length grows the pattern, a change at once");
        r.blocks (4);
        stop (r);
        r.service();
        CHECK (lengthOf (r.p) == before && r.p.getEditMark() == savedMark, name + ": stopped with nothing recorded: back as it was, unchanged");

        overdub (r);
        const bool oldClick = r.p.getSequencer().clickWhileRecording.load();
        r.p.editSequencer ([] (seq::Sequencer& sq) { sq.clickWhileRecording = ! sq.clickWhileRecording.load(); });
        stop (r);
        r.service();
        CHECK (lengthOf (r.p) == before && r.p.getSequencer().clickWhileRecording.load() != oldClick,
               name + ": changing Click during an empty pass keeps the setting and restores the length");
        r.p.undo();
        CHECK (lengthOf (r.p) == before && r.p.getEditMark() == savedMark && r.p.getSequencer().clickWhileRecording.load() == oldClick,
               name + ": undoing Click after an empty pass leaves no extra steps");

        // saved while the empty Overdub ran: the save holds the longer pattern, so going back is a change
        overdub (r);
        const auto during = r.save();
        const auto duringMark = r.p.getEditMark();
        stop (r);
        r.service();
        CHECK (lengthOf (r.p) == before && r.p.getEditMark() != duringMark, name + ": saved during it: back as it was, and not the saved state");

        // a note recorded: the longer pattern stays; Undo goes back to the pattern and the mark before
        const auto preMark = r.p.getEditMark();
        overdub (r);
        r.blocks (210);
        r.play (1);
        r.service();
        stop (r);
        r.service();
        CHECK (lengthOf (r.p) == 2 * before, name + ": a note recorded: the pattern keeps its new length");
        r.p.undo();
        CHECK (lengthOf (r.p) == before && r.p.getEditMark() == preMark, name + ": Undo: the length and the mark from before the Overdub");
    }

    std::cout << "\nThe audio input's take starts and ends in step with the audio thread (Phase 1.1P)\n";
    {
        juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Standalone;   // the interface's inputs record
        Rig r;
        r.p.sampler.thresholdDb = -20.0f;
        const auto serial = r.p.getTakeSerial();
        r.p.armRecording();
        CHECK (r.p.getTakeSerial() != serial, "arming starts a new take serial");
        CHECK (r.p.disarmIfNotStarted() && r.p.getRecState() == SliceLabProcessor::RecState::idle, "an armed take that hasn't started disarms");
        CHECK (r.p.disarmIfNotStarted(), "nothing armed: nothing to stop");
        r.p.armRecording();
        juce::MidiBuffer none;
        for (int i = 0; i < 512; ++i) { r.io.setSample (0, i, 0.5f); r.io.setSample (1, i, 0.5f); }
        r.p.processBlock (r.io, none);
        const int captured = r.p.getRecLength();
        CHECK (captured > 0 && ! r.p.disarmIfNotStarted() && r.p.getRecState() == SliceLabProcessor::RecState::recording,
               "once the threshold is crossed, disarming refuses: the take is recording");
        r.p.endTakeNow();   // no audio block afterwards: works with the device stopped
        CHECK (r.p.getRecState() == SliceLabProcessor::RecState::done && r.p.getRecLength() == captured,
               "ending the take now: waiting for Keep or Discard, with every sample recorded, no audio block needed");
        r.p.processBlock (r.io, none);
        CHECK (r.p.getRecLength() == captured, "the audio thread adds nothing after it ended");
        juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
    }
}
