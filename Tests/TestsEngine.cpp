#include "TestCommon.h"

// Transient detection, Dig, Crate-Digger import, edit history, quantization, regions, destructive edits, stretch, key and tempo
void testEngine()
{
    std::cout << "Transient detection\n";
    {
        const std::vector<int> hits { 0, 11025, 22050, 27562, 33075, 44100, 55125, 66150, 77175 };
        const auto loop = makeDrumLoop (hits, 88200);
        const auto found = detectTransients (loop, SR, 50.0f, 60.0f);
        CHECK (found.size() == hits.size() - 1, "found " + std::to_string (found.size()) + " onsets (expected 8)");
        int matched = 0;
        for (size_t k = 1; k < hits.size(); ++k)
            for (int f : found)
                if (std::abs (f - hits[k]) < (int) (0.010 * SR)) { ++matched; break; }
        CHECK (matched == (int) hits.size() - 1, "every onset within 10 ms (" + std::to_string (matched) + "/8)");

        const auto fewer = detectTransients (loop, SR, 50.0f, 300.0f);
        CHECK (fewer.size() < found.size(), "longer min-slice gives fewer slices (" + std::to_string (fewer.size()) + ")");
    }

   #if SLICELAB_WITH_DIG
    std::cout << "Dig page\n";
    {
        const auto index = DigPage::resource ("/");
        const auto html = index ? juce::String::fromUTF8 ((const char*) index->data.data(), (int) index->data.size()) : juce::String();
        CHECK (index && index->mimeType == "text/html" && html.contains ("Crate-Digger"), "the Dig page is built in");
        const auto pre = html.indexOf ("slicelab-pre.js"), sources = html.indexOf ("js/sources.js"),
                   post = html.indexOf ("slicelab-post.js"), app = html.indexOf ("js/app.js");
        CHECK (pre >= 0 && pre < sources && sources < post && post < app,
               "SliceLab's scripts load first and just before the app");
        CHECK (DigPage::resource ("/js/app.js").has_value() && DigPage::resource ("/js/app.js")->mimeType == "text/javascript"
               && DigPage::resource ("/style.css").has_value() && DigPage::resource ("/img/logo.svg").has_value()
               && DigPage::resource ("/slicelab-post.js").has_value(), "every page file is served");
        CHECK (! DigPage::resource ("/plugin/plugin-helper.js").has_value() && ! DigPage::resource ("/../CMakeLists.txt").has_value(),
               "nothing else is served");
        CHECK (DigPage::userAgent().startsWith ("SliceLab/"), "Dig says it is SliceLab");

        DigPage dig;
        juce::File received;
        juce::String receivedJson;
        juce::int64 receivedBytes = 0;
        dig.onSample = [&] (const juce::File& folder)
        {
            received = folder;
            receivedJson = folder.getChildFile ("sample.json").loadFileAsString();
            receivedBytes = folder.getChildFile ("sample.wav").getSize();
            return juce::String();
        };
        juce::MemoryBlock wav;
        {
            juce::AudioBuffer<float> tone (2, 4800);
            for (int i = 0; i < tone.getNumSamples(); ++i)
                tone.setSample (0, i, 0.5f * std::sin (0.05f * (float) i)), tone.setSample (1, i, tone.getSample (0, i));
            auto out = std::unique_ptr<juce::OutputStream> (new juce::MemoryOutputStream (wav, true));
            auto writer = juce::WavAudioFormat().createWriterFor (out, juce::AudioFormatWriterOptions{}
                .withSampleRate (48000).withNumChannels (2).withBitsPerSample (24));
            writer->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples());
        }
        const auto b64 = juce::Base64::toBase64 (wav.getData(), wav.getSize());
        const auto ok = dig.receiveSample (R"({"version":1,"title":"Tone","credit":"Credit: Courtesy NASA.","bpm":0,"key":""})", b64);
        CHECK ((bool) ok.getProperty ("ok", false) && receivedBytes == (juce::int64) wav.getSize()
               && receivedJson.contains ("Courtesy NASA"), "Send to Edit hands SliceLab the WAV and its details");
        CHECK (! received.exists(), "the transfer folder is removed afterwards");
        const auto notWav = dig.receiveSample (R"({"version":1,"title":"x"})", juce::Base64::toBase64 ("hello", 5));
        CHECK (! (bool) notWav.getProperty ("ok", true) && notWav.getProperty ("says", {}).toString().isNotEmpty(),
               "anything that isn't a WAV is refused with a reason");
        const auto badJson = dig.receiveSample ("{", b64);
        CHECK (! (bool) badJson.getProperty ("ok", true), "broken details are refused");
        dig.onSample = [] (const juce::File&) { return juce::String ("The program library is full."); };
        const auto full = dig.receiveSample (R"({"version":1,"title":"Tone"})", b64);
        CHECK (full.getProperty ("says", {}).toString() == "The program library is full.", "SliceLab's reason reaches the page");
    }

   #endif

    std::cout << "Crate-Digger import\n";
    {
        const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile ("SliceLabCrateTest-" + juce::Uuid().toString());
        folder.createDirectory();
        const auto audio = makeDrumLoop ({ 0, 11025, 22050, 33075 }, 44100);
        const auto file = folder.getChildFile ("sample.wav");
        juce::WavAudioFormat wav;
        auto stream = std::unique_ptr<juce::OutputStream> (file.createOutputStream());
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
            .withSampleRate (SR).withNumChannels (1).withBitsPerSample (24));
        CHECK (writer != nullptr && writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()), "write transfer WAV");
        writer.reset();
        folder.getChildFile ("sample.json").replaceWithText (
            R"({"version":1,"title":"Washed drums [drums]","bpm":98.5,"key":"Eb minor","credit":"Example source credit"})");

        SliceLabProcessor p;
        juce::String error;
        CHECK (p.loadFile (file, error) && p.importCrateSample (folder, error), "receive into a new program");
        CHECK (p.getCurrentProgramIndex() == 1 && p.getData().numSamples() == audio.getNumSamples()
               && p.getData().sourceCredit == "Example source credit", "audio and source credit imported");
        CHECK (std::abs (p.getTune().originalBpm - 98.5) < 0.001
               && p.getTune().originalKey == makeKey (3, true), "the supplied BPM and key are used");
        folder.getChildFile ("sample.json").replaceWithText (
            R"json({"version":1,"title":"Washed drums (0:02-0:03)","bpm":98.5,"key":"Eb minor","credit":"Second selection credit"})json");
        CHECK (p.importCrateSample (folder, error) && p.getNumLibraryPrograms() == 3 && p.getCurrentProgramIndex() == 2,
               "a second Dig send adds and selects its own library program");
        p.selectProgram (1);
        CHECK (p.getData().sourceCredit == "Example source credit" && p.getData().numSamples() == audio.getNumSamples(),
               "the earlier send remains available in the library");

        juce::MemoryBlock state;
        p.getStateInformation (state);
        SliceLabProcessor restored;
        restored.setStateInformation (state.getData(), (int) state.getSize());
        CHECK (restored.getNumLibraryPrograms() == 3 && restored.getData().sourceCredit == "Example source credit",
               "both sends and the selected program survive saving the set");
        restored.selectProgram (2);
        CHECK (restored.getData().sourceCredit == "Second selection credit"
               && restored.getData().numSamples() == audio.getNumSamples(), "the second send keeps its own audio and credit");

        const auto library = folder.getChildFile ("Dig.slicelib");
        CHECK (p.saveLibraryToFile (library, error), "save the Dig programs as a reusable sample library");
        SliceLabProcessor savedLibrary;
        CHECK (savedLibrary.loadLibraryFromFile (library, error) == 3 && savedLibrary.getNumLibraryPrograms() == 3,
               "the Dig programs can be loaded in another instance");
        savedLibrary.selectProgram (2);
        CHECK (savedLibrary.getData().sourceCredit == "Second selection credit"
               && savedLibrary.getData().numSamples() == audio.getNumSamples(), "a saved Dig library carries the sample audio");
        folder.deleteRecursively();
    }

    std::cout << "Shared edit history\n";
    {
        SliceLabProcessor p;
        SampleData sample;
        sample.audio = makeDrumLoop ({ 0, 11025 }, 22050);
        const int samples = sample.numSamples();
        p.addProgramFromAudio (std::move (sample), "Undo source");
        p.setSemitones (5);
        juce::String error;
        p.sliceToNewTrack (error);
        p.renameTrack (0, "Undo track");
        p.editSequencer ([] (seq::Sequencer& s) { s.pattern().lanes[1].steps[4].on = true; });
        {
            const SliceLabProcessor::HistoryEdit gesture (p);
            p.setSemitones (6);
            p.setSemitones (7);
            p.setSemitones (8);
        }
        p.undo();
        CHECK (p.getTune().semitones == 5 && p.getSequencer().pattern().lanes[1].steps[4].on,
               "one Undo removes the entire last drag");
        p.undo();
        CHECK (! p.getSequencer().pattern().lanes[1].steps[4].on && p.getTrack (0).name == "Undo track",
               "Undo crosses from sample tuning to the most recent sequencer edit");
        p.undo();
        CHECK (p.getTrack (0).name != "Undo track" && p.getNumTracks() == 1, "Undo reverses the track rename next");
        p.undo();
        CHECK (p.getNumTracks() == 0 && p.getData().numSamples() == samples, "Undo removes the added track and retains its source");
        p.redo();
        CHECK (p.getNumTracks() == 1, "Redo restores the track");
        p.setSemitones (2);
        CHECK (! p.canRedo(), "a new edit clears redo");
        p.undo();
        CHECK (p.getTune().semitones == 5, "Undo restores the pitch setting");

        const auto* before = p.apvts.getRawParameterValue ("master");
        const float previousMaster = before->load();
        auto* master = p.apvts.getParameter ("master");
        auto* unrelated = p.apvts.getParameter ("bass_cutoff");
        {
            const SliceLabProcessor::HistoryEdit gesture (p);
            master->setValueNotifyingHost (master->convertTo0to1 (-5.0f));
        }
        unrelated->setValueNotifyingHost (0.45f);
        const float automation = unrelated->getValue();
        p.undo();
        CHECK (juce::approximatelyEqual (before->load(), previousMaster)
               && juce::approximatelyEqual (unrelated->getValue(), automation),
               "Undo reverses the touched parameter and keeps unrelated automation");

        auto* clickLevel = p.apvts.getParameter ("click_level");
        CHECK (clickLevel != nullptr
               && juce::approximatelyEqual (p.apvts.getRawParameterValue ("click_level")->load(), 0.0f)
               && juce::approximatelyEqual (clickLevel->convertFrom0to1 (0.0f), SliceLabProcessor::kClickMinDb)
               && juce::approximatelyEqual (clickLevel->convertFrom0to1 (1.0f), SliceLabProcessor::kClickMaxDb),
               "Click level starts at 0 dB (the click's usual level) and runs from -24 to +12 dB");
        {
            const SliceLabProcessor::HistoryEdit gesture (p);
            clickLevel->setValueNotifyingHost (clickLevel->convertTo0to1 (9.0f));
        }
        CHECK (juce::approximatelyEqual (p.apvts.getRawParameterValue ("click_level")->load(), 9.0f), "Click level turns up");
        p.undo();
        CHECK (juce::approximatelyEqual (p.apvts.getRawParameterValue ("click_level")->load(), 0.0f), "Undo puts Click level back");
    }

    std::cout << "Recorded pattern quantization\n";
    {
        seq::Sequencer original;
        CHECK (original.quantizeOn.load() && original.quantizeDivision.load() == 16, "default to Quantize On at 1/16");
        constexpr double sr = 48000.0;
        constexpr double firstBeat = 0.09, secondBeat = 0.18, lateBeat = 3.95;
        original.applyRecordedHit ({ seq::LaneKind::drum, 0, 0, 0, false, firstBeat, 0, 0.32f });
        original.applyRecordedHit ({ seq::LaneKind::drum, 0, 0, 0, false, secondBeat, 0, 0.79f });
        original.applyRecordedHit ({ seq::LaneKind::drum, 0, 0, 0, false, lateBeat, 0, 0.51f });
        original.pattern().lanes[2].steps[1].on = true;

        seq::Sequencer restored;
        restored.fromTree (original.toTree ([] (int v) { return v; }), [] (int v) { return v; });
        CHECK (restored.quantizeOn.load() && restored.quantizeDivision.load() == 16, "save and restore Quantize state");
        std::array<seq::Event, 8> events {};
        for (const int division : { 0, 64, 32, 16, 8, 4, 0 })
        {
            restored.quantizeOn = division > 0;
            if (division > 0) restored.quantizeDivision = division;
            const int count = restored.process (7000, sr, 120.0, true, 0.0, events.data(), (int) events.size());
            auto sampleAt = [division] (double beat)
            {
                if (division > 0)
                {
                    const double grid = 4.0 / division;
                    beat = std::round (beat / grid) * grid;
                }
                return (int) std::lround (beat * 24000.0);
            };
            CHECK (count == 3 && std::abs (events[0].offset - sampleAt (firstBeat)) <= 1
                   && std::abs (events[1].offset - sampleAt (secondBeat)) <= 1
                   && std::abs (events[0].playedVelocity - 0.32f) < 0.001f
                   && std::abs (events[1].playedVelocity - 0.79f) < 0.001f
                   && events[2].playedVelocity < 0.0f && std::abs (events[2].offset - 6000) <= 1,
                   "play the same take at grid " + std::to_string (division) + " with velocities and programmed step intact");
        }

        int count = restored.process (120, sr, 120.0, true, lateBeat - 0.001, events.data(), (int) events.size());
        CHECK (count == 1 && std::abs (events[0].offset - 24) <= 1, "Quantize Off keeps the late hit before the loop");
        restored.quantizeOn = true;
        restored.quantizeDivision = 16;
        count = restored.process (120, sr, 120.0, true, 4.0 - 0.0025, events.data(), (int) events.size());
        CHECK (count == 2 && std::abs (events[0].offset - 60) <= 1
               && std::abs (events[0].playedVelocity - 0.51f) < 0.001f,
               "late hit snaps across the loop boundary alongside the next loop's first hit");
    }

    std::cout << "Regions / BPM\n";
    {
        juce::AudioBuffer<float> buf (2, 176400); buf.clear();
        ChopSettings s; s.mode = ChopMode::regions; s.regions = 16; s.snapToZero = false;
        auto b = computeChopBoundaries (buf, SR, s);
        auto slices = slicesFromBoundaries (b, buf.getNumSamples());
        CHECK (slices.size() == 16, "16 regions -> 16 slices");
        bool contiguous = slices.front().start == 0 && slices.back().end == 176400;
        for (size_t i = 1; i < slices.size(); ++i) contiguous &= slices[i].start == slices[i - 1].end;
        CHECK (contiguous, "regions are contiguous and cover the sample");

        CHECK (std::abs (estimateLoopBpm (176400, SR) - 120.0) < 0.01, "4 s loop detected as 120 BPM (2 bars)");
        s.mode = ChopMode::bpm; s.bpm = 120.0; s.beatsPerSlice = 0.25;
        b = computeChopBoundaries (buf, SR, s);
        CHECK (b.size() == 31, "120 BPM 1/16 over 2 bars -> 32 slices");
    }

    std::cout << "Destructive edits\n";
    {
        SampleData d;
        d.audio = makeDrumLoop ({ 0, 22050 }, 44100);
        d.slices = slicesFromBoundaries ({ 11025, 22050, 33075 }, 44100);

        auto c = d;
        ops::discard (c, 11025, 22050);
        CHECK (c.numSamples() == 33075, "discard shortens the sample");
        CHECK (c.slices.size() == 3 && c.slices[1].start == 11025 && c.slices[2].start == 22050,
               "discard removes the slice and shifts later ones");

        c = d;
        ops::crop (c, 11025, 33075);
        CHECK (c.numSamples() == 22050 && c.slices.size() == 2 && c.slices[0].start == 0 && c.slices[1].start == 11025,
               "crop keeps the range and re-bases slices");

        c = d;
        ops::reverse (c, 0, 44100);
        CHECK (std::abs (c.audio.getSample (0, 0) - d.audio.getSample (0, 44099)) < 1e-9f, "reverse flips audio");
        CHECK (c.slices.size() == 4 && c.slices[0].start == 0 && c.slices[3].end == 44100, "reverse keeps slices valid");

        c = d;
        ops::normalise (c, 0, 44100, 0.0f);
        CHECK (std::abs (c.audio.getMagnitude (0, 44100) - 1.0f) < 1e-4f, "normalize to 0 dB");

        c = d;
        ops::silence (c, 0, 11025);
        CHECK (c.audio.getMagnitude (0, 11025) == 0.0f, "silence clears range");

        c = d;
        ops::fadeIn (c, 0, 1000);
        CHECK (c.audio.getSample (0, 0) == 0.0f, "fade in starts at zero");
        ops::fadeOut (c, 43100, 44100);
        CHECK (std::abs (c.audio.getSample (0, 44099)) < 1e-6f, "fade out ends at zero");
    }

    std::cout << "Stretch / pitch\n";
    {
        SampleData d;
        d.audio = makeSine (440.0, 44100);
        d.slices = slicesFromBoundaries ({ 22050 }, 44100);

        auto c = d;
        juce::int64 t0 = juce::Time::getMillisecondCounter();
        ops::timeStretch (c, 0, 44100, 1.5);
        const auto ms = juce::Time::getMillisecondCounter() - t0;
        CHECK (std::abs (c.numSamples() - 66150) <= 1, "stretch x1.5 -> 1.5 s (" + std::to_string (ms) + " ms)");
        const double f1 = estimateFreq (c.audio, 4410, 61740);
        CHECK (std::abs (f1 - 440.0) < 8.0, "stretch keeps pitch (" + std::to_string (f1) + " Hz)");
        CHECK (std::abs (c.slices[1].start - 33075) <= 1, "slice point scales with the stretch");

        c = d;
        ops::pitchShift (c, 0, 44100, 12.0, true);
        const double f2 = estimateFreq (c.audio, 4410, 39690);
        CHECK (c.numSamples() == 44100, "pitch shift keeps length");
        CHECK (std::abs (f2 - 880.0) < 15.0, "pitch +12 -> 880 Hz (" + std::to_string (f2) + " Hz)");

        c = d;
        ops::pitchShift (c, 0, 44100, -12.0, false);
        CHECK (std::abs (c.numSamples() - 88200) <= 2, "repitch -12 doubles the length");
    }

    std::cout << "Key and tempo\n";
    {
        auto h = parseNameHints ("PL_RNB_88_vocal_chop_Cm.wav");
        CHECK (h.bpm == 88.0 && h.key == makeKey (0, true), "name: PL_RNB_88_vocal_chop_Cm -> 88 BPM, C min");
        h = parseNameHints ("Keys 120bpm F#maj.wav");
        CHECK (h.bpm == 120.0 && h.key == makeKey (6, false), "name: Keys 120bpm F#maj -> 120 BPM, F# maj");
        h = parseNameHints ("Bass_Loop_Ebmin_140.aif");
        CHECK (h.bpm == 140.0 && h.key == makeKey (3, true), "name: Bass_Loop_Ebmin_140 -> 140 BPM, Eb min");
        h = parseNameHints ("vox_Key_F_90.wav");
        CHECK (h.bpm == 90.0 && h.key == makeKey (5, false), "name: vox_Key_F_90 -> 90 BPM, F maj");
        h = parseNameHints ("Guitar A minor 75 BPM.wav");
        CHECK (h.bpm == 75.0 && h.key == makeKey (9, true), "name: Guitar A minor 75 BPM -> 75 BPM, A min");
        h = parseNameHints ("Kick A 808.wav");
        CHECK (h.bpm == 0.0 && h.key == -1, "name: Kick A 808 -> nothing");
        CHECK (keyName (makeKey (10, true)) == "Bb min" && transposeKey (makeKey (9, true), 2) == makeKey (11, true),
               "key names and transposing (A min + 2 = B min)");

        // A minor: Am - Dm - E - Am ; C major: C - F - G - C (MIDI notes)
        const auto aMinor = makeChords ({ { 57, 60, 64, 69 }, { 50, 57, 62, 65 }, { 52, 59, 64, 68 }, { 57, 60, 64, 69 } }, 1.5);
        const auto cMajor = makeChords ({ { 48, 55, 60, 64 }, { 53, 57, 60, 65 }, { 55, 59, 62, 67 }, { 48, 55, 60, 64 } }, 1.5);
        const auto kA = detectKey (aMinor, SR), kC = detectKey (cMajor, SR);
        CHECK (kA == makeKey (9, true), "detects A min chords (" + keyName (kA).toStdString() + ")");
        CHECK (kC == makeKey (0, false), "detects C maj chords (" + keyName (kC).toStdString() + ")");
        const auto drums = makeDrumLoop (beatHits (100.0, 8), (int) (8 * 60.0 / 100.0 * SR));
        CHECK (detectKey (drums, SR) == -1, "no key for a drum loop");

        const double t100 = detectTempo (drums, SR);
        CHECK (std::abs (t100 - 100.0) < 0.01, "2-bar drum loop at 100 BPM (" + std::to_string (t100) + ")");
        const auto loose = makeDrumLoop (beatHits (93.0, 16, 3000), (int) (16 * 60.0 / 93.0 * SR) + 20000);
        const double t93 = detectTempo (loose, SR);
        CHECK (std::abs (t93 - 93.0) < 1.0, "untrimmed loop at 93 BPM (" + std::to_string (t93) + ")");
        CHECK (detectTempo (makeDrumLoop ({ 0 }, 30000), SR) == 0.0, "no tempo for a one-shot");

        // pitch and tempo rendering
        const auto sine = makeSine (440.0, 88200);
        SliceLabProcessor::Tune t; t.originalBpm = 100.0; t.targetBpm = 120.0; t.preserveKey = true;
        auto r = SliceLabProcessor::renderTune (sine, SR, t);
        CHECK (std::abs (r.getNumSamples() - 73500) <= 1, "100 -> 120 BPM is 1/1.2 the length");
        double f = estimateFreq (r, 4410, r.getNumSamples() - 4410);
        CHECK (std::abs (f - 440.0) < 6.0, "Preserve key on: 100 -> 120 BPM keeps 440 Hz (" + std::to_string (f) + ")");
        t.targetBpm = 60.0;
        r = SliceLabProcessor::renderTune (sine, SR, t);
        f = estimateFreq (r, 4410, r.getNumSamples() - 4410);
        CHECK (r.getNumSamples() == 147000 && std::abs (f - 440.0) < 6.0, "Preserve key on: 100 -> 60 BPM keeps 440 Hz (" + std::to_string (f) + ")");
        t.targetBpm = 120.0; t.preserveKey = false;
        r = SliceLabProcessor::renderTune (sine, SR, t);
        f = estimateFreq (r, 2000, r.getNumSamples() - 2000);
        CHECK (std::abs (r.getNumSamples() - 73500) <= 1 && std::abs (f - 528.0) < 6.0,
               "Preserve key off: 100 -> 120 BPM speeds up like a record, 528 Hz (" + std::to_string (f) + ")");
        t.targetBpm = 100.0; t.preserveKey = true; t.semitones = 12;
        r = SliceLabProcessor::renderTune (sine, SR, t);
        f = estimateFreq (r, 4410, r.getNumSamples() - 4410);
        CHECK (r.getNumSamples() == 88200 && std::abs (f - 880.0) < 10.0, "+12 st -> 880 Hz, same length (" + std::to_string (f) + ")");
        {
            // Preserve key across the whole tempo range (10% to 200%) and the whole pitch range (+-4 octaves)
            bool allKept = true;
            std::string worst;
            for (int st : { -48, -24, -5, 0, 5, 24, 48 })
                for (double target : { 10.0, 25.0, 60.0, 99.0, 101.0, 150.0, 200.0 })
                {
                    SliceLabProcessor::Tune sw; sw.originalBpm = 100.0; sw.targetBpm = target; sw.semitones = st; sw.preserveKey = true;
                    const auto out = SliceLabProcessor::renderTune (sine, SR, sw);
                    const int edge = juce::jmin (4410, out.getNumSamples() / 8);
                    const double hz = medianFreq (out, edge, out.getNumSamples() - edge);
                    const double expect = 440.0 * std::pow (2.0, st / 12.0);
                    const double cents = 1200.0 * std::log2 (juce::jmax (1.0, hz) / expect);
                    const bool lengthOk = std::abs (out.getNumSamples() - 88200 * 100.0 / target) <= 1.0;
                    if (std::abs (cents) > 15.0 || ! lengthOk)
                    { allKept = false; worst += " " + std::to_string ((int) target) + "bpm/" + std::to_string (st) + "st=" + std::to_string ((int) cents) + "ct"; }
                }
            CHECK (allKept, "Preserve key holds the pitch (within 15 cents) at 10-200% tempo and -48..+48 st" + worst);

            bool tapeOk = true;
            std::string tapeWorst;
            for (int st : { -48, 0, 48 })
                for (double target : { 10.0, 200.0 })
                {
                    SliceLabProcessor::Tune sw; sw.originalBpm = 100.0; sw.targetBpm = target; sw.semitones = st; sw.preserveKey = false;
                    const auto out = SliceLabProcessor::renderTune (sine, SR, sw);
                    const double expect = 440.0 * std::pow (2.0, st / 12.0) * target / 100.0;
                    if (expect > 20000.0 || expect < 20.0) continue;   // pushed out of the audible range
                    const double hz = medianFreq (out, out.getNumSamples() / 8, out.getNumSamples() * 7 / 8);
                    const double cents = 1200.0 * std::log2 (juce::jmax (1.0, hz) / expect);
                    if (std::abs (cents) >= 15.0 || std::abs (out.getNumSamples() - 88200 * 100.0 / target) > 1.0)
                    { tapeOk = false; tapeWorst += " " + std::to_string ((int) target) + "bpm/" + std::to_string (st) + "st=" + std::to_string ((int) cents) + "ct len " + std::to_string (out.getNumSamples()); }
                }
            CHECK (tapeOk, "Preserve key off: pitch follows the speed at the range extremes" + tapeWorst);
        }
        t.semitones = -3; t.targetBpm = 130.0;
        r = SliceLabProcessor::renderTune (sine, SR, t);
        f = estimateFreq (r, 4410, r.getNumSamples() - 4410);
        const double want = 440.0 * std::pow (2.0, -3.0 / 12.0);
        CHECK (std::abs (f - want) < 6.0 && std::abs (r.getNumSamples() - 88200 * 100.0 / 130.0) <= 1,
               "-3 st at 130 BPM with Preserve key: " + std::to_string (f) + " Hz (want " + std::to_string (want) + ")");
    }
}

// The calibration kit
void testCalibrationKit()
{
    // Calibration kit: measurements, the kit, and a comparison of SliceLab with itself and with a changed take
    {
        std::cout << "Calibration kit\n";
        {
            constexpr double fs = 48000.0;
            std::vector<float> x ((size_t) fs);
            for (size_t i = 0; i < x.size(); ++i) x[i] = (float) (std::sin (2.0 * juce::MathConstants<double>::pi * 110.0 * (double) i / fs) * std::exp (-(double) i / fs / 0.1));
            const auto h = calib::measure (x.data(), (int) x.size(), fs, true);
            // a 0.1 s exponential reaches 1/10 after 230 ms
            CHECK (std::abs (h.pitchHz - 110.0) < 1.0 && std::abs (h.decayMs - 230.0) < 15.0,
                   "measure: pitch and decay of a test tone (" + juce::String (h.pitchHz, 1).toStdString() + " Hz, " + juce::String (h.decayMs, 0).toStdString() + " ms)");
        }
        const auto dir = juce::File::createTempFile ("slicelab_calib");
        CHECK (calib::writeKit (dir).wasOk() && dir.getChildFile ("bd.mid").existsAsFile() && dir.getChildFile ("TAKES.md").existsAsFile()
               && dir.getChildFile ("TAKES.md").loadFileAsString().contains ("bd_decay_100.wav"), "the kit writes MIDI files and the list of takes");
        {
            juce::MidiFile mf;
            juce::FileInputStream in (dir.getChildFile ("sd.mid"));
            mf.readFrom (in);
            mf.convertTimestampTicksToSeconds();
            int notes = 0, accented = 0;
            double first = -1.0;
            if (const auto* tr = mf.getTrack (0))
                for (const auto* e : *tr)
                    if (e->message.isNoteOn()) { ++notes; accented += e->message.getVelocity() >= 110 ? 1 : 0; if (first < 0) first = e->message.getTimeStamp(); }
            CHECK (notes == 16 && accented == 8 && std::abs (first - 1.0) < 0.001, "kit MIDI: 16 hits a second apart, the last 8 accented");
        }

        // "recordings" made by SliceLab itself: the same settings must match, a changed knob must show
        auto writeWav = [] (const juce::File& f, const juce::AudioBuffer<float>& b, double sr)
        {
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (f), sr, 1, 24, {}, 0));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        };
        auto pad = [] (const juce::AudioBuffer<float>& b, double sr)   // as a recording: silence before the first hit
        {
            juce::AudioBuffer<float> out (1, b.getNumSamples() + (int) (0.3 * sr));
            out.clear();
            out.copyFrom (0, (int) (0.3 * sr), b, 0, 0, b.getNumSamples());
            out.applyGain (0.25f);   // (quieter, so the file does not clip)
            return out;
        };
        constexpr double sr = 48000.0;
        const auto all = calib::takes();
        auto find = [&] (const char* name) { for (const auto& t : all) if (t.file == name) return t; return calib::Take{}; };
        writeWav (dir.getChildFile ("lt_center.wav"), pad (calib::renderTake (find ("lt_center.wav"), sr), sr), sr);
        writeWav (dir.getChildFile ("bd_center.wav"), pad (calib::renderTake (find ("bd_center.wav"), sr), sr), sr);
        auto wrong = find ("bd_decay_100.wav");                  // recorded at full decay, labelled 3 o'clock
        auto label = find ("bd_decay_080.wav");
        writeWav (dir.getChildFile (label.file), pad (calib::renderTake (wrong, sr), sr), sr);
        const auto report = calib::compare (dir);
        auto lineOf = [&] (const juce::String& file, const juce::String& what)
        {
            for (const auto& l : juce::StringArray::fromLines (report)) if (l.startsWith ("| " + file + " | " + what)) return l;
            return juce::String();
        };
        CHECK (lineOf ("lt_center.wav", "Pitch").isNotEmpty() && ! lineOf ("lt_center.wav", "Pitch").contains ("!")
               && ! lineOf ("lt_center.wav", "Decay").contains ("!") && ! lineOf ("bd_center.wav", "Accent").contains ("!"),
               "compare: SliceLab matches itself\n" + lineOf ("lt_center.wav", "Pitch").toStdString() + "\n" + lineOf ("lt_center.wav", "Decay").toStdString() + "\n" + lineOf ("bd_center.wav", "Accent").toStdString());
        CHECK (lineOf ("bd_decay_080.wav", "Decay").contains ("!"), "compare: a take at the wrong setting shows up (" + lineOf ("bd_decay_080.wav", "Decay").toStdString() + ")");
        CHECK (dir.getChildFile ("REPORT.md").existsAsFile(), "compare writes REPORT.md");
        dir.deleteRecursively();

        // the Hybrid machine: its own kit (its panel's knobs, its note map) and comparison
        {
            using M = calib::Machine;
            const auto hdir = juce::File::createTempFile ("slicelab_calib_hybrid");
            const auto md = calib::writeKit (hdir, M::hybrid).wasOk() ? hdir.getChildFile ("TAKES.md").loadFileAsString() : juce::String();
            CHECK (hdir.getChildFile ("rd.mid").existsAsFile() && hdir.getChildFile ("cr.mid").existsAsFile()
                   && md.contains ("bd_attack_100.wav") && md.contains ("lt_decay_000.wav") && md.contains ("sd_snappy_020.wav")
                   && ! md.contains ("oh_tune_") && ! md.contains ("cb_") && md.contains ("Hybrid machine"),
                   "Hybrid kit: its own takes, with the panel's knobs only");
            {
                juce::MidiFile mf;
                juce::FileInputStream in (hdir.getChildFile ("rd.mid"));
                mf.readFrom (in);
                int note = -1;
                if (const auto* tr = mf.getTrack (0))
                    for (const auto* e : *tr) if (e->message.isNoteOn()) { note = e->message.getNoteNumber(); break; }
                CHECK (note == 51, "Hybrid kit: the ride plays on the hardware's ride note (" + std::to_string (note) + ")");
            }
            const auto ht = calib::takes (M::hybrid);
            auto hfind = [&] (const char* name) { for (const auto& t : ht) if (t.file == name) return t; return calib::Take{}; };
            int taken = (int) ht.size();
            CHECK (taken == 75, "Hybrid kit: 11 centred takes and 16 knobs at 4 positions (" + std::to_string (taken) + ")");

            writeWav (hdir.getChildFile ("bd_center.wav"), pad (calib::renderTake (hfind ("bd_center.wav"), sr), sr), sr);
            writeWav (hdir.getChildFile ("lt_center.wav"), pad (calib::renderTake (hfind ("lt_center.wav"), sr), sr), sr);
            writeWav (hdir.getChildFile ("lt_decay_080.wav"), pad (calib::renderTake (hfind ("lt_decay_000.wav"), sr), sr), sr);
            // the Analog machine's take is a different sound: it must not pass as the Hybrid kick
            auto analogKick = find ("bd_center.wav");
            writeWav (hdir.getChildFile ("bd_tune_080.wav"), pad (calib::renderTake (analogKick, sr), sr), sr);
            const auto hrep = calib::compare (hdir, M::hybrid);
            auto hline = [&] (const juce::String& file, const juce::String& what)
            {
                for (const auto& l : juce::StringArray::fromLines (hrep)) if (l.startsWith ("| " + file + " | " + what)) return l;
                return juce::String();
            };
            CHECK (hline ("lt_center.wav", "Pitch").isNotEmpty() && ! hline ("lt_center.wav", "Pitch").contains ("!")
                   && ! hline ("lt_center.wav", "Decay").contains ("!") && ! hline ("bd_center.wav", "Accent").contains ("!"),
                   "Hybrid compare: SliceLab matches itself\n" + hline ("lt_center.wav", "Pitch").toStdString() + "\n" + hline ("bd_center.wav", "Accent").toStdString());
            CHECK (hline ("lt_decay_080.wav", "Decay").contains ("!"), "Hybrid compare: a take at the wrong setting shows up (" + hline ("lt_decay_080.wav", "Decay").toStdString() + ")");
            CHECK (hline ("bd_tune_080.wav", "Pitch").contains ("!") || hline ("bd_tune_080.wav", "Decay").contains ("!"),
                   "Hybrid compare: the other machine's kick shows up\n" + hline ("bd_tune_080.wav", "Pitch").toStdString() + "\n" + hline ("bd_tune_080.wav", "Decay").toStdString());
            CHECK (hrep.contains ("Hybrid machine"), "Hybrid compare names the machine");
            hdir.deleteRecursively();
        }
    }
}
