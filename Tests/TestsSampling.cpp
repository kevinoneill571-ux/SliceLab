#include "TestCommon.h"

// The sample library and MPC-style sampling
void testSampling()
{
    std::cout << "Sample library\n";
    {
        // three tones written to disk, as if picked with Add samples
        auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("slicelab_lib_test");
        dir.deleteRecursively();
        dir.createDirectory();
        auto writeTone = [&] (const juce::String& name, double freq, double seconds)
        {
            auto f = dir.getChildFile (name);
            auto buf = makeSine (freq, (int) (seconds * SR));
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (f);
            auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (SR).withNumChannels (1).withBitsPerSample (24));
            w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
            return f;
        };
        juce::Array<juce::File> files { writeTone ("Low 90 Am.wav", 220.0, 4.0), writeTone ("Mid.wav", 330.0, 3.0),
                                        writeTone ("High.wav", 440.0, 2.0) };

        SliceLabProcessor lp;
        lp.prepareToPlay (SR, 512);
        juce::AudioBuffer<float> out (2, 512);
        auto run = [&] (juce::MidiBuffer m, int blocks, juce::AudioBuffer<float>* capture = nullptr)
        {
            for (int b = 0; b < blocks; ++b)
            {
                lp.processBlock (out, m);
                m.clear();
                if (capture != nullptr)
                {
                    const int at = capture->getNumSamples();
                    capture->setSize (1, at + 512, true);
                    capture->copyFrom (0, at, out, 0, 0, 512);
                }
            }
        };

        CHECK (lp.getNumLibraryPrograms() == 1 && ! lp.getProgramInfo (0).hasAudio, "starts with one empty program");

        juce::StringArray errs;
        const int added = lp.addProgramsFromFiles (files, errs);
        CHECK (added == 3 && errs.isEmpty() && lp.getNumLibraryPrograms() == 3,
               "Add samples: 3 files -> 3 programs (the first fills the empty one)");
        CHECK (lp.getCurrentProgramIndex() == 0, "shows the first sample added");
        CHECK (lp.getProgramInfo (0).name == "Low 90 Am" && lp.getProgramInfo (2).name == "High",
               "programs are named after their files");
        CHECK (lp.getProgramInfo (0).key == makeKey (9, true) && std::abs (lp.getProgramInfo (0).bpm - 90.0) < 0.01,
               "each program has its own key and BPM");

        ChopSettings r8; r8.mode = ChopMode::regions; r8.regions = 8; r8.snapToZero = false;
        lp.chop (r8);
        lp.setSemitones (3);
        lp.waitForRender (10000);
        lp.selectProgram (1);
        CHECK (lp.getData().numSamples() == (int) (3.0 * SR) && lp.getTune().semitones == 0,
               "switching shows the other sample, with its own pitch");
        ChopSettings r4 = r8; r4.regions = 4;
        lp.chop (r4);
        CHECK (lp.getProgramInfo (0).chops == 8 && lp.getProgramInfo (1).chops == 4, "each program keeps its own chops");

        // MIDI plays the program on screen
        {
            juce::AudioBuffer<float> cap (1, 0);
            juce::MidiBuffer m; m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0);
            run (m, 20, &cap);
            const double f = medianFreq (cap, 2000, cap.getNumSamples() - 1000);
            CHECK (std::abs (f - 330.0) < 3.0, "MIDI note plays the program on screen (" + juce::String (f, 1).toStdString() + " Hz)");
            run ({}, 400);
        }

        lp.selectProgram (0);
        CHECK (lp.getProgramInfo (0).chops == 8 && lp.chopSettings.regions == 8 && lp.getTune().semitones == 3,
               "coming back restores its chops, chop settings and pitch");
        CHECK (lp.canUndo(), "and its undo history");
        CHECK (! lp.isRenderPending() || lp.waitForRender (10000), "its pitch render is ready");

        // a note from the old program rings out after a switch
        {
            juce::MidiBuffer m; m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0);
            run (m, 4);
            lp.selectProgram (2);
            juce::AudioBuffer<float> cap (1, 0);
            run ({}, 20, &cap);
            const double f = medianFreq (cap, 500, cap.getNumSamples() - 500);
            const double expected = 220.0 * std::pow (2.0, 3.0 / 12.0);
            CHECK (cap.getMagnitude (0, 0, cap.getNumSamples()) > 0.1 && std::abs (f - expected) < 4.0,
                   "a note still playing keeps playing the old program after a switch ("
                       + juce::String (f, 1).toStdString() + " Hz)");
            run ({}, 600);
        }

        // MIDI program change
        {
            juce::MidiBuffer m; m.addEvent (juce::MidiMessage::programChange (1, 1), 0);
            run (m, 1);
            lp.applyPendingProgramChange();
            CHECK (lp.getCurrentProgramIndex() == 1, "MIDI program change 2 shows program 2");
            juce::MidiBuffer bad; bad.addEvent (juce::MidiMessage::programChange (1, 50), 0);
            run (bad, 1);
            lp.applyPendingProgramChange();
            CHECK (lp.getCurrentProgramIndex() == 1, "a program change past the end is ignored");
        }

        // duplicate, rename, delete
        const int dup = lp.duplicateProgram (1);
        CHECK (dup == 2 && lp.getNumLibraryPrograms() == 4 && lp.getProgramInfo (2).name == "Mid copy"
                   && lp.getProgramInfo (2).chops == 4 && lp.getCurrentProgramIndex() == 2,
               "Duplicate copies the program right after it and shows the copy");
        lp.renameProgram (2, "  Mid chops  ");
        CHECK (lp.getProgramInfo (2).name == "Mid chops", "Rename");
        lp.deleteProgram (2);
        CHECK (lp.getNumLibraryPrograms() == 3 && lp.getCurrentProgramIndex() == 1 && lp.getProgramInfo (1).name == "Mid",
               "Delete removes it and shows the one before");

        // saved in the Live set
        lp.selectProgram (2);
        juce::MemoryBlock state;
        lp.getStateInformation (state);
        {
            SliceLabProcessor rp;
            rp.setStateInformation (state.getData(), (int) state.getSize());
            CHECK (rp.getNumLibraryPrograms() == 3 && rp.getCurrentProgramIndex() == 2,
                   "Live set: all programs come back, on the same program");
            CHECK (rp.getProgramInfo (0).chops == 8 && rp.getProgramInfo (1).chops == 4
                       && rp.getProgramInfo (0).name == "Low 90 Am" && rp.getData().numSamples() == (int) (2.0 * SR),
                   "Live set: each program's sample, chops and name");
            rp.selectProgram (0);
            CHECK (rp.getTune().semitones == 3 && rp.chopSettings.regions == 8 && rp.getData().numSamples() == (int) (4.0 * SR),
                   "Live set: each program's pitch and chop settings");
            CHECK (rp.waitForRender (10000) && rp.isTuneActive(), "Live set: its pitch is rendered when shown");
        }
        {
            // sets saved before the library existed load as one program
            auto tree = juce::ValueTree::readFromData (state.getData(), state.getSize());
            tree.removeChild (tree.getChildWithName ("LIBRARY"), nullptr);
            juce::MemoryBlock old;
            { juce::MemoryOutputStream mos (old, false); tree.writeToStream (mos); }
            SliceLabProcessor op;
            op.setStateInformation (old.getData(), (int) old.getSize());
            CHECK (op.getNumLibraryPrograms() == 1 && op.getProgramInfo (0).name == "High" && op.getData().hasAudio(),
                   "older Live sets load as a one-program library");
        }

        // library files
        {
            auto libFile = dir.getChildFile ("My library.slicelib");
            juce::String err;
            CHECK (lp.saveLibraryToFile (libFile, err) && libFile.getSize() > 1000, "Save library writes a .slicelib file");
            SliceLabProcessor np;
            const int n = np.loadLibraryFromFile (libFile, err);
            CHECK (n == 3 && np.getNumLibraryPrograms() == 3 && np.getProgramInfo (0).chops == 8,
                   "Open library fills a new plugin with the 3 programs");
            const int n2 = np.loadLibraryFromFile (libFile, err);
            CHECK (n2 == 3 && np.getNumLibraryPrograms() == 6, "opening it again adds them after the others");
        }

        // deleting the last program empties it
        {
            SliceLabProcessor one;
            juce::StringArray e2;
            one.addProgramsFromFiles ({ files[1] }, e2);
            one.deleteProgram (0);
            CHECK (one.getNumLibraryPrograms() == 1 && ! one.getData().hasAudio(), "deleting the only program empties it");
        }

        if (auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); snapshotPath.isNotEmpty())
        {
            lp.selectProgram (0);
            std::unique_ptr<juce::AudioProcessorEditor> ed (lp.createEditor());
            ed->setSize (1100, 880);
            auto snap = [&] (const juce::String& suffix)
            {
                const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
                juce::File f (snapshotPath + suffix + ".png");
                f.deleteFile();
                juce::FileOutputStream fos (f);
                juce::PNGImageFormat().writeImageToStream (img, fos);
                std::cout << "  wrote snapshot " << f.getFullPathName() << "\n";
            };
            snap ("_program");
            for (auto* c : ed->getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == "Library")
                {
                    b->setToggleState (true, juce::dontSendNotification);
                    if (b->onClick) b->onClick();
                }
            snap ("_library");
        }
        dir.deleteRecursively();
    }

    std::cout << "MPC sampling: envelope, filter, loop, processes, new programs, recording\n";
    {
        // slice settings survive saving
        {
            Slice a;
            a.holdMs = 120.0f; a.envDecayMs = 800.0f; a.sustain = 0.4f; a.velToLevel = 0.25f;
            a.filter = FilterType::bandPass; a.cutoffHz = 1234.0f; a.resonance = 0.6f;
            a.loopMode = LoopMode::alternating; a.loopOffset = 777; a.xfadeMs = 40.0f; a.xfadeEqualPower = false;
            const auto b = sliceFromTree (sliceToTree (a));
            CHECK (b.holdMs == 120.0f && b.envDecayMs == 800.0f && b.sustain == 0.4f && b.velToLevel == 0.25f
                   && b.filter == FilterType::bandPass && b.cutoffHz == 1234.0f && b.resonance == 0.6f
                   && b.loopMode == LoopMode::alternating && b.loopOffset == 777 && b.xfadeMs == 40.0f && ! b.xfadeEqualPower,
                   "new pad and loop settings save and load");
            const auto c = sliceFromTree (sliceToTree (Slice{}));
            CHECK (c.sustain == 1.0f && c.filter == FilterType::off && c.loopMode == LoopMode::off && c.velToLevel == 1.0f,
                   "older slices load with the original behaviour");
        }

        // a processor with a 2 s 440 Hz tone, one slice
        auto makeToneProcessor = [] (SliceLabProcessor& p, double seconds, double freq)
        {
            p.setPlayConfigDetails (2, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            auto* master = p.apvts.getParameter ("master");   // these tests measure the voice at full level
            master->setValueNotifyingHost (master->convertTo0to1 (0.0f));
            SampleData d;
            d.sampleRate = SR;
            d.audio = makeSine (freq, (int) (seconds * SR));
            return p.addProgramFromAudio (d, "tone");
        };
        auto rms = [] (const juce::AudioBuffer<float>& b) { return b.getRMSLevel (0, 0, b.getNumSamples()); };
        auto play = [] (SliceLabProcessor& p, int blocks, std::function<void (int, juce::MidiBuffer&)> events)
        {
            juce::AudioBuffer<float> out (2, 512), all (2, 512 * blocks);
            for (int k = 0; k < blocks; ++k)
            {
                juce::MidiBuffer m;
                if (events) events (k, m);
                out.clear();
                p.processBlock (out, m);
                for (int c = 0; c < 2; ++c) all.copyFrom (c, k * 512, out, c, 0, 512);
            }
            return all;
        };
        auto blockRms = [] (const juce::AudioBuffer<float>& b, int block) { return b.getRMSLevel (0, block * 512, 512); };

        {
            SliceLabProcessor p;
            CHECK (makeToneProcessor (p, 2.0, 440.0) == 0, "a program can be made from audio");
            CHECK (p.getData().slices.size() == 1 && p.getData().numSamples() == (int) (2.0 * SR), "it holds the whole tone as one slice");

            // sustain: falls to 25 % and stays there while held
            p.setSliceParams (0, [] (Slice& s) { s.mode = TriggerMode::noteOn; s.envDecayMs = 20.0f; s.sustain = 0.25f; });
            auto out = play (p, 60, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            const float early = blockRms (out, 0), later = blockRms (out, 40);
            CHECK (later > 0.2f * early && later < 0.32f * early, "decay falls to the sustain level (" + std::to_string (later / early) + ")");
            play (p, 30, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (1, 36), 0); });

            // hold keeps full level before the decay
            p.setSliceParams (0, [] (Slice& s) { s.holdMs = 300.0f; s.sustain = 0.0f; s.envDecayMs = 10.0f; s.decayMs = 5.0f; });
            out = play (p, 60, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (blockRms (out, 20) > 0.3f && blockRms (out, 40) < 0.001f, "hold keeps full level, then it decays to 0");
            play (p, 10, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (1, 36), 0); });

            // velocity sensitivity off: soft and hard hits are equally loud
            p.setSliceParams (0, [] (Slice& s) { s = Slice { s.start, s.end }; s.velToLevel = 0.0f; });
            const auto soft = play (p, 4, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 0.2f), 0); });
            play (p, 200, nullptr);
            const auto hard = play (p, 4, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (std::abs (rms (soft) - rms (hard)) < 0.01f, "Velocity 0 %: every hit plays at full level");
            play (p, 200, nullptr);

            // filter: a 200 Hz low pass mutes a 5 kHz tone, a high pass lets it through
            SliceLabProcessor f;
            makeToneProcessor (f, 1.0, 5000.0);
            f.setSliceParams (0, [] (Slice& s) { s.filter = FilterType::lowPass; s.cutoffHz = 200.0f; });
            const auto lp = play (f, 8, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            play (f, 100, nullptr);
            f.setSliceParams (0, [] (Slice& s) { s.filter = FilterType::highPass; s.cutoffHz = 200.0f; });
            const auto hp = play (f, 8, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (rms (lp) < 0.1f * rms (hp) && rms (hp) > 0.2f, "low pass at 200 Hz cuts a 5 kHz tone, high pass keeps it");
        }

        // Master: starts at a safe -12 dB, can't boost past 0 dB, Off is silence, and a limiter keeps a loud mix under -1 dBFS
        {
            SliceLabProcessor m;
            auto* master = m.apvts.getParameter ("master");
            CHECK (std::abs (m.apvts.getRawParameterValue ("master")->load() - SliceLabProcessor::kMasterDefaultDb) < 0.01f,
                   "Master starts at -12 dB");
            master->setValueNotifyingHost (1.0f);
            CHECK (std::abs (m.apvts.getRawParameterValue ("master")->load()) < 0.01f, "Master's top is 0 dB: no boost");
            m.setPlayConfigDetails (2, 2, SR, 512);
            m.prepareToPlay (SR, 512);
            SampleData d;
            d.sampleRate = SR;
            d.audio = makeSine (440.0, (int) SR);
            d.audio.applyGain (8.0f);   // a tone far past full scale (+12 dBFS)
            m.addProgramFromAudio (d, "loud");
            const auto loud = play (m, 20, [] (int k, juce::MidiBuffer& mb) { if (k == 0) mb.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (loud.getMagnitude (0, loud.getNumSamples()) <= 0.8913f && rms (loud) > 0.4f,
                   "the limiter keeps a +12 dBFS tone under -1 dBFS (" + std::to_string (loud.getMagnitude (0, loud.getNumSamples())) + ")");
            CHECK (m.takeLimiterGain() < 0.5f && m.takeLimiterGain() == 1.0f,
                   "the screen sees the limiter working (its lowest gain, then it starts again)");
            auto* limit = m.apvts.getParameter ("master_limit");
            CHECK (limit->getValue() >= 0.5f, "the limiter is on by default");
            limit->setValueNotifyingHost (0.0f);
            const auto open = play (m, 20, [] (int k, juce::MidiBuffer& mb) { if (k == 0) mb.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (open.getMagnitude (0, open.getNumSamples()) > 1.5f && m.takeLimiterGain() == 1.0f,
                   "Limiter off: the same tone goes past full scale, unlimited, to compare ("
                   + std::to_string (open.getMagnitude (0, open.getNumSamples())) + ")");
            limit->setValueNotifyingHost (1.0f);
            const auto again = play (m, 20, [] (int k, juce::MidiBuffer& mb) { if (k == 0) mb.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (again.getMagnitude (0, again.getNumSamples()) <= 0.8913f, "and on again, it's held under -1 dBFS");
            master->setValueNotifyingHost (0.0f);
            play (m, 1, nullptr);   // the gain ramps down over one block
            const auto off = play (m, 4, nullptr);
            CHECK (off.getMagnitude (0, off.getNumSamples()) == 0.0f, "Master at the bottom is Off: silence");
        }

        // loops: a 0.1 s slice keeps sounding while the key is held, in every loop mode
        for (auto mode : { LoopMode::forward, LoopMode::reverse, LoopMode::alternating })
        {
            SliceLabProcessor p;
            makeToneProcessor (p, 2.0, 440.0);
            const int len = (int) (0.1 * SR);
            p.applyEdit ([len] (SampleData& d) { d.slices = slicesFromBoundaries ({ len }, d.numSamples()); });
            p.setSliceParams (0, [mode] (Slice& s)
            {
                s.mode = TriggerMode::noteOn; s.loopMode = mode; s.loopOffset = 1000; s.xfadeMs = 10.0f; s.decayMs = 5.0f;
            });
            const auto held = play (p, 100, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            const auto after = play (p, 10, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (1, 36), 0); });
            const char* names[] = { "", "Forward", "Reverse", "Alternating" };
            CHECK (blockRms (held, 95) > 0.2f && blockRms (after, 9) < 0.0001f,
                   std::string (names[(int) mode]) + " loop sustains a 0.1 s slice for 1 s, then stops on release");
        }
        {
            // a One shot slice ignores the loop (it can't be let go)
            SliceLabProcessor p;
            makeToneProcessor (p, 2.0, 440.0);
            p.applyEdit ([] (SampleData& d) { d.slices = slicesFromBoundaries ({ (int) (0.1 * SR) }, d.numSamples()); });
            p.setSliceParams (0, [] (Slice& s) { s.loopMode = LoopMode::forward; });
            const auto out = play (p, 40, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (blockRms (out, 30) == 0.0f, "One shot slices play once even with a loop set");
        }

        // processes
        {
            SampleData d;
            d.sampleRate = SR;
            d.audio.setSize (2, 1000);
            for (int i = 0; i < 1000; ++i) { d.audio.setSample (0, i, 0.8f); d.audio.setSample (1, i, -0.2f); }
            d.slices = slicesFromBoundaries ({}, 1000);
            auto e = d;
            ops::toMono (e, 0, 1000, 2);
            CHECK (std::abs (e.audio.getSample (0, 10) - 0.3f) < 1e-6f && std::abs (e.audio.getSample (1, 10) - 0.3f) < 1e-6f, "Stereo to mono (sum)");
            e = d;
            ops::toMono (e, 0, 1000, 1);
            CHECK (e.audio.getSample (0, 10) == -0.2f, "Stereo to mono (right)");
            e = d;
            for (int i = 0; i < 1000; ++i) e.audio.setSample (0, i, (float) i / 1000.0f - 0.5f);
            ops::bitReduce (e, 0, 1000, 2);
            bool steps = true;
            for (int i = 0; i < 1000; ++i)
            {
                const float v = e.audio.getSample (0, i);
                steps = steps && (v == -0.5f || v == 0.0f || v == 0.5f || v == -1.0f || v == 1.0f);
            }
            CHECK (steps, "Bit reduce to 2 bits leaves only a few levels");
            e = d;
            ops::fadeIn (e, 0, 1000, ops::FadeCurve::linear);
            CHECK (std::abs (e.audio.getSample (0, 500) - 0.4f) < 0.01f && e.audio.getSample (0, 0) == 0.0f, "linear fade in is half way at the middle");
            e = d;
            ops::fadeOut (e, 0, 1000, ops::FadeCurve::exp);
            CHECK (e.audio.getSample (0, 500) < 0.4f * 0.8f && std::abs (e.audio.getSample (0, 999)) < 1e-6f, "exp fade out drops faster than linear");
            CHECK (std::abs (ops::fadeShape (ops::FadeCurve::log, 1.0f) - 1.0f) < 1e-6f && ops::fadeShape (ops::FadeCurve::square, 0.5f) == 0.25f,
                   "fade curves go from 0 to 1");
        }

        // new programs from a range and from slices
        {
            SliceLabProcessor p;
            makeToneProcessor (p, 1.0, 440.0);
            const int n = p.getData().numSamples();
            p.applyEdit ([n] (SampleData& d) { d.slices = slicesFromBoundaries ({ n / 4, n / 2, 3 * n / 4 }, n); });
            p.setSliceParams (2, [] (Slice& s) { s.tuneSemis = 5.0f; });
            const int idx = p.extractToNewProgram (n / 4 - 100, n / 2);
            CHECK (idx == 1 && p.getCurrentProgramIndex() == 1 && p.getData().numSamples() == n / 4 + 100,
                   "Copy to new program makes a program from the range");
            CHECK (p.getData().slices.size() == 2 && p.getData().slices[1].start == 100,
                   "it keeps the chops inside the range (" + std::to_string (p.getData().slices.size()) + ")");
            p.selectProgram (0);
            CHECK (p.getData().numSamples() == n && p.getData().slices.size() == 4, "the original program is unchanged");
            const int made = p.slicesToPrograms();
            CHECK (made == 4 && p.getNumLibraryPrograms() == 6, "Slices to programs makes one program per slice");
            CHECK (p.getCurrentProgramIndex() == 2 && p.getData().numSamples() == n / 4, "and shows the first one");
            p.selectProgram (4);
            CHECK (p.getData().slices[0].tuneSemis == 5.0f && p.getProgramInfo (4).name.endsWith ("3"), "each keeps its slice's pad settings and number");
        }

        // Trim sample (Trim tab): cuts the sample down to the selected slice, in place
        {
            SliceLabProcessor p;
            makeToneProcessor (p, 1.0, 440.0);
            const int n = p.getData().numSamples();
            CHECK (! p.trimToSlice (0), "Trim sample does nothing while the slice covers the whole sample");
            const int a = n / 5, b = 3 * n / 4;
            p.applyEdit ([a, b] (SampleData& d) { d.slices[0].start = a; d.slices[0].end = b; d.slices[0].tuneSemis = 3.0f; });
            const float atA = p.getData().audio.getSample (0, a + 10);
            const int programs = p.getNumLibraryPrograms();
            CHECK (p.trimToSlice (0), "Trim sample trims to the Start and End markers");
            const auto& t = p.getData();
            CHECK (t.numSamples() == b - a && std::abs (t.audio.getSample (0, 10) - atA) < 1e-6f,
                   "the sample now runs from Start to End (" + std::to_string (t.numSamples()) + ")");
            CHECK (t.slices.size() == 1 && t.slices[0].start == 0 && t.slices[0].end == b - a && t.slices[0].tuneSemis == 3.0f
                       && p.getSelectedSlice() == 0,
                   "the slice covers the trimmed sample and keeps its pad settings");
            CHECK (p.getNumLibraryPrograms() == programs, "the trimmed sample replaces the untrimmed one (no new program)");
            p.undo();
            CHECK (p.getData().numSamples() == n, "Undo brings back the untrimmed sample");
        }

        // Pads cut on the Edit page: saved with the program, and a new track starts with it
        {
            SliceLabProcessor p;
            makeToneProcessor (p, 2.0, 220.0);
            const int n = p.getData().numSamples();
            p.applyEdit ([n] (SampleData& d) { d.slices = slicesFromBoundaries ({ n / 4, n / 2, 3 * n / 4 }, n); });
            CHECK (p.getEditorPadsCut() == Track::PadsCut::anyPad, "the Edit page's pads cut Any pad by default");
            auto hit = [&] (int idx)
            {
                juce::AudioBuffer<float> io (2, 512);
                p.uiNoteOn (SliceLabProcessor::kEditorSource, idx, 1.0f);
                for (int k = 0; k < 4; ++k) { juce::MidiBuffer none; p.processBlock (io, none); }
            };
            auto sounding = [&]
            {
                int v = 0;
                for (int i = 0; i < SliceLabProcessor::kMaxVoices; ++i)
                    if (p.voiceSources[(size_t) i].load() == SliceLabProcessor::kEditorSource && p.voicePlayheads[(size_t) i].load() >= 0) ++v;
                return v;
            };
            hit (0); hit (1); hit (2);
            CHECK (sounding() == 1, "Edit page, Any pad: one chop sounds at a time (" + std::to_string (sounding()) + ")");
            p.setEditorPadsCut (Track::PadsCut::samePad);
            hit (0); hit (0);
            CHECK (sounding() == 2, "Edit page, Same pad: a pad stops its own last hit (" + std::to_string (sounding()) + ")");
            p.setEditorPadsCut (Track::PadsCut::off);
            hit (1);
            CHECK (sounding() == 3, "Edit page, Off: hits overlap (" + std::to_string (sounding()) + ")");

            p.setEditorPadsCut (Track::PadsCut::samePad);
            juce::String err;
            CHECK (p.sliceToNewTrack (err) == 0 && p.getTrack (0).padsCut == Track::PadsCut::samePad, "Slice to new track keeps the Edit page's pads cut");
            juce::MemoryBlock state;
            p.getStateInformation (state);
            SliceLabProcessor q;
            q.setStateInformation (state.getData(), (int) state.getSize());
            CHECK (q.getEditorPadsCut() == Track::PadsCut::samePad, "the Edit page's pads cut is saved");
        }

        // Pads cut on tracks: Any pad (the default), Same pad, Off
        {
            SliceLabProcessor p;
            makeToneProcessor (p, 2.0, 220.0);
            const int n = p.getData().numSamples();
            p.applyEdit ([n] (SampleData& d) { d.slices = slicesFromBoundaries ({ n / 4, n / 2, 3 * n / 4 }, n); });
            juce::String err;
            CHECK (p.sliceToNewTrack (err) == 0 && p.getTrack (0).padsCut == Track::PadsCut::anyPad, "a new track's pads cut Any pad");
            const int ch = p.getTrack (0).midiChannel;
            auto hit = [&] (int note)
            {
                juce::AudioBuffer<float> io (2, 512);
                juce::MidiBuffer m;
                m.addEvent (juce::MidiMessage::noteOn (ch, note, 1.0f), 0);
                p.processBlock (io, m);
                for (int k = 0; k < 3; ++k) { juce::MidiBuffer none; p.processBlock (io, none); }   // the cut fades in 5 ms
            };
            auto sounding = [&]
            {
                int v = 0;
                for (int i = 0; i < SliceLabProcessor::kMaxVoices; ++i)
                    if (p.voiceSources[(size_t) i].load() == 0 && p.voicePlayheads[(size_t) i].load() >= 0) ++v;
                return v;
            };
            hit (36); hit (37); hit (38);
            CHECK (sounding() == 1, "Any pad: each hit stops what the track was playing (" + std::to_string (sounding()) + " sounding)");
            p.setTrackPadsCut (0, Track::PadsCut::samePad);
            hit (36); hit (37); hit (37);
            CHECK (sounding() == 3, "Same pad: a pad stops only its own last hit (" + std::to_string (sounding()) + " sounding)");
            p.setTrackPadsCut (0, Track::PadsCut::off);
            hit (37);
            CHECK (sounding() == 4, "Off: hits overlap (" + std::to_string (sounding()) + " sounding)");

            juce::MemoryBlock state;
            p.getStateInformation (state);
            SliceLabProcessor q;
            q.setStateInformation (state.getData(), (int) state.getSize());
            CHECK (q.getNumTracks() == 1 && q.getTrack (0).padsCut == Track::PadsCut::off, "Pads cut is saved with the track");
            CHECK (p.selectedTrackPad == 0, "a new track starts on pad A01 (chop 1)");
            p.selectedTrackPad = 5;
            p.getStateInformation (state);
            SliceLabProcessor r;
            r.setStateInformation (state.getData(), (int) state.getSize());
            CHECK (r.selectedTrackPad == 0, "a set opens with the first pad selected, for Play slice");

            if (auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); snapshotPath.isNotEmpty())
            {
                const int uid = p.getTrack (0).uid;
                p.editSequencer ([uid] (seq::Sequencer& s)
                {
                    auto& a = s.patterns[0];
                    for (int i : { 0, 4, 8, 12 }) a.lanes[1].steps[(size_t) i].on = true;
                    for (int i : { 4, 12 }) a.lanes[3].steps[(size_t) i].on = true;
                    seq::Lane b; b.kind = seq::LaneKind::bass;
                    for (int i : { 0, 3, 6, 10 }) b.steps[(size_t) i].on = true;
                    a.lanes.push_back (b);
                    s.song.rows.push_back ({});
                    s.song.rows.back().blocks.push_back ({ 0, 0, 4 });
                    auto& c = s.patterns[2];
                    seq::Lane t; t.kind = seq::LaneKind::trackPad; t.trackUid = uid;
                    for (int i : { 0, 3, 6, 9, 12, 14, 15 }) t.steps[(size_t) i].on = true;
                    c.lanes.push_back (t);
                    auto& d = s.patterns[3];
                    d.length = 32;
                    for (int i = 0; i < 32; i += 2) d.lanes[2].steps[(size_t) i].on = true;
                    seq::Lane t2 = t; t2.index = 1;
                    d.lanes.push_back (t2);
                    auto& e = s.patterns[4];
                    e.length = 128;
                    for (int i = 0; i < 128; i += 4) e.lanes[1].steps[(size_t) i].on = true;
                    s.takeBars = 8;
                    s.countInBars = 2;
                    s.startTake (2);   // counting in: Rec shows the beats left
                });
                auto snap = [&] (int page, const juce::String& suffix)
                {
                    p.viewMode = page;
                    std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
                    ed->setSize (1100, 880);
                    const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
                    juce::File f (snapshotPath + suffix + ".png");
                    f.deleteFile();
                    juce::FileOutputStream fos (f);
                    juce::PNGImageFormat().writeImageToStream (img, fos);
                    std::cout << "  wrote snapshot " << f.getFullPathName() << "\n";
                };
                snap (SliceLabProcessor::kSeqPage, "_seq");
                snap (1, "_tracks_rec");
                snap (4, "_drums_rec");
                p.editSequencer ([] (seq::Sequencer& s) { s.stopTake(); s.setInternalPlay (false); s.current = 4; });
                snap (5, "_seq_long");
                // a 64-step pattern with pages 1-16 and 33-48 on: two rows of steps, stacked
                p.editSequencer ([] (seq::Sequencer& s)
                {
                    s.patterns[5] = s.patterns[4];
                    s.patterns[5].length = 64;
                    for (auto& l : s.patterns[5].lanes)
                        for (int i = 0; i < 64; ++i) l.steps[(size_t) i].on = (i % 4 == 0) || i == 34 || i == 39;
                    s.current = 5;
                });
                auto snapPages = [&] (int page, const juce::String& suffix)
                {
                    p.viewMode = page;
                    std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
                    ed->setSize (1100, 880);
                    std::function<void (juce::Component&)> click = [&] (juce::Component& c)
                    {
                        if (auto* b = dynamic_cast<juce::TextButton*> (&c); b != nullptr && b->getButtonText() == "33-48" && b->onClick)
                            b->onClick();
                        for (auto* ch : c.getChildren()) click (*ch);
                    };
                    click (*ed);
                    const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
                    juce::File f (snapshotPath + suffix + ".png");
                    f.deleteFile();
                    juce::FileOutputStream fos (f);
                    juce::PNGImageFormat().writeImageToStream (img, fos);
                    std::cout << "  wrote snapshot " << f.getFullPathName() << "\n";
                };
                snapPages (4, "_drums_pages");
                snapPages (5, "_seq_pages");
            }
        }

        // Patterns page: parts of a pattern, deleting a part or a whole pattern
        {
            seq::Sequencer s;
            auto& pat = s.patterns[2];
            pat.lanes[1].steps[0].on = pat.lanes[1].steps[4].on = true;          // a drum
            seq::Lane tl; tl.kind = seq::LaneKind::trackPad; tl.index = 0; tl.trackUid = 7;
            tl.steps[2].on = tl.steps[6].on = tl.steps[10].on = true;
            pat.lanes.push_back (tl);
            CHECK (seq::partsOf (s.patterns[0]).empty(), "a new pattern has no parts");
            auto parts = seq::partsOf (pat);
            CHECK (parts.size() == 2 && parts[0].kind == seq::RowKind::drums && parts[0].hits == 2
                       && parts[1].kind == seq::RowKind::track && parts[1].trackUid == 7 && parts[1].hits == 3,
                   "a pattern's parts: drums (2 hits) and the track (3 hits)");
            const auto steps = seq::stepsWithHits (pat);
            CHECK (steps.size() == 16 && steps[0] && steps[2] && ! steps[1], "the step strip shows where the hits are");
            pat.lanes.back().length = 32;
            pat.length = 32;
            parts = seq::partsOf (pat);
            CHECK (parts[0].steps == 32 && seq::barsText (parts[0].steps * seq::stepBeats (pat.stepSize) / 4.0) == "2 bars"
                       && seq::barsText (1.0) == "1 bar" && seq::barsText (0.75) == "0.75 bar",
                   "parts show their length in bars (2 bars, 1 bar, 0.75 bar)");
            pat.lanes.back().length = 0;
            pat.length = 16;

            seq::SongRow drums; drums.kind = seq::RowKind::drums; drums.blocks.push_back ({ 2, 0, 2 });
            seq::SongRow track; track.kind = seq::RowKind::track; track.trackUid = 7; track.blocks.push_back ({ 2, 0, 2 });
            s.song.rows = { drums, track };
            CHECK (s.patternInSong (2) && ! s.patternInSong (0), "it knows which patterns the song uses");
            s.deletePart (2, seq::RowKind::track, 7);
            parts = seq::partsOf (pat);
            CHECK (parts.size() == 1 && parts[0].kind == seq::RowKind::drums && s.song.rows[1].blocks.empty() && s.song.rows[0].blocks.size() == 1,
                   "deleting a part keeps the rest, and takes only that row's blocks off the Grid");
            s.deletePattern (2);
            CHECK (seq::partsOf (s.patterns[2]).empty() && ! s.patternInSong (2) && s.patterns[2].lanes.size() == seq::Sequencer::defaultLanes().size(),
                   "deleting a pattern clears it and takes it off the Grid");
        }

        // Open a pattern on its instrument's page (a Grid block's double-click).
        {
            SliceLabProcessor p;
            juce::String error;
            SampleData sample;
            sample.sampleRate = SR;
            sample.audio = makeDrumLoop ({ 0 }, 8192);
            sample.slices = slicesFromBoundaries ({ 0 }, sample.numSamples());
            p.addProgramFromAudio (std::move (sample), "Pattern navigation");
            CHECK (p.sliceToNewTrack (error) == 0 && p.sliceToNewTrack (error) == 1,
                   "created two tracks for pattern navigation");
            if (p.getNumTracks() == 2)
            {
                const int trackUid = p.getTrack (1).uid;
                p.editSequencer ([trackUid] (seq::Sequencer& s)
                {
                    const auto addPart = [&s] (int pattern, seq::LaneKind kind, int uid = 0)
                    {
                        seq::Lane lane;
                        lane.kind = kind;
                        lane.trackUid = uid;
                        lane.steps[0].on = true;
                        s.patterns[(size_t) pattern].lanes.push_back (lane);
                    };
                    addPart (0, seq::LaneKind::bass);
                    addPart (1, seq::LaneKind::chop);
                    addPart (2, seq::LaneKind::trackPad, trackUid);
                }, false);

                p.currentTrack = 0;
                p.viewMode = SliceLabProcessor::kGridPage;
                std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
                auto* sle = dynamic_cast<SliceLabEditor*> (editor.get());
                CHECK (sle != nullptr, "the editor opens patterns");
                if (sle != nullptr)
                {
                    // as a double-click on a Grid block does
                    sle->openPatternPage (0);
                    CHECK (p.viewMode == SliceLabProcessor::kBassPage && p.getSequencer().bassWorkFrom.load() == 0,
                           "opening a bass pattern shows it on Bass");
                    sle->openPatternPage (1);
                    CHECK (p.viewMode == SliceLabProcessor::kSeqPage && p.getSequencer().current == 1,
                           "opening a chop pattern shows it on the Seq page");
                    sle->openPatternPage (2);
                    CHECK (p.viewMode == 1 && p.getSequencer().trackWorkFrom.load() == 2 && p.currentTrack == 1
                           && ! seq::partsOf (p.getSequencer().trackWork).empty(),
                           "opening a track-pad pattern shows it on its own track's Tracks page");
                    p.viewMode = SliceLabProcessor::kPatternsPage;   // a set saved on the old Patterns page
                    juce::MemoryBlock state;
                    p.getStateInformation (state);
                    SliceLabProcessor reopened;
                    reopened.setStateInformation (state.getData(), (int) state.getSize());
                    CHECK (reopened.viewMode == SliceLabProcessor::kSeqPage, "a set saved on the old Patterns page opens on the Seq page");
                }
            }
        }

        // Drums page edits go to its working pattern, which plays on its own; Rec saves it as a new pattern.
        {
            SliceLabProcessor p;
            p.viewMode = SliceLabProcessor::kDrumPage;
            p.editSequencer ([] (seq::Sequencer& s)
            {
                seq::Lane chop;
                chop.kind = seq::LaneKind::chop;
                chop.steps[0].on = true;
                s.pattern().lanes.push_back (chop);
            }, false);
            std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
            DrumView* drums = nullptr;
            for (auto* child : editor->getChildren())
                if ((drums = dynamic_cast<DrumView*> (child)) != nullptr) break;
            StepCells* steps = nullptr;
            if (drums)
                for (auto* child : drums->getChildren())
                    if ((steps = dynamic_cast<StepCells*> (child)) != nullptr) break;
            CHECK (steps != nullptr, "the Drums page exposes editable steps");
            if (steps)
            {
                const auto clickFirstStep = [steps]
                {
                    const juce::Point<float> point { 10.0f, 12.0f };
                    const auto time = juce::Time::getCurrentTime();
                    const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(), point,
                                                  juce::ModifierKeys::leftButtonModifier, {}, {}, {}, {}, {},
                                                  steps, steps, time, point, time, 1, false);
                    steps->mouseDown (event);
                    steps->mouseUp (event);
                };
                clickFirstStep(); // Kick
                drums->selectColumn (1 + DrumSynth::closedHat);
                clickFirstStep();
                auto& s = p.getSequencerUnlocked();
                const auto sampleParts = seq::partsOf (s.patterns[0]);
                const auto drumParts = seq::partsOf (s.drumWork);
                CHECK (s.drumWorkMode.load() && sampleParts.size() == 1 && sampleParts.front().kind == seq::RowKind::chops
                       && drumParts.size() == 1 && drumParts.front().kind == seq::RowKind::drums && drumParts.front().hits == 2,
                       "kick and hat edits go to the working pattern and leave the sample pattern intact");
                s.setInternalPlay (true);
                seq::Event events[32];
                const int count = s.process (512, SR, 120, false, 0, events, 32);
                bool live = count == 2;
                for (int i = 0; i < count; ++i) live = live && events[i].pattern == s.drumWorkIndex();
                CHECK (live && ! s.isLayered (0), "the working pattern plays on its own, with the live knobs");

                const int drum = s.drumWorkFrom.load();
                CHECK (drum == 1 && seq::partsOf (s.patterns[1]).size() == 1 && seq::partsOf (s.patterns[1]).front().hits == 2,
                       "the Drums page's beat is kept as a pattern of its own, in the first free slot");
                p.editSequencer ([drum] (seq::Sequencer& sq)
                {
                    for (auto& row : sq.song.rows)
                        if (row.kind == seq::RowKind::drums || row.kind == seq::RowKind::chops)
                            row.blocks.push_back ({ row.kind == seq::RowKind::drums ? drum : 0, 0, 1 });
                }, false);
                const auto stems = stems::songStems (p, false);
                CHECK (stems.size() == 2 && std::find (stems.begin(), stems.end(), SliceLabProcessor::stemDrums) != stems.end()
                       && std::find (stems.begin(), stems.end(), SliceLabProcessor::stemSampler) != stems.end(),
                       "the Grid arrangement exports independent drum and sample stems");
            }
        }

        // The Drums page with a controller: knobs that stay put from voice to voice, the selected voice's
        // buttons, and Step mode, where the pads program the selected voice's steps.
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            p.viewMode = SliceLabProcessor::kDrumPage;
            std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
            DrumView* drums = nullptr;
            for (auto* child : editor->getChildren())
                if ((drums = dynamic_cast<DrumView*> (child)) != nullptr) break;
            CHECK (drums != nullptr, "the editor has a Drums page");
            if (drums)
            {
                const auto id = [] (int v, const char* control) { return "drum_" + DrumSynth::voiceId (v) + "_" + control; };
                drums->selectColumn (1 + DrumSynth::snare);
                CHECK (drums->knobParamFor (0) == id (DrumSynth::snare, "level") && drums->knobParamFor (1) == id (DrumSynth::snare, "tune")
                       && drums->knobParamFor (4) == "drum_sd_snappy",
                       "the snare's Level, Tune and Snappy are on knob slots 0, 1 and 4");
                drums->selectColumn (1 + DrumSynth::kick);
                CHECK (drums->knobParamFor (0) == id (DrumSynth::kick, "level") && drums->knobParamFor (4).isEmpty(),
                       "the kick has Level in slot 0 and nothing in slot 4");
                CHECK (drums->channelButtonState ("send") == 0 && drums->pressChannelButton ("send")
                       && drums->channelButtonState ("send") == 1, "Send switches the selected voice's send");
                drums->selectColumn (1 + DrumSynth::lowTom);
                CHECK (drums->channelButtonState ("alt") == 0 && drums->pressChannelButton ("alt")
                       && drums->channelButtonState ("alt") == 1, "Alt switches the low tom to its second sound");
                drums->selectColumn (0);
                CHECK (drums->channelButtonState ("solo") == -1 && drums->channelButtonState ("send") == -1
                       && drums->knobParamFor (4) == "drum_volume", "Accent has no Solo or Send; its Volume is slot 4");

                // Step mode: pad 3 is step 3 of the selected voice; bank B's pad 1 is step 17, and makes the pattern 32 long
                drums->selectColumn (1 + DrumSynth::snare);
                drums->setStepMode (true);
                auto padHit = [&] (int pad)
                {
                    juce::AudioBuffer<float> buf (2, 512);
                    juce::MidiBuffer midi;
                    midi.addEvent (juce::MidiMessage::noteOn (1, p.getRootNote() + pad, (juce::uint8) 100), 0);
                    p.processBlock (buf, midi);
                    drums->tick();
                };
                const auto snareStep = [&] (int step)
                {
                    const auto& pat = p.getSequencerUnlocked().pattern();
                    const int li = seq_ui::findDrumLane (pat, DrumSynth::snare);
                    return li >= 0 && pat.lanes[(size_t) li].steps[(size_t) step].on;
                };
                padHit (2);
                CHECK (snareStep (2) && p.getSequencerUnlocked().pattern().length == 64, "in Step mode pad 3 puts a snare on step 3 (of a new 4-bar pattern)");
                CHECK (drums->channelButtonState ("mute") == 0 && drums->pressChannelButton ("mute")
                       && drums->channelButtonState ("mute") == 1, "Mute mutes the selected voice's lane");
                p.padBank = 1;
                padHit (0);
                CHECK (snareStep (16) && p.getSequencerUnlocked().pattern().length == 64 && drums->getStepView() == 0,
                       "bank B's pad 1 is step 17");
                padHit (2);
                padHit (2);
                CHECK (! snareStep (18), "a second press takes the step off again");
                drums->setStepMode (false);
                p.padBank = 0;
                padHit (5);
                CHECK (! snareStep (5), "out of Step mode the pads play the voices again");

                // the step rows: 8 bars at a time, the bars past the pattern's end greyed out; a step
                // turned on there makes the pattern long enough to reach it, repeating what it has
                StepCells* cells = nullptr;
                for (auto* child : drums->getChildren())
                    if ((cells = dynamic_cast<StepCells*> (child)) != nullptr) break;
                auto* ed = dynamic_cast<SliceLabEditor*> (editor.get());
                const auto viewButton = [drums] (const juce::String& text) -> juce::Button*
                {
                    for (auto* child : drums->getChildren())
                        if (auto* b = dynamic_cast<juce::Button*> (child); b != nullptr && b->isVisible() && b->getButtonText() == text) return b;
                    return nullptr;
                };
                auto* bars9 = viewButton ("Bars 9-16");
                CHECK (drums->getBarsPerView() == 8 && cells != nullptr && cells->pages == (std::vector<int> { 0, 1, 2, 3, 4, 5, 6, 7 })
                       && cells->stepOf (16 * 5) == 80 && bars9 != nullptr && bars9->isVisible(),
                       "the Drums page shows bars 1-8 at once, with a button for 9-16");
                const auto drumSnap = [&] (const juce::String& suffix)
                {
                    const auto path = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {});
                    if (path.isEmpty()) return;
                    editor->setSize (1400, 900);
                    drums->refresh();
                    const auto img = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
                    juce::File f (path + suffix + ".png");
                    f.deleteFile();
                    juce::FileOutputStream fos (f);
                    juce::PNGImageFormat().writeImageToStream (img, fos);
                    std::cout << "  wrote snapshot " << f.getFullPathName() << "\n";
                };
                if (cells != nullptr)
                {
                    const auto& pat = p.getSequencerUnlocked().pattern();
                    drumSnap ("-drums-4of8");
                    cells->toggleStep (16 * 5);   // bar 6 of a 4-bar pattern (snare on step 3)
                    CHECK (pat.length == 128 && snareStep (16 * 5) && snareStep (64 + 2),
                           "a step in greyed-out bar 6 makes the 4-bar pattern 8 bars, repeating its first 4");
                    if (bars9 != nullptr) bars9->onClick();
                    CHECK (drums->getStepView() == 1 && cells->stepOf (0) == 128, "one press shows bars 9-16");
                    cells->toggleStep (128 + 16 * 4);   // bar 13
                    CHECK (pat.length == 256 && snareStep (128 + 2), "a step in bar 13 makes it 16 bars");

                    // Pad steps as on the Seq page: the first bar on show, bracketed; bank keys and the
                    // view buttons move it, and the bracket with it
                    drums->showStepView (0);
                    p.padBank = 2;
                    drums->setStepMode (true);
                    drums->tick();
                    CHECK (drums->getPadBar() == 0 && cells->padPage == 0,
                           "Pad steps on: the pads program the first bar on show, bracketed (not the pad bank's bar 3)");
                    p.padBank = 4;
                    drums->tick();
                    CHECK (drums->getPadBar() == 4 && cells->padPage == 4, "bank E: bar 5, bracketed");
                    if (bars9 != nullptr) bars9->onClick();
                    CHECK (drums->getPadBar() == 8 && cells->padPage == 8 && cells->stepOf (0) == 128,
                           "Bars 9-16 on screen: the pads go with it, to bar 9");
                    const bool bar9Before = snareStep (129), bar1Before = snareStep (1);
                    padHit (1);
                    CHECK (snareStep (129) != bar9Before && snareStep (1) == bar1Before, "pad 2 is then step 130, not step 2");
                    drums->setStepMode (false);
                    CHECK (cells->padPage == -1, "Pad steps off: no bracket");
                    p.padBank = 0;
                    drums->showStepView (0);
                }
                // SliceBox's touch layout: one bar of big steps at a time, picked with the bar pager (as on the Bass page)
                if (ed != nullptr)
                {
                    ed->setTouchLayout (true);
                    drumSnap ("-drums-touch");
                    auto& pager = drums->getBarPager();
                    CHECK (drums->getBarsPerView() == 1 && cells != nullptr && cells->pages.size() == 1 && pager.isVisible()
                           && viewButton ("Bars 1-4") == nullptr && viewButton ("Bars 1-8") == nullptr,
                           "the touch layout shows one bar at a time, with the bar pager in place of the page buttons");
                    CHECK (cells != nullptr && cells->getHeight() >= 70, "its steps are tall enough for a finger");
                    drums->showStepView (0);
                    pager.next.onClick();
                    CHECK (drums->getStepView() == 1 && cells != nullptr && cells->stepOf (0) == 16 && pager.getBar() == 1
                           && pager.label.getButtonText() == "Bar 2 of 16", "▶ shows the next bar");
                    pager.prev.onClick();
                    CHECK (drums->getStepView() == 0, "◀ the one before");
                    pager.follow.setToggleState (true, juce::dontSendNotification);
                    CHECK (pager.followBar (16 * 5 + 3, 256) == 5 && pager.followBar (3, 256) == -1,
                           "Follow shows the bar playing");
                    pager.follow.setToggleState (false, juce::dontSendNotification);
                    CHECK (pager.followBar (16 * 5 + 3, 256) == -1, "without Follow the bar stays");
                    drums->setStepMode (true);
                    drums->tick();
                    CHECK (drums->getStepView() == 0 && drums->getPadBar() == 0, "in the touch layout Step mode programs the bar on show");
                    p.padBank = 2;
                    drums->tick();
                    CHECK (drums->getStepView() == 2 && drums->getPadBar() == 2, "pad bank C: bar 3, the bank's steps, on show");
                    pager.next.onClick();
                    CHECK (drums->getPadBar() == 3, "the bar pager moves the pads to the bar it shows");
                    // all 16 bars from the pads: bank keys (movePadBar) step past bank H's bar 8
                    drums->movePadBar (12);
                    CHECK (drums->getPadBar() == 15 && drums->getStepView() == 15, "bar 16 on show");
                    drums->stepPad (0);
                    CHECK (p.getSequencerUnlocked().pattern().length == 256 && snareStep (240),
                           "pad 1 in bar 16 is step 241 of a 16-bar pattern");
                    drums->movePadBar (5);
                    CHECK (drums->getPadBar() == 15, "no bar past 16");
                    drums->setStepMode (false);
                    p.padBank = 0;
                    ed->setTouchLayout (false);
                    CHECK (! pager.isVisible() && viewButton ("Bars 1-8") != nullptr, "the plugin keeps its page buttons");
                    CHECK (drums->getBarsPerView() == 8, "and back to 8 in the plugin");
                }
            }
        }

        // The Drums page's Rec records the pads into the working pattern as it loops: from a stop it
        // counts in (with the click), then each pad lands on the nearest step; Rec again stops it.
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (0, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            p.setOwnTempo (120.0);
            p.viewMode = SliceLabProcessor::kDrumPage;
            p.setDrumWorkMode (true);
            auto& sq = p.getSequencerUnlocked();
            CHECK (sq.drumWork.length == 64, "a new Drums page pattern is 4 bars");
            {
                // Rec takes the Rec menu's take length: an empty pattern 8 bars, a Grid loop or not
                p.editSequencer ([] (seq::Sequencer& s) { s.song.loop = true; s.song.loopStart = 0; s.song.loopEnd = 1; }, false);
                sq.takeBars = 8;
                p.recordNewDrumPattern();
                CHECK (sq.drumWork.length == 128, "Rec with an 8-bar take length makes the Drums page pattern 8 bars (the 2-bar Grid loop doesn't matter)");
                p.stopDrumRecording();
                sq.setInternalPlay (false);
                p.undo();
                p.editSequencer ([] (seq::Sequencer& s) { s.song.loop = false; s.drumWork.length = 16; }, false);
                sq.takeBars = 1;
            }
            sq.countInBars = 1;
            juce::AudioBuffer<float> buf (2, 512);
            auto block = [&] (int note = -1, int velocity = 100, int offset = 0)
            {
                juce::MidiBuffer midi;
                if (note >= 0) midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity), offset);
                p.processBlock (buf, midi);
            };
            const int snarePad = p.getRootNote() + DrumSynth::snare;
            const auto workStep = [&] (int voice, int step)
            {
                p.drainDrumRecording();
                const auto& pat = sq.drumWork;
                const int li = seq_ui::findDrumLane (pat, voice);
                return li >= 0 && pat.lanes[(size_t) li].steps[(size_t) step].on;
            };
            p.startDrumRecording();
            CHECK (p.isDrumRecording() && sq.isInternalPlay(), "Rec on the Drums page from a stop starts the loop, recording");
            block();
            const seq::Click* clicks = nullptr;
            const bool clicked = sq.getClicks (clicks) > 0 && clicks[0].downbeat;
            block (snarePad);   // still counting in (a bar of 4 beats is ~86 blocks at 120 BPM)
            CHECK (clicked && ! workStep (DrumSynth::snare, 0) && ! workStep (DrumSynth::snare, 15),
                   "it counts in with the click, and pads in the count-in aren't recorded");
            // play to the loop's step 5 (beat 1: 16th steps, 4 a beat), then hit the snare
            const double samplesPerBeat = SR * 60.0 / 120.0;
            const int toStep4 = (int) std::ceil ((4.0 * samplesPerBeat + 1.0 * samplesPerBeat) / 512.0) - 2;
            for (int i = 0; i < toStep4; ++i) block();
            block (snarePad, 120);
            const int stepNow = sq.getStep() % 16;   // the step at the start of the block the hit was in
            CHECK (stepNow >= 0 && (workStep (DrumSynth::snare, stepNow) || workStep (DrumSynth::snare, (stepNow + 1) % 16)),
                   "a pad hit while it loops lands on the nearest step (" + std::to_string (stepNow) + ")");
            const auto& pat = sq.drumWork;
            const int accent = seq_ui::findAccentLane (pat);
            CHECK (accent >= 0 && (pat.lanes[(size_t) accent].steps[(size_t) stepNow].on || pat.lanes[(size_t) accent].steps[(size_t) ((stepNow + 1) % 16)].on),
                   "a hard hit (velocity 110 or more) is accented");
            p.stopDrumRecording();
            CHECK (! p.isDrumRecording() && sq.isRunning(), "Rec again stops recording; the loop keeps playing");
            block (p.getRootNote() + DrumSynth::kick);
            bool anyKick = false;
            for (int st = 0; st < 16; ++st) anyKick = anyKick || workStep (DrumSynth::kick, st);
            CHECK (! anyKick, "pads after it stops aren't recorded");
            p.undo();
            CHECK (! workStep (DrumSynth::snare, stepNow) && ! workStep (DrumSynth::snare, (stepNow + 1) % 16),
                   "one Undo takes back the whole pass");
            // playing already: Rec records straight away; Stop ends it
            p.startDrumRecording();
            block (snarePad);
            CHECK (p.isDrumRecording(), "Rec while the loop plays records straight away");
            sq.setInternalPlay (false);
            block();
            p.drainDrumRecording();
            CHECK (! p.isDrumRecording(), "stopping the transport ends the recording");
        }

        // An old project with a full bank can split a mixed pattern without losing Grid blocks.
        {
            SliceLabProcessor original;
            original.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& pattern : s.patterns) pattern.lanes[1].steps[0].on = true;
                seq::Lane bass;
                bass.kind = seq::LaneKind::bass;
                bass.steps[5].on = true;
                s.patterns[0].lanes.push_back (bass);
                seq::SongRow drumRow, bassRow;
                bassRow.kind = seq::RowKind::bass;
                drumRow.blocks.push_back ({ 0, 0, 1 });
                bassRow.blocks.push_back ({ 0, 0, 1 });
                s.song.rows = { drumRow, bassRow };
            }, false);
            juce::MemoryBlock state;
            original.getStateInformation (state);
            SliceLabProcessor restored;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            const auto& sq = restored.getSequencer();
            const auto& rows = sq.song.rows;
            CHECK (sq.patternCount() == seq::kNumPatterns + 1
                   && std::all_of (sq.patterns.begin(), sq.patterns.end(), [] (const auto& p) { return seq::partsOf (p, true).size() == 1; }),
                   "legacy migration makes room for every instrument when all slots are occupied");
            CHECK (rows.size() == 2 && rows[0].blocks.front().pattern == 0
                   && rows[1].blocks.front().pattern == seq::kNumPatterns
                   && seq::patternHasRow (sq.patterns.back(), rows[1]),
                   "the Grid's bass block follows the split bass pattern");
        }

        // Flip to mono: one channel becomes a new mono program
        {
            SliceLabProcessor p;
            p.setPlayConfigDetails (2, 2, SR, 512);
            p.prepareToPlay (SR, 512);
            SampleData d;
            d.sampleRate = SR;
            const int n = (int) SR;
            d.audio.setSize (2, n);
            for (int i = 0; i < n; ++i)
            {
                d.audio.setSample (0, i, 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * i / SR));
                d.audio.setSample (1, i, 0.25f);
            }
            p.addProgramFromAudio (d, "stereo");
            p.applyEdit ([n] (SampleData& s) { s.slices = slicesFromBoundaries ({ n / 2 }, n); });
            const int idx = p.monoToNewProgram (1);
            CHECK (idx == 1 && p.getCurrentProgramIndex() == 1 && p.getData().audio.getNumChannels() == 1
                       && p.getData().numSamples() == n && p.getData().audio.getSample (0, 1234) == 0.25f,
                   "Flip to mono (right) makes a new mono program from the right channel, shown on screen");
            CHECK (p.getData().slices.size() == 2 && p.getProgramInfo (1).name.endsWith ("(R)"),
                   "it keeps the chops and is named for its channel");
            auto out = play (p, 8, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (out.getMagnitude (0, 0, out.getNumSamples()) > 0.05f && out.getMagnitude (1, 0, out.getNumSamples()) > 0.05f,
                   "the mono program plays on both sides");
            CHECK (p.monoToNewProgram (0) == -1, "a mono sample can't be flipped again");
            p.selectProgram (0);
            p.monoToNewProgram (0);
            CHECK (p.getCurrentProgramIndex() == 2 && p.getData().audio.getNumChannels() == 1 && std::abs (p.getData().audio.getSample (0, 1234) - d.audio.getSample (0, 1234)) < 1e-7f,
                   "Flip to mono (left)");
            p.selectProgram (0);
            CHECK (p.getData().audio.getNumChannels() == 2 && p.getData().audio.getSample (1, 1234) == 0.25f, "the stereo original is unchanged");
        }

        // the standalone app: the interface's inputs, and its own tempo
        {
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Standalone;
            SliceLabProcessor p;
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
            CHECK (p.isStandaloneApp() && p.getBusCount (true) == 1, "the standalone app has one input bus");
            {
                // as JUCE's standalone player sets it up for an 8-input interface
                juce::AudioProcessor::BusesLayout l;
                l.inputBuses.add (juce::AudioChannelSet::canonicalChannelSet (8));
                l.outputBuses.add (juce::AudioChannelSet::stereo());
                CHECK (p.setBusesLayout (l) && p.getTotalNumInputChannels() == 8, "it takes all 8 inputs");
                p.prepareToPlay (SR, 512);
            }
            // a different sound on each input: input c plays level (c + 1) / 10
            auto feed = [&p] (int blocks, juce::MidiBuffer* midi = nullptr)
            {
                for (int k = 0; k < blocks; ++k)
                {
                    juce::AudioBuffer<float> io (8, 512);
                    for (int c = 0; c < 8; ++c)
                        for (int i = 0; i < 512; ++i) io.setSample (c, i, 0.1f * (float) (c + 1));
                    juce::MidiBuffer none;
                    p.processBlock (io, midi != nullptr && k == 0 ? *midi : none);
                }
            };
            feed (1);
            CHECK (p.getNumAudioInputs() == 8, "it reports 8 inputs for the Input list");

            p.sampler.source = SliceLabProcessor::RecSource::sidechain;
            p.sampler.inputFirst = 2;
            p.sampler.inputPair = true;
            p.startRecording();
            feed (4);
            p.stopRecording();
            feed (1);   // stop lands on the next block
            CHECK (p.keepRecording ("pair") >= 0 && p.getData().audio.getNumChannels() == 2
                       && std::abs (p.getData().audio.getSample (0, 100) - 0.3f) < 1e-6f
                       && std::abs (p.getData().audio.getSample (1, 100) - 0.4f) < 1e-6f,
                   "In 3+4 records inputs 3 and 4 in stereo");

            p.sampler.inputFirst = 6;
            p.sampler.inputPair = false;
            CHECK (p.recordsMono(), "a single input records mono");
            p.startRecording();
            feed (4);
            p.stopRecording();
            feed (1);
            CHECK (p.keepRecording ("single") >= 0 && p.getData().audio.getNumChannels() == 1
                       && std::abs (p.getData().audio.getSample (0, 100) - 0.7f) < 1e-6f,
                   "In 7 records input 7 alone, as a mono program");

            p.setOwnTempo (93.0);
            feed (1);
            CHECK (std::abs (p.getHostBpm() - 93.0) < 1e-9, "the Tempo field sets the tempo");
            juce::MemoryBlock state;
            p.getStateInformation (state);
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Standalone;
            SliceLabProcessor q;
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
            q.setStateInformation (state.getData(), (int) state.getSize());
            CHECK (std::abs (q.getOwnTempo() - 93.0) < 1e-9 && q.sampler.inputFirst == 6 && ! q.sampler.inputPair,
                   "the tempo and the input are saved");

            if (auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); snapshotPath.isNotEmpty())
            {
                p.viewMode = 2;
                p.sampler.inputFirst = 2;
                p.sampler.inputPair = true;
                std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
                ed->setSize (1100, 880);
                const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
                juce::File f (snapshotPath + "_standalone_sampler.png");
                f.deleteFile();
                juce::FileOutputStream fos (f);
                juce::PNGImageFormat().writeImageToStream (img, fos);
                std::cout << "  wrote snapshot " << f.getFullPathName() << "\n";
            }
        }
        {
            SliceLabProcessor p;
            CHECK (! p.isStandaloneApp() && p.getBusCount (true) == 2, "in Live: main input and sidechain, as before");
        }

        // recording from the sidechain input
        {
            SliceLabProcessor p;
            p.sampler.thresholdDb = -20.0f;
            p.sampler.maxSeconds = 5;
            {
                // as Live sets it up: main input off, stereo sidechain on
                auto layout = p.getBusesLayout();
                layout.inputBuses.getReference (0) = juce::AudioChannelSet::disabled();
                layout.inputBuses.getReference (1) = juce::AudioChannelSet::stereo();
                CHECK (p.setBusesLayout (layout) && p.getTotalNumInputChannels() == 2, "a stereo sidechain input is accepted");
                p.prepareToPlay (SR, 512);
            }
            CHECK (p.getRecState() == SliceLabProcessor::RecState::idle, "Sampler starts idle");
            p.armRecording();
            auto feed = [&p] (float level, int blocks)
            {
                for (int k = 0; k < blocks; ++k)
                {
                    juce::AudioBuffer<float> io (2, 512);
                    for (int i = 0; i < 512; ++i)
                        for (int c = 0; c < 2; ++c) io.setSample (c, i, level * (float) std::sin (0.05 * (k * 512 + i)));
                    juce::MidiBuffer none;
                    p.processBlock (io, none);
                }
            };
            feed (0.01f, 20);
            CHECK (p.getRecState() == SliceLabProcessor::RecState::armed && p.getRecLength() == 0, "armed: quiet input doesn't start it");
            CHECK (p.takeInputPeak() > 0.005f, "the meter sees the input");
            feed (0.5f, 40);
            CHECK (p.getRecState() == SliceLabProcessor::RecState::recording && p.getRecLength() > 0, "loud input starts the recording");
            p.addRecordingMark();
            feed (0.5f, 40);
            {
                // Slice method: a key drops a mark instead of playing
                juce::AudioBuffer<float> io (2, 512);
                io.clear();
                juce::MidiBuffer m;
                m.addEvent (juce::MidiMessage::noteOn (1, 40, 1.0f), 0);
                p.processBlock (io, m);
            }
            feed (0.5f, 40);
            p.stopRecording();
            feed (0.5f, 2);
            CHECK (p.getRecState() == SliceLabProcessor::RecState::done, "Stop ends the take");
            const int len = p.getRecLength();
            CHECK (std::abs (len - 121 * 512) < 1024, "take length matches what came in (" + std::to_string (len) + ")");
            CHECK (p.getRecMarks().size() == 2, "Add slice and a key both dropped a slice mark");
            const auto marks = p.getRecMarks();
            p.discardRecording();
            p.undo();
            CHECK (p.getRecState() == SliceLabProcessor::RecState::done && p.getRecLength() == len
                   && p.getRecMarks() == marks, "Undo restores a discarded sampler take and its marks");
            p.redo();
            CHECK (p.getRecState() == SliceLabProcessor::RecState::idle && p.getRecLength() == 0,
                   "Redo discards the sampler take again");
            p.undo();
            const int idx = p.keepRecording ("Take");
            CHECK (idx == 0 && p.getData().numSamples() == len && p.getData().slices.size() == 3,
                   "Keep fills the empty program with the take, in 3 slices");
            CHECK (p.chopSettings.mode == ChopMode::manual && p.getRecState() == SliceLabProcessor::RecState::idle,
                   "its slice marks are kept (Manual chop mode) and the Sampler is ready again");

            // a second take goes into a new program; Discard throws one away
            p.startRecording();
            feed (0.0f, 10);
            p.stopRecording();
            feed (0.0f, 1);
            CHECK (p.getRecState() == SliceLabProcessor::RecState::done && p.getRecLength() >= 9 * 512, "Record starts at once, even in silence");
            p.discardRecording();
            CHECK (p.getRecState() == SliceLabProcessor::RecState::idle && p.getNumLibraryPrograms() == 1, "Discard throws the take away");
            p.startRecording();
            feed (0.3f, 10);
            p.stopRecording();
            feed (0.3f, 1);
            CHECK (p.keepRecording ("Take 2") == 1 && p.getNumLibraryPrograms() == 2, "the next take becomes a new program");

            // max length stops it by itself
            p.sampler.maxSeconds = 5;
            p.startRecording();
            feed (0.3f, (int) (6 * SR / 512));
            CHECK (p.getRecState() == SliceLabProcessor::RecState::done && p.getRecLength() == (int) (5 * SR), "recording stops at the max length");
            p.discardRecording();

            // settings are saved
            p.sampler.source = SliceLabProcessor::RecSource::resample;
            p.sampler.mono = true;
            p.sampler.thresholdDb = -42.0f;
            juce::MemoryBlock st;
            p.getStateInformation (st);
            SliceLabProcessor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            CHECK (q.sampler.source == SliceLabProcessor::RecSource::resample && q.sampler.mono && q.sampler.thresholdDb == -42.0f,
                   "Sampler settings are saved with the set");
        }

        // resampling SliceLab's own output
        {
            SliceLabProcessor p;
            makeToneProcessor (p, 1.0, 440.0);
            p.sampler.source = SliceLabProcessor::RecSource::resample;
            p.sampler.sliceMethod = false;
            p.startRecording();
            play (p, 20, [] (int k, juce::MidiBuffer& m) { if (k == 2) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            p.stopRecording();
            play (p, 1, nullptr);
            const auto& b = p.getRecBuffer();
            CHECK (p.getRecLength() > 18 * 512 && b.getMagnitude (0, 0, 512) == 0.0f && b.getMagnitude (0, 3 * 512, 2048) > 0.2f,
                   "Resample records what SliceLab plays (keys play normally in Sample method)");
        }

        if (auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); snapshotPath.isNotEmpty())
        {
            SliceLabProcessor sp;
            makeToneProcessor (sp, 2.0, 220.0);
            const int n = sp.getData().numSamples();
            sp.applyEdit ([n] (SampleData& d) { d.slices = slicesFromBoundaries ({ n / 4, n / 2, 3 * n / 4 }, n); });
            sp.setSelectedSlice (1);
            sp.setSliceParams (1, [] (Slice& s) { s.loopMode = LoopMode::forward; s.loopOffset = 9000; s.mode = TriggerMode::noteOn; s.xfadeMs = 20.0f; });
            std::unique_ptr<juce::AudioProcessorEditor> ed (sp.createEditor());
            ed->setSize (1100, 880);
            auto snap = [&] (const juce::String& suffix)
            {
                const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
                juce::File f (snapshotPath + suffix + ".png");
                f.deleteFile();
                juce::FileOutputStream fos (f);
                juce::PNGImageFormat().writeImageToStream (img, fos);
                std::cout << "  wrote snapshot " << f.getFullPathName() << "\n";
            };
            auto click = [&] (const juce::String& text)
            {
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getButtonText() == text && b->onClick) { b->onClick(); return; }
            };
            click ("Trim");
            snap ("_trim");
            click ("Pad");
            snap ("_pad");
            click ("Process");
            snap ("_process");
            {
                std::function<DataField* (juce::Component&)> findTool = [&] (juce::Component& c) -> DataField*
                {
                    for (auto* ch : c.getChildren())
                    {
                        if (auto* f = dynamic_cast<DataField*> (ch); f != nullptr && f->getLabel() == "Tool" && f->getParentComponent()->isVisible()) return f;
                        if (auto* f = findTool (*ch)) return f;
                    }
                    return nullptr;
                };
                if (auto* tool = findTool (*ed)) { tool->setValue (4, true); snap ("_process_mono"); }
            }
            sp.viewMode = 2;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            snap ("_sampler");
        }
    }

    std::cout << "Recording and a new set: nothing carries over, and recorded work counts as changed at once\n";
    {
        juce::MemoryBlock newSet;
        { SliceLabProcessor fresh; fresh.getStateInformation (newSet); }
        juce::AudioBuffer<float> buf (2, 512);
        SliceLabProcessor p;
        p.setPlayConfigDetails (0, 2, SR, 512);
        p.prepareToPlay (SR, 512);
        p.setOwnTempo (120.0);
        auto& sq = p.getSequencerUnlocked();
        auto block = [&] (int note = -1, int channel = 1)
        {
            juce::MidiBuffer midi;
            if (note >= 0) midi.addEvent (juce::MidiMessage::noteOn (channel, note, (juce::uint8) 100), 0);
            buf.clear();
            p.processBlock (buf, midi);
        };
        auto anyDrumSteps = [&]
        {
            for (const auto& l : sq.drumWork.lanes) for (const auto& st : l.steps) if (st.on) return true;
            return false;
        };
        const int snarePad = p.getRootNote() + DrumSynth::snare;

        // Drums: an overdub's hits change the edit mark as they land, before the pass ends
        p.viewMode = SliceLabProcessor::kDrumPage;
        p.setDrumWorkMode (true);
        sq.setInternalPlay (true);
        block();
        const auto markBefore = p.getEditMark();
        p.startDrumRecording();   // playing already: records at once
        for (int i = 0; i < 8; ++i) block (i == 4 ? snarePad : -1);
        p.drainDrumRecording();
        CHECK (p.isDrumRecording() && anyDrumSteps() && p.getEditMark() != markBefore,
               "hits recorded in an overdub mark the set changed while it goes on (so a recovery copy has them)");
        p.stopDrumRecording();
        CHECK (p.canUndo(), "the pass is one undo step");
        p.undo();
        CHECK (! anyDrumSteps() && p.getEditMark() == markBefore, "Undo takes it back, to the edit mark it started at");
        p.redo();

        // a new set during an overdub: it stops, its hits stay out, and Undo can't reach the set before
        p.startDrumRecording();
        block (snarePad);
        p.setStateInformation (newSet.getData(), (int) newSet.getSize());
        CHECK (! p.isDrumRecording() && ! p.canUndo() && ! p.canRedo(), "a new set ends the overdub, with no undo steps");
        p.viewMode = SliceLabProcessor::kDrumPage;
        p.setDrumWorkMode (true);
        for (int i = 0; i < 4; ++i) block (snarePad);
        p.drainDrumRecording();
        CHECK (! anyDrumSteps() && ! p.canUndo(), "hits after it go nowhere, and no undo step brings back the old set");
        p.undo();
        CHECK (! anyDrumSteps(), "Undo in the new set changes nothing");

        // Bass: a take (MIDI recording) during a new set
        p.viewMode = SliceLabProcessor::kBassPage;
        p.setBassWorkMode (true);
        sq.setInternalPlay (true);
        block();
        juce::String error;
        CHECK (p.recordNewPattern (error, seq::RecordingSource { seq::LaneKind::bass, 0 }) >= 0, "a bass take starts " + error.toStdString());
        const auto takeMark = p.getEditMark();
        for (int i = 0; i < 6; ++i) block (i == 2 ? 48 : -1, p.bassChannel.load());
        p.drainRecordedHits();
        CHECK (sq.getTakeState() != seq::TakeState::idle && p.getEditMark() != takeMark, "a bass take's notes mark the set changed as they land");
        p.setStateInformation (newSet.getData(), (int) newSet.getSize());
        CHECK (sq.getTakeState() == seq::TakeState::idle && ! p.canUndo(), "a new set ends the take, with no undo steps");

        // the audio input's take, waiting for Keep or Discard: it doesn't turn up in the new set
        p.sampler.source = SliceLabProcessor::RecSource::resample;   // no interface here: SliceLab's own output
        p.startRecording();
        for (int i = 0; i < 4; ++i) block();
        p.stopRecording();
        block();
        CHECK (p.getRecState() == SliceLabProcessor::RecState::done, "a sampled take waits for Keep or Discard");
        const int programs = p.getNumLibraryPrograms();
        p.setStateInformation (newSet.getData(), (int) newSet.getSize());
        CHECK (p.getRecState() == SliceLabProcessor::RecState::idle && p.getRecLength() == 0
                   && p.keepRecording ("late") < 0 && p.getNumLibraryPrograms() == programs,
               "a new set drops it (the host asks first): Keep can't put it in the new set");

        // looking around isn't work: removeViewState leaves states that differ only in that the same
        {
            SliceLabProcessor a;
            auto content = [&a]
            {
                juce::MemoryBlock m;
                a.getStateInformation (m);
                auto tree = juce::ValueTree::readFromData (m.getData(), m.getSize());
                SliceLabProcessor::removeViewState (tree);
                return tree;
            };
            const auto before = content();
            a.viewMode = SliceLabProcessor::kGridPage;
            a.padBank = 3;
            a.getSequencerUnlocked().songMode = true;
            a.getSequencerUnlocked().current = 4;
            CHECK (content().isEquivalentTo (before), "pages, pad banks, the selected pattern and the Grid's mode aren't work");
            a.editSequencer ([] (seq::Sequencer& s) { s.patterns[1].lanes[0].steps[3].on = true; }, false);
            CHECK (! content().isEquivalentTo (before), "a step is");
        }

        // finishRecording: keeps what a pass recorded, as one undo step (a host calls it before a save)
        p.viewMode = SliceLabProcessor::kDrumPage;
        p.setDrumWorkMode (true);
        sq.setInternalPlay (true);
        block();
        p.startDrumRecording();
        for (int i = 0; i < 4; ++i) block (snarePad);
        p.finishRecording();
        CHECK (! p.isDrumRecording() && anyDrumSteps() && p.canUndo(), "finishRecording ends the pass and keeps it as an undo step");
    }
}
