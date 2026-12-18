// Headless checks for the chop / process engine and the sampler processor.
#include <set>
#include <sstream>
#include <iomanip>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Source/Chopper.h"
#include "../Source/SampleOps.h"
#include "../Source/Analysis.h"
#include "../Source/PluginProcessor.h"
#include "../Source/Calibration.h"
#include "../Source/SampleModel.h"
#include "../Source/Widgets.h"
#include "../Source/WaveformView.h"
#include "../Source/PadGrid.h"
#include "../Source/TuneStrip.h"
#include "../Source/BassView.h"
#include "../Source/BassPresets.h"
#include "../Source/StemExport.h"
#include "../Source/ExportPanel.h"
#include "../Source/DrumView.h"
#include "../Source/PluginEditor.h"
#include "../Source/PatternSlots.h"
#if SLICELAB_WITH_DIG
 #include "../Source/DigPage.h"
#endif
#include <cmath>
#include <algorithm>
#include <iostream>

using namespace slicelab;

static int failures = 0;
#define CHECK(cond, msg) do { if (cond) std::cout << "  ok   " << msg << "\n"; \
                              else { std::cout << "  FAIL " << msg << "\n"; ++failures; } } while (0)

static constexpr double SR = 44100.0;

/** The page selector's button for the button number written in these tests, which count the Dig
    button (Sampler 0, Dig 1, Edit 2 ... Grid 8). A build without Dig has no Dig button. */
/** The page switch's button for a page, numbered as the buttons were with Dig and the Sampler
    (0 Sampler, 1 Dig, 2 Edit ... 8 Grid). The Sampler (0) has no button now: it's the Edit page's Sample tab. */
static int pageButton (int withDigAndSampler)
{
    jassert (withDigAndSampler > 0 && withDigAndSampler != 7);   // 7 was the Patterns page: gone
    if (withDigAndSampler == 8) withDigAndSampler = 7;            // the Grid took its place
    const int i = withDigAndSampler - 1;
    return SLICELAB_WITH_DIG || i < 1 ? i : i - 1;
}

static juce::AudioBuffer<float> makeDrumLoop (const std::vector<int>& hits, int length)
{
    juce::AudioBuffer<float> b (2, length);
    b.clear();
    juce::Random rng (42);
    for (int h : hits)
        for (int i = 0; i < 6000 && h + i < length; ++i)
        {
            const float env = std::exp (-i / 900.0f);
            const float v = (rng.nextFloat() * 2.0f - 1.0f) * 0.4f * env
                          + 0.5f * env * std::sin (2.0f * juce::MathConstants<float>::pi * 80.0f * i / (float) SR);
            b.addSample (0, h + i, v);
            b.addSample (1, h + i, v);
        }
    // low background noise so silence isn't perfectly digital
    for (int i = 0; i < length; ++i) { const float n = (rng.nextFloat() - 0.5f) * 0.002f; b.addSample (0, i, n); b.addSample (1, i, n); }
    return b;
}

static juce::AudioBuffer<float> makeSine (double freq, int length)
{
    juce::AudioBuffer<float> b (1, length);
    for (int i = 0; i < length; ++i) b.setSample (0, i, 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / SR));
    return b;
}

static double estimateFreq (const juce::AudioBuffer<float>& b, int from, int to)
{
    int crossings = 0;
    for (int i = from + 1; i < to; ++i)
        if (b.getSample (0, i - 1) < 0.0f && b.getSample (0, i) >= 0.0f) ++crossings;
    return crossings * SR / (to - from);
}

// Chords of piano-like tones (fundamental + harmonics), one chord per `secondsPerChord`
static juce::AudioBuffer<float> makeChords (const std::vector<std::vector<int>>& chords, double secondsPerChord)
{
    const int per = (int) (secondsPerChord * SR);
    juce::AudioBuffer<float> b (1, per * (int) chords.size());
    b.clear();
    for (size_t c = 0; c < chords.size(); ++c)
        for (int note : chords[c])
        {
            const double f = 440.0 * std::pow (2.0, (note - 69) / 12.0);
            for (int i = 0; i < per; ++i)
            {
                const double t = i / SR, env = std::exp (-t * 1.5);
                double v = 0.0;
                for (int h = 1; h <= 4; ++h) v += std::sin (2.0 * juce::MathConstants<double>::pi * f * h * t) / (h * h);
                b.addSample (0, (int) c * per + i, (float) (0.15 * env * v));
            }
        }
    return b;
}

static std::vector<int> beatHits (double bpm, int beats, int offset = 0)
{
    std::vector<int> h;
    for (int i = 0; i < beats; ++i) h.push_back (offset + (int) std::lround (i * 60.0 / bpm * SR));
    return h;
}

// Pitch from the median cycle length: unlike counting crossings, one phase jump where two
// stretch grains meet doesn't skew it.
static double medianFreq (const juce::AudioBuffer<float>& b, int from, int to)
{
    std::vector<double> periods;
    double last = -1.0;
    for (int i = from + 1; i < to; ++i)
    {
        const float a = b.getSample (0, i - 1), c = b.getSample (0, i);
        if (a < 0.0f && c >= 0.0f)
        {
            const double x = i - 1 + a / (a - c);   // sub-sample crossing
            if (last >= 0.0) periods.push_back (x - last);
            last = x;
        }
    }
    if (periods.empty()) return 0.0;
    std::nth_element (periods.begin(), periods.begin() + (long) periods.size() / 2, periods.end());
    return SR / periods[periods.size() / 2];
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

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
                        for (int b = 0; b < 9; ++b) { sw->onChange (b); snap ("_touch_page" + juce::String (b)); }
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
                p.padBank = 4;
                padHit (0);
                CHECK (p.getSequencerUnlocked().pattern().length == 64, "banks past D program nothing");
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
                }
                // SliceBox's touch layout: 4 bars at a time, so each step stays big enough to touch
                if (ed != nullptr)
                {
                    ed->setTouchLayout (true);
                    drumSnap ("-drums-touch");
                    CHECK (drums->getBarsPerView() == 4 && cells != nullptr && cells->pages.size() == 4
                           && viewButton ("Bars 13-16") != nullptr, "the touch layout shows 4 bars at a time, in 4 views");
                    ed->setTouchLayout (false);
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


    std::cout << "Bass synth\n";
    {
        auto setParam = [] (SliceLabProcessor& p, const char* id, float v)
        {
            auto* param = p.apvts.getParameter (id);
            param->setValueNotifyingHost (param->convertTo0to1 (v));
        };
        auto getParam = [] (SliceLabProcessor& p, const char* id) { return p.apvts.getRawParameterValue (id)->load(); };
        auto run = [] (SliceLabProcessor& p, int blocks, std::function<void (int, juce::MidiBuffer&)> events)
        {
            juce::AudioBuffer<float> out (2, 512), all (2, 512 * blocks);
            for (int k = 0; k < blocks; ++k)
            {
                out.clear();
                juce::MidiBuffer m;
                if (events) events (k, m);
                p.processBlock (out, m);
                for (int c = 0; c < 2; ++c) all.copyFrom (c, k * 512, out, c, 0, 512);
            }
            return all;
        };
        auto rmsOf = [] (const juce::AudioBuffer<float>& b, int fromBlock, int numBlocks)
        {
            return b.getRMSLevel (0, fromBlock * 512, numBlocks * 512);
        };
        auto fresh = [] (SliceLabProcessor& p)
        {
            p.setPlayConfigDetails (0, 2, SR, 512);
            auto layout = p.getBusesLayout();
            layout.inputBuses.getReference (0) = juce::AudioChannelSet::disabled();
            layout.inputBuses.getReference (1) = juce::AudioChannelSet::disabled();
            p.setBusesLayout (layout);
            p.prepareToPlay (SR, 512);
        };

        {
            SliceLabProcessor p;
            fresh (p);
            CHECK (BassSynth::parameterIds (p.apvts).size() >= 50 && p.bassChannel.load() == 16, "bass parameters exist; it listens on MIDI ch 16");
            const auto silent = run (p, 10, nullptr);
            CHECK (silent.getMagnitude (0, 0, silent.getNumSamples()) == 0.0f, "silent until it gets a note");

            const auto out = run (p, 60, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0)  m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
                if (k == 40) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
            });
            CHECK (rmsOf (out, 5, 30) > 0.05f, "a note on ch 16 plays the bass on any page");
            CHECK (rmsOf (out, 50, 10) < 1.0e-4f, "and it stops after note off");

            // pitch: a plain sine (filter open) at A4 should be 440 Hz
            setParam (p, "bass_wave", 3.0f);
            setParam (p, "bass_cutoff", 20000.0f);
            setParam (p, "bass_filterEnv", 0.0f);
            setParam (p, "bass_reso", 0.0f);
            const auto tone = run (p, 100, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 69, 1.0f), 0); });
            int crossings = 0;
            for (int i = 10 * 512 + 1; i < 10 * 512 + (int) SR; ++i)
                if (tone.getSample (0, i - 1) < 0.0f && tone.getSample (0, i) >= 0.0f) ++crossings;
            CHECK (std::abs (crossings - 440) <= 2, "note 69 plays at 440 Hz (" + std::to_string (crossings) + ")");
            run (p, 1, [] (int, juce::MidiBuffer& m) { m.addEvent (juce::MidiMessage::noteOff (16, 69), 0); });

            // mono, last note priority, back to the held note
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 40, 1.0f), 0); });
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 45, 1.0f), 0); });
            CHECK (p.getBassNote() == 45, "mono: the newest key wins");
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 45), 0); });
            CHECK (p.getBassNote() == 40, "letting go goes back to the key still held");
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 40), 0); });
            CHECK (p.getBassNote() == -1, "and off when no key is held");

            // Octave dial: the A key on Live's computer keyboard plays C3 (60); -2 octaves makes it C1
            setParam (p, "bass_octave", -2.0f);
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 60, 1.0f), 0); });
            CHECK (p.getBassNote() == 36, "Octave -2 plays key C3 as C1 (" + std::to_string (p.getBassNote()) + ")");
            setParam (p, "bass_octave", 4.0f);
            run (p, 1, nullptr);
            CHECK (p.getBassNote() == 108, "turning the dial moves the held note too (+4 octaves)");
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 60), 0); });
            CHECK (p.getBassNote() == -1, "note off still stops it");
            setParam (p, "bass_octave", -2.0f);
            bass_presets::apply (p.apvts, { "Deep Sub", true, {} });
            CHECK (juce::roundToInt (getParam (p, "bass_octave")) == -2, "loading a preset keeps your Octave setting");
            setParam (p, "bass_octave", 0.0f);
            bass_presets::apply (p.apvts, { "Init Bass", true, {} });
            setParam (p, "bass_wave", 3.0f);
            setParam (p, "bass_cutoff", 20000.0f);
            setParam (p, "bass_filterEnv", 0.0f);
            setParam (p, "bass_reso", 0.0f);

            // pad routing: only on the Bass page, offset by the pad bank
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (p.getBassNote() == -1, "pads (ch 1) don't play the bass on the sample pages");
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (1, 36), 0); });
            p.viewMode = SliceLabProcessor::kBassPage;
            p.padBank = 1;
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (p.getBassNote() == 52, "on the Bass page, pad 1 in bank B plays E2 (" + std::to_string (p.getBassNote()) + ")");
            p.padBank = 0;
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (1, 36), 0); });
            CHECK (p.getBassNote() == -1, "note off still stops it after the bank changed");

            // amp decay below 100% fades a held note (measured with Master at 0 dB)
            setParam (p, "master", 0.0f);
            setParam (p, "bass_ampDecay", 10.0f);
            const auto dec = run (p, 120, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 48, 1.0f), 0); });
            CHECK (rmsOf (dec, 1, 4) > 0.05f && rmsOf (dec, 110, 10) < 1.0e-3f, "Amp decay fades out a held note");
            run (p, 1, [] (int, juce::MidiBuffer& m) { m.addEvent (juce::MidiMessage::noteOff (16, 48), 0); });

            // state
            setParam (p, "bass_cutoff", 321.0f);
            p.bassChannel = 9;
            p.bassPresetName = "My bass";
            juce::MemoryBlock st;
            p.getStateInformation (st);
            SliceLabProcessor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            CHECK (std::abs (getParam (q, "bass_cutoff") - 321.0f) < 1.0f && q.bassChannel.load() == 9 && q.bassPresetName == "My bass"
                   && q.viewMode.load() == SliceLabProcessor::kBassPage, "bass settings, channel, preset name and the page are saved");
        }

        // the compressor: on its own settings it beefs the bass up (a little louder, denser, grittier),
        // rather than turning it down
        {
            const auto take = [&] (bool comp, float thresh, float ratio, float output)
            {
                SliceLabProcessor p;
                fresh (p);
                setParam (p, "bass_compOn", comp ? 1.0f : 0.0f);
                setParam (p, "bass_compThresh", thresh);
                setParam (p, "bass_compRatio", ratio);
                setParam (p, "bass_compOutput", output);
                return run (p, 400, [] (int k, juce::MidiBuffer& m)
                {
                    // a bassline: notes of different velocities, some short, some held
                    const int n = k / 25, at = k % 25;
                    const int note = 33 + (n * 5) % 12;
                    const float vel = n % 3 == 0 ? 1.0f : n % 3 == 1 ? 0.55f : 0.8f;
                    if (at == 0) m.addEvent (juce::MidiMessage::noteOn (16, note, vel), 0);
                    if (at == (n % 2 ? 6 : 20)) m.addEvent (juce::MidiMessage::noteOff (16, note), 0);
                });
            };
            const auto stats = [] (const juce::AudioBuffer<float>& b, float& rmsDb, float& peak, float& bright)
            {
                const float* x = b.getReadPointer (0);
                double e = 0.0, d = 0.0;
                peak = 0.0f;
                for (int i = 1; i < b.getNumSamples(); ++i)
                {
                    e += (double) x[i] * x[i];
                    d += (double) (x[i] - x[i - 1]) * (x[i] - x[i - 1]);
                    peak = juce::jmax (peak, std::abs (x[i]));
                }
                rmsDb = (float) (10.0 * std::log10 (e / b.getNumSamples() + 1.0e-20));
                bright = (float) std::sqrt (d / juce::jmax (1.0e-20, e));   // more harmonics: more of the signal in its changes
            };
            const auto off = take (false, -18.0f, 4.0f, 0.0f), on = take (true, -18.0f, 4.0f, 0.0f), hard = take (true, -40.0f, 20.0f, 0.0f);
            float offDb, offPeak, offBright, onDb, onPeak, onBright, hDb, hPeak, hBright;
            stats (off, offDb, offPeak, offBright);
            stats (on, onDb, onPeak, onBright);
            stats (hard, hDb, hPeak, hBright);
            CHECK (onDb - offDb > 1.0f && onDb - offDb < 4.0f && onPeak < 0.5f,
                   "on its own settings the compressor makes the bass a little louder (" + std::to_string (onDb - offDb) + " dB), not quieter");
            CHECK (onBright > offBright * 1.04f && hBright > onBright, "it adds grit (harmonics), more the harder it compresses");
            CHECK (hDb - offDb > -1.5f && hDb - offDb < 4.0f && hPeak < 0.5f,
                   "compressing hard (-40 dB, 20:1) keeps the level (" + std::to_string (hDb - offDb) + " dB) instead of dropping it");
            if (auto path = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); path.isNotEmpty())
                for (auto [buf, name] : { std::pair { &off, "off" }, std::pair { &on, "on" }, std::pair { &hard, "hard" } })
                {
                    juce::File f (path + "-bass-comp-" + name + ".wav");
                    f.deleteFile();
                    juce::WavAudioFormat wav;
                    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (f), SR, 2, 24, {}, 0));
                    if (w != nullptr) w->writeFromAudioSampleBuffer (*buf, 0, buf->getNumSamples());
                    std::cout << "  wrote " << f.getFullPathName() << "\n";
                }
        }

        // worst-case settings stay finite and bounded
        {
            SliceLabProcessor p;
            fresh (p);
            for (auto id : { "bass_chorusOn", "bass_delayOn", "bass_compOn", "bass_hypeOn" }) setParam (p, id, 1.0f);
            setParam (p, "bass_boost", 48.0f); setParam (p, "bass_reso", 100.0f); setParam (p, "bass_drive", 100.0f);
            setParam (p, "bass_delayFeedback", 100.0f); setParam (p, "bass_delayReso", 100.0f); setParam (p, "bass_hypeLow", 100.0f);
            setParam (p, "bass_hypeHigh", 100.0f); setParam (p, "bass_compOutput", 30.0f); setParam (p, "bass_level", 6.0f);
            setParam (p, "bass_sub", 100.0f); setParam (p, "bass_fifth", 100.0f); setParam (p, "bass_pitchMod", 100.0f);
            const auto out = run (p, 600, [] (int k, juce::MidiBuffer& m)
            {
                if (k % 40 == 0) m.addEvent (juce::MidiMessage::noteOn (16, 24 + (k / 40) * 5, 1.0f), 0);
                if (k % 40 == 30) m.addEvent (juce::MidiMessage::noteOff (16, 24 + (k / 40) * 5), 0);
            });
            bool finite = true;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < out.getNumSamples(); ++i) finite = finite && std::isfinite (out.getSample (c, i));
            // every gain at full adds up to about +48 dB, so it's loud, but it mustn't run away
            const float early = out.getMagnitude (0, 100 * 512), late = out.getMagnitude (500 * 512, 100 * 512);
            CHECK (finite && late < early * 2.0f + 1.0f && late < 300.0f,
                   "every effect at full stays finite and doesn't run away (peak " + std::to_string (out.getMagnitude (0, out.getNumSamples())) + ")");
        }

        // presets
        {
            SliceLabProcessor p;
            fresh (p);
            int good = 0, total = 0;
            for (const auto& e : bass_presets::list())
            {
                if (! e.factory) continue;
                ++total;
                bass_presets::apply (p.apvts, e);
                const auto out = run (p, 40, [] (int k, juce::MidiBuffer& m)
                {
                    if (k == 0)  m.addEvent (juce::MidiMessage::noteOn (16, 36, 0.9f), 0);
                    if (k == 20) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                });
                const float peak = out.getMagnitude (0, out.getNumSamples());
                if (peak > 0.02f && peak < 4.0f) ++good;
                else std::cout << "    preset " << e.name << " peak " << peak << "\n";
                run (p, 200, nullptr);   // let the delay die away
            }
            CHECK (total >= 10 && good == total, "all " + std::to_string (total) + " factory presets play at a sane level");

            bass_presets::apply (p.apvts, { "Acid Line", true, {} });
            CHECK (getParam (p, "bass_reso") > 80.0f && getParam (p, "bass_retrig") < 0.5f && std::abs (getParam (p, "bass_hp") - 10.0f) < 0.01f,
                   "a preset sets its values and resets the rest");

            auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("slicelab_bass_test");
            dir.createDirectory();
            auto f = dir.getChildFile ("Wobble.slbass");
            f.replaceWithText ("<SLICELAB_BASS name=\"Wobble\" bass_cutoff=\"555\" bass_wave=\"2\"/>");
            CHECK (bass_presets::loadFile (p.apvts, f) == "Wobble" && std::abs (getParam (p, "bass_cutoff") - 555.0f) < 1.0f
                   && std::abs (getParam (p, "bass_reso") - 20.0f) < 0.01f, "a preset file loads (missing values go to defaults)");
            dir.deleteRecursively();
        }

        // LFO
        {
            SliceLabProcessor p;
            fresh (p);
            bool allExist = true;
            for (const auto& t : BassSynth::lfoTargets()) allExist = allExist && p.apvts.getParameter (t.id) != nullptr;
            CHECK (allExist && BassSynth::lfoTargets().size() >= 40, "every LFO target is a bass parameter");

            // a slow square LFO on Level: loud for half a cycle, quiet for the other half
            setParam (p, "bass_lfoSync", 0.0f);
            setParam (p, "bass_lfoRate", 1.0f);
            setParam (p, "bass_lfoShape", 4.0f);
            setParam (p, "bass_lfoRetrig", 1.0f);
            auto hold = [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0); };
            const auto plain = run (p, 86, hold);
            const float plainRatio = rmsOf (plain, 5, 30) / juce::jmax (1.0e-6f, rmsOf (plain, 50, 30));
            p.bassUiNote (36, 0.0f); run (p, 40, nullptr);

            setParam (p, "bass_lfoTarget1", (float) BassSynth::lfoTargetIndex ("bass_level"));
            setParam (p, "bass_lfoAmount1", 100.0f);
            const auto moved = run (p, 86, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                if (k == 1) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
            });
            const float movedRatio = rmsOf (moved, 6, 30) / juce::jmax (1.0e-6f, rmsOf (moved, 51, 30));
            CHECK (plainRatio > 0.8f && plainRatio < 1.25f, "unmapped, the LFO leaves the sound alone (" + std::to_string (plainRatio) + ")");
            CHECK (movedRatio > 8.0f, "mapped to Level, a square LFO makes it loud then quiet (" + std::to_string (movedRatio) + ")");
            CHECK (std::abs (getParam (p, "bass_level")) < 0.001f, "the Level knob itself stays where it was");

            setParam (p, "bass_lfoAmount1", -100.0f);
            const auto flipped = run (p, 86, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                if (k == 1) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
            });
            CHECK (rmsOf (flipped, 6, 30) < rmsOf (flipped, 51, 30) * 0.125f, "a negative amount moves it the other way");
            CHECK (p.getBassSynth().getLfoPhase (0) > 0.9f || p.getBassSynth().getLfoPhase (0) < 0.1f, "Retrig restarts the cycle with each note");

            setParam (p, "bass_lfoDepth", 0.0f);
            const auto none = run (p, 86, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                if (k == 1) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
            });
            const float noneRatio = rmsOf (none, 6, 30) / juce::jmax (1.0e-6f, rmsOf (none, 51, 30));
            CHECK (noneRatio > 0.8f && noneRatio < 1.25f, "Depth 0 stops the LFO moving anything");

            // LFO 2 on its own does the same
            setParam (p, "bass_lfoTarget1", 0.0f);
            setParam (p, "bass_lfo2Sync", 0.0f);
            setParam (p, "bass_lfo2Rate", 1.0f);
            setParam (p, "bass_lfo2Shape", 4.0f);
            setParam (p, "bass_lfo2Retrig", 1.0f);
            setParam (p, "bass_lfo2Target1", (float) BassSynth::lfoTargetIndex ("bass_level"));
            setParam (p, "bass_lfo2Amount1", 100.0f);
            const auto second = run (p, 86, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                if (k == 1) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
            });
            const float secondRatio = rmsOf (second, 6, 30) / juce::jmax (1.0e-6f, rmsOf (second, 51, 30));
            CHECK (secondRatio > 8.0f, "LFO 2 moves its own target (" + std::to_string (secondRatio) + ")");
            setParam (p, "bass_lfo2Target1", 0.0f);

            // mapping from the page: first free slot, undo takes it back, unmapping clears it
            setParam (p, "bass_lfoTarget1", 0.0f);
            p.viewMode = SliceLabProcessor::kBassPage;
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            BassView* bv = nullptr;
            for (auto* c : ed->getChildren()) if ((bv = dynamic_cast<BassView*> (c)) != nullptr) break;
            CHECK (bv != nullptr, "the Bass page is there");
            if (bv != nullptr)
            {
                setParam (p, "bass_lfoAmount1", -20.0f);
                CHECK (bv->mapToLfo (0, "bass_cutoff") && juce::roundToInt (getParam (p, "bass_lfoTarget1")) == BassSynth::lfoTargetIndex ("bass_cutoff")
                       && std::abs (getParam (p, "bass_lfoAmount1") - 50.0f) < 0.01f, "Map puts LP cutoff in slot 1 at 50%");
                bv->mapToLfo (0, "bass_reso");
                CHECK (juce::roundToInt (getParam (p, "bass_lfoTarget2")) == BassSynth::lfoTargetIndex ("bass_reso"), "the next target goes in slot 2");
                bv->mapToLfo (0, "bass_cutoff");
                CHECK (juce::roundToInt (getParam (p, "bass_lfoTarget3")) == 0, "mapping the same knob twice doesn't take another slot");
                p.undo();
                CHECK (juce::roundToInt (getParam (p, "bass_lfoTarget2")) == 0 && juce::roundToInt (getParam (p, "bass_lfoTarget1")) > 0, "undo takes a mapping back");
                bv->unmapLfo (0, "bass_cutoff");
                CHECK (juce::roundToInt (getParam (p, "bass_lfoTarget1")) == 0, "removing a mapping frees its slot");
                for (const char* id : { "bass_cutoff", "bass_reso", "bass_drive", "bass_sub" }) bv->mapToLfo (0, id);
                CHECK (! bv->mapToLfo (0, "bass_fifth"), "only 4 things at once");
                CHECK (! bv->mapToLfo (0, "bass_chorusOn"), "on/off buttons aren't LFO targets");
                bv->mapToLfo (1, "bass_cutoff");
                CHECK (juce::roundToInt (getParam (p, "bass_lfo2Target1")) == BassSynth::lfoTargetIndex ("bass_cutoff")
                       && juce::roundToInt (getParam (p, "bass_lfoTarget1")) == BassSynth::lfoTargetIndex ("bass_cutoff"),
                       "LFO 2 has its own slots: it can move a knob LFO 1 already moves");
                bv->mapToLfo (1, "bass_fifth");
                CHECK (juce::roundToInt (getParam (p, "bass_lfo2Target2")) == BassSynth::lfoTargetIndex ("bass_fifth"), "LFO 2 takes targets LFO 1 has no room for");
                bv->unmapLfo (1, "bass_cutoff");
                CHECK (juce::roundToInt (getParam (p, "bass_lfo2Target1")) == 0 && juce::roundToInt (getParam (p, "bass_lfoTarget1")) > 0,
                       "removing it from LFO 2 leaves LFO 1's mapping");
                bv->setMapping (0);
                CHECK (bv->isMapping(), "Map turns mapping mode on");
                bv->showFx (true);
                CHECK (! bv->isMapping(), "switching to FX ends mapping mode");
            }
        }

        // the Bass page's step row: draw notes, select one, a key sets its pitch, recorded notes go on the grid
        {
            SliceLabProcessor p;
            fresh (p);
            p.viewMode = SliceLabProcessor::kBassPage;
            p.editSequencer ([] (seq::Sequencer& s)
            {
                // the pattern on screen holds drums: bass notes must start their own pattern
                s.patterns[0].lanes = seq::Sequencer::defaultLanes();
                s.patterns[0].lanes[1].steps[0].on = true;
            }, false);
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            ed->setSize (1100, 880);
            BassView* bv = nullptr;
            for (auto* c : ed->getChildren()) if ((bv = dynamic_cast<BassView*> (c)) != nullptr) break;
            BassSteps* strip = nullptr;
            if (bv) for (auto* c : bv->getChildren()) if ((strip = dynamic_cast<BassSteps*> (c)) != nullptr) break;
            StepCells* cells = nullptr;
            if (strip) for (auto* c : strip->getChildren()) if ((cells = dynamic_cast<StepCells*> (c)) != nullptr) break;
            CHECK (cells != nullptr && cells->getWidth() > 200 && cells->getHeight() > 20, "the Bass page has a step row");
            if (cells != nullptr)
            {
                auto& s = p.getSequencerUnlocked();
                const auto cellPoint = [cells] (int step)
                {
                    const float w = (float) cells->getWidth() / 16.0f;
                    return juce::Point<float> (w * (float) step + w * 0.5f - 6.0f, 10.0f);
                };
                const auto mouse = [cells] (juce::Point<float> pt, bool down)
                {
                    const auto time = juce::Time::getCurrentTime();
                    const juce::MouseEvent ev (juce::Desktop::getInstance().getMainMouseSource(), pt, juce::ModifierKeys::leftButtonModifier,
                                               {}, {}, {}, {}, {}, cells, cells, time, pt, time, 1, false);
                    if (down) cells->mouseDown (ev); else cells->mouseUp (ev);
                };
                const auto click = [&] (int step) { mouse (cellPoint (step), true); mouse (cellPoint (step), false); };
                const auto bassLane = [&s]() -> const seq::Lane*
                {
                    for (const auto& l : s.pattern().lanes) if (l.kind == seq::LaneKind::bass) return &l;
                    return nullptr;
                };

                click (0);
                const auto* lane = bassLane();
                CHECK (&s.pattern() == &s.bassWork && lane != nullptr && lane->steps[0].on && lane->steps[0].note == 36
                       && seq::partsOf (s.patterns[0]).size() == 1 && seq::partsOf (s.patterns[0]).front().kind == seq::RowKind::drums,
                       "a bass note goes into the Bass page's working pattern and leaves the drum pattern alone");
                CHECK (cells->getSelectedStep() == 0, "a new note is selected");
                CHECK (cells->keyPitch (43) && bassLane()->steps[0].note == 43, "a key played sets the selected note's pitch");
                click (4);
                CHECK (bassLane()->steps[4].on && bassLane()->steps[4].note == 43 && cells->getSelectedStep() == 4,
                       "the next note takes the pitch before it and is selected");
                click (0);
                CHECK (bassLane()->steps[0].on && cells->getSelectedStep() == 0, "the first click on a note selects it, without removing it");
                click (0);
                CHECK (! bassLane()->steps[0].on && cells->getSelectedStep() < 0, "a second click removes it");
                CHECK (! cells->keyPitch (50), "with nothing selected a key changes nothing");

                // a recorded note: played timing and hold; changing its pitch puts it on the grid
                p.editSequencer ([] (seq::Sequencer& sq)
                {
                    for (auto& l : sq.pattern().lanes)
                        if (l.kind == seq::LaneKind::bass)
                        {
                            l.steps[8].on = true;
                            l.steps[8].note = 40;
                            seq::StepHit hit;
                            hit.step = 8; hit.phase = 0.3; hit.holdBeats = 0.5; hit.note = 40; hit.velocity = 0.7f;
                            l.addHit (hit);
                        }
                }, false);
                click (8);
                CHECK (cells->getSelectedStep() == 8 && bassLane()->hitsAt (8).size() == 1, "selecting a recorded note keeps its timing");
                cells->keyPitch (45);
                CHECK (bassLane()->hitsAt (8).empty() && bassLane()->steps[8].note == 45 && bassLane()->steps[8].ties == 2,
                       "re-pitching a recorded note puts it on the grid, keeping its length (2 steps)");
                p.undo();
                CHECK (bassLane()->hitsAt (8).size() == 1 && bassLane()->steps[8].note == 40, "undo brings the recorded note back");

                // a key or pad on the bass channel counts as a key press for the step row
                int note = -1;
                const uint32_t before = p.getBassKeyPresses (note);
                run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 38, (juce::uint8) 100), 0); });
                const uint32_t after = p.getBassKeyPresses (note);
                CHECK (after == before + 1 && note == 38, "a bass key press reaches the step row");

                // the page buttons: past the end of the pattern they lengthen it
                std::vector<juce::TextButton*> pg;
                for (auto* c : strip->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText().contains ("-")) pg.push_back (b);
                const auto shown = [&] { juce::String t; for (auto* b : pg) t << (b->getToggleState() ? "1" : "0"); return t; };
                const int notesBefore = (int) std::count_if (bassLane()->steps.begin(), bassLane()->steps.end(), [] (const seq::Step& st) { return st.on; });
                CHECK (pg.size() == 4 && s.pattern().length == 16 && pg[1]->isEnabled() && pg[3]->isEnabled() && shown() == "1000",
                       "a 16-step bassline: 17-32 to 49-64 can be pressed, to lengthen it");
                pg[1]->onClick();
                CHECK (s.pattern().length == 32 && shown() == "1100"
                       && (int) std::count_if (bassLane()->steps.begin(), bassLane()->steps.end(), [] (const seq::Step& st) { return st.on; }) == notesBefore,
                       "17-32 makes it 32 steps and shows them, keeping its notes: " + juce::String (s.pattern().length) + " " + shown());
                pg[1]->onClick();
                CHECK (s.pattern().length == 32 && shown() == "1000", "pressed again it hides them, as before (the length stays)");
                pg[1]->onClick();
                CHECK (s.pattern().length == 32 && shown() == "1100", "and shows them again");
                pg[3]->onClick();
                CHECK (s.pattern().length == 64 && shown() == "1111", "49-64 makes it 64 steps: " + shown());
                p.undo();
                strip->tick();
                CHECK (s.pattern().length == 32, "one Undo takes it back to 32");
            }
        }

        if (auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); snapshotPath.isNotEmpty())
        {
            SliceLabProcessor sp;
            fresh (sp);
            sp.viewMode = SliceLabProcessor::kBassPage;
            sp.padBank = 0;
            setParam (sp, "bass_sub", 30.0f);
            sp.editSequencer ([] (seq::Sequencer& sq)
            {
                auto& pat = sq.pattern();
                pat.lanes.clear();
                pat.length = 32;
                seq::Lane l;
                l.kind = seq::LaneKind::bass;
                const int notes[][3] { { 0, 36, 2 }, { 3, 36, 1 }, { 4, 48, 1 }, { 6, 39, 1 }, { 8, 41, 3 }, { 12, 43, 1 }, { 14, 46, 1 } };
                for (auto& n : notes) { l.steps[(size_t) n[0]].on = true; l.steps[(size_t) n[0]].note = (uint8_t) n[1]; l.steps[(size_t) n[0]].ties = (uint8_t) n[2]; }
                seq::StepHit hit; hit.step = 6; hit.phase = 0.2; hit.holdBeats = 0.25; hit.note = 39;
                l.addHit (hit);
                pat.lanes.push_back (l);
            }, false);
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
            for (auto* c : ed->getChildren())
                if (auto* bv = dynamic_cast<BassView*> (c)) { bv->mapToLfo (0, "bass_cutoff"); bv->mapToLfo (0, "bass_delayMix"); bv->mapToLfo (1, "bass_reso"); bv->mapToLfo (1, "bass_cutoff"); bv->tick(); }
            snap ("_bass");
            for (auto* c : ed->getChildren())
                if (auto* bv = dynamic_cast<BassView*> (c)) { bv->setMapping (0); }
            snap ("_bassmap");
            for (auto* c : ed->getChildren())
                if (auto* bv = dynamic_cast<BassView*> (c)) { bv->showFx (true); bv->tick(); }
            snap ("_bassfx");
        }
    }

    std::cout << "Hi-hat decay controls\n";
    {
        SliceLabProcessor p;
        constexpr double rate = 48000.0;
        auto renderHat = [&] (int voice)
        {
            // Use a fresh circuit so the free-running filter state matches across hits.
            DrumSynth drums;
            drums.attach (p.apvts);
            drums.prepare (rate);
            std::vector<float> left ((size_t) (rate * 0.12)), right (left.size());
            drums.trigger (voice, false);
            drums.render (left.data(), right.data(), (int) left.size());
            return left;
        };
        auto tailLevel = [] (const std::vector<float>& samples)
        {
            double squares = 0.0;
            for (size_t i = (size_t) (rate * 0.012); i < (size_t) (rate * 0.075); ++i)
                squares += samples[i] * samples[i];
            return std::sqrt (squares);
        };
        for (const bool hybrid : { false, true })
        {
            const auto machine = std::string (hybrid ? "Hybrid " : "Analog ");
            p.apvts.getParameter ("drum_hybrid")->setValueNotifyingHost (hybrid ? 1.0f : 0.0f);
            p.viewMode = SliceLabProcessor::kDrumPage;
            std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
            auto countVisibleDecay = [] (auto&& self, juce::Component& parent) -> int
            {
                int count = 0;
                for (auto* child : parent.getChildren())
                {
                    if (! child->isVisible()) continue;
                    if (auto* knob = dynamic_cast<ParamKnob*> (child);
                        knob && knob->getTooltip().startsWith ("Hi-hat decay:")) ++count;
                    count += self (self, *child);
                }
                return count;
            };
            CHECK (countVisibleDecay (countVisibleDecay, *editor) == 2, machine + "shows both hat Decay knobs");
            for (const int voice : { DrumSynth::openHat, DrumSynth::closedHat })
            {
                const int other = voice == DrumSynth::openHat ? DrumSynth::closedHat : DrumSynth::openHat;
                auto* decay = p.apvts.getParameter (DrumSynth::hatDecayParamId (voice, hybrid));
                const auto label = machine + DrumSynth::voiceName (voice).toStdString();
                CHECK (decay != nullptr && juce::approximatelyEqual (decay->getValue(), 1.0f), label + " defaults to 100%");
                if (decay == nullptr) continue;
                const auto full = renderHat (voice);
                const auto otherFull = renderHat (other);
                decay->setValueNotifyingHost (0.5f);
                const auto middle = renderHat (voice);
                decay->setValueNotifyingHost (0.0f);
                const auto shortHit = renderHat (voice);
                const auto attackEnd = shortHit.begin() + (int) (rate * 0.002);
                CHECK (std::equal (shortHit.begin(), attackEnd, full.begin())
                       && tailLevel (shortHit) < 0.07 * tailLevel (full)
                       && tailLevel (shortHit) < tailLevel (middle)
                       && tailLevel (middle) < tailLevel (full),
                       label + " retains the attack and shortens the tail");
                CHECK (renderHat (other) == otherFull, label + " decay leaves the other hat alone");
                decay->setValueNotifyingHost (1.0f);
                CHECK (renderHat (voice) == full, label + " returns to the original sound at 100%");
            }
        }
    }

    std::cout << "Drums and sequencer\n";
    {
        struct TestHead : juce::AudioPlayHead
        {
            double ppq = 0.0, bpm = 120.0;
            bool playing = true;
            juce::Optional<PositionInfo> getPosition() const override
            {
                PositionInfo i;
                i.setBpm (bpm);
                i.setPpqPosition (ppq);
                i.setIsPlaying (playing);
                return i;
            }
        };
        auto setParam = [] (SliceLabProcessor& p, const juce::String& id, float v)
        {
            auto* param = p.apvts.getParameter (id);
            param->setValueNotifyingHost (param->convertTo0to1 (v));
        };
        auto fresh = [] (SliceLabProcessor& p)
        {
            p.setPlayConfigDetails (0, 2, SR, 512);
            auto layout = p.getBusesLayout();
            layout.inputBuses.getReference (0) = juce::AudioChannelSet::disabled();
            layout.inputBuses.getReference (1) = juce::AudioChannelSet::disabled();
            p.setBusesLayout (layout);
            p.prepareToPlay (SR, 512);
        };
        // runs blocks; head (if any) advances with the audio
        auto run = [] (SliceLabProcessor& p, int blocks, std::function<void (int, juce::MidiBuffer&)> events, TestHead* head = nullptr)
        {
            juce::AudioBuffer<float> out (2, 512), all (2, 512 * blocks);
            for (int k = 0; k < blocks; ++k)
            {
                out.clear();
                juce::MidiBuffer m;
                if (events) events (k, m);
                p.processBlock (out, m);
                if (head != nullptr && head->playing) head->ppq += 512.0 / SR * head->bpm / 60.0;
                for (int c = 0; c < 2; ++c) all.copyFrom (c, k * 512, out, c, 0, 512);
            }
            return all;
        };
        auto firstSound = [] (const juce::AudioBuffer<float>& b, int from = 0)
        {
            for (int i = from; i < b.getNumSamples(); ++i)
                if (std::abs (b.getSample (0, i)) > 1.0e-3f) return i;
            return -1;
        };
        auto hitsOf = [] (SliceLabProcessor& p, int v) { return (int) p.getDrumHitCount (v); };
        auto clearPattern = [] (SliceLabProcessor& p)
        {
            p.editSequencer ([] (seq::Sequencer& s) { for (auto& l : s.pattern().lanes) l.clear(); });
        };
        auto setStep = [] (SliceLabProcessor& p, int lane, int step, std::function<void (seq::Step&)> fn = nullptr)
        {
            p.editSequencer ([=] (seq::Sequencer& s)
            {
                auto& st = s.pattern().lanes[(size_t) lane].steps[(size_t) step];
                st.on = true;
                if (fn) fn (st);
            });
        };
        constexpr int bdLane = 1, sdLane = 2, accentLane = 0;   // default lanes: Accent, then BD, SD ...
        const int stepLen = (int) std::lround (0.25 * 60.0 / 120.0 * SR);   // a 1/16 at 120 BPM

        // The voices against the TR-808 service manual's voice checking table (p.14): pitch,
        // decay (to 1/10 of the peak, as the manual measures it) and normal / accent heights.
        {
            SliceLabProcessor p;
            DrumSynth ds;
            ds.attach (p.apvts);
            constexpr double fs = 48000.0;
            ds.prepare (fs);
            auto play = [&] (int v, bool accent, double seconds)
            {
                ds.reset();
                const int n = (int) (seconds * fs);
                std::vector<float> l ((size_t) n), r ((size_t) n);
                ds.trigger (v, accent);
                ds.render (l.data(), r.data(), n);
                return l;
            };
            auto peakOf = [] (const std::vector<float>& x) { float m = 0; for (auto s : x) m = std::max (m, std::abs (s)); return m; };
            auto decayOf = [&] (const std::vector<float>& x)   // from the loudest moment until the level (peak over 25 ms) last reaches 1/10 of it
            {
                const size_t w = (size_t) (0.025 * fs), hop = (size_t) (0.001 * fs);
                std::vector<float> env;
                for (size_t i = 0; i + w <= x.size(); i += hop)
                {
                    float e = 0.0f;
                    for (size_t j = i; j < i + w; ++j) e = std::max (e, std::abs (x[j]));
                    env.push_back (e);
                }
                size_t at = 0;
                for (size_t i = 0; i < env.size(); ++i) if (env[i] > env[at]) at = i;
                size_t last = at;
                for (size_t i = at; i < env.size(); ++i) if (env[i] >= 0.1f * env[at]) last = i;
                return (double) (last - at) * (double) hop / fs;
            };
            auto pitchOf = [&] (const std::vector<float>& x, double from, double to, double lo, double hi)
            {
                const int a = (int) (from * fs), b = std::min ((int) x.size(), (int) (to * fs));
                double best = 0.0, bestF = 0.0;
                for (double f = lo; f < hi; f *= 1.002)
                {
                    const double w = juce::MathConstants<double>::twoPi * f / fs;
                    double cr = 1, ci = 0, re = 0, im = 0;
                    const double rr = std::cos (w), ri = std::sin (w);
                    for (int i = a; i < b; ++i)
                    {
                        const double win = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (i - a) / (b - a));
                        re += x[(size_t) i] * win * cr; im += x[(size_t) i] * win * ci;
                        const double t = cr * rr - ci * ri; ci = cr * ri + ci * rr; cr = t;
                    }
                    if (re * re + im * im > best) { best = re * re + im * im; bestF = f; }
                }
                return bestF;
            };
            auto setP = [&] (const juce::String& id, float v) { auto* q = p.apvts.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };

            // Hats: Tune (an addition) raises the pitch; zero crossings per second over the first 40 ms
            {
                auto zcr = [&] (const std::vector<float>& x)
                {
                    int z = 0;
                    for (size_t i = 1; i < (size_t) (0.04 * fs); ++i) if ((x[i - 1] < 0) != (x[i] < 0)) ++z;
                    return z / 0.04;
                };
                if (auto dump = juce::SystemStats::getEnvironmentVariable ("SLICELAB_HATDUMP", {}); dump.isNotEmpty())
                    for (int v : { (int) DrumSynth::openHat, (int) DrumSynth::closedHat })
                    {
                        DrumSynth fresh;
                        fresh.attach (p.apvts);
                        fresh.prepare (fs);
                        std::vector<float> l ((size_t) (0.5 * fs)), r (l.size());
                        fresh.trigger (v, false);
                        fresh.render (l.data(), r.data(), (int) l.size());
                        juce::File (dump + "_" + DrumSynth::voiceId (v)).replaceWithData (l.data(), l.size() * sizeof (float));
                    }
                for (int v : { (int) DrumSynth::openHat, (int) DrumSynth::closedHat })
                {
                    const juce::String id = "drum_" + DrumSynth::voiceId (v) + "_tune";
                    CHECK (p.apvts.getParameter (id) != nullptr, "hats have a Tune knob");
                    if (p.apvts.getParameter (id) == nullptr) continue;
                    setP (id, 0.0f);
                    const double lo = zcr (play (v, false, 0.1));
                    setP (id, 50.0f);
                    const double mid = zcr (play (v, false, 0.1));
                    setP (id, 100.0f);
                    const double hi = zcr (play (v, false, 0.1));
                    setP (id, 50.0f);
                    CHECK (lo < 0.85 * mid && mid < 0.85 * hi, DrumSynth::voiceName (v, false).toStdString() + ": Tune raises the pitch ("
                           + std::to_string ((int) lo) + " / " + std::to_string ((int) mid) + " / " + std::to_string ((int) hi) + " crossings/s)");
                }
            }

            // The manual's figures (mid settings; pitch 0 = not listed). The snare is built with the
            // production parts the schematic marks as changed; the table's 238 / 476 Hz are the early
            // parts, so it's checked at the production pitch (173 Hz) instead. The rim shot lists
            // 1667 and 455 Hz: the louder one here is the 455.
            struct Row { const char* name; int v; bool alt; double pitch, decayMs, vpp, vppAccent, fLo, fHi, from, to; };
            const Row rows[]
            {
                { "BD", DrumSynth::kick,      false, 56,   300, 3.5, 10, 30, 200, 0.03, 0.15 },
                { "SD", DrumSynth::snare,     false, 173,  60,  3.0, 10, 100, 600, 0.005, 0.06 },
                { "LT", DrumSynth::lowTom,    false, 90,   200, 3.5, 12, 50, 300, 0.01, 0.15 },
                { "LC", DrumSynth::lowTom,    true,  185,  180, 3.5, 12, 80, 400, 0.01, 0.15 },
                { "MT", DrumSynth::midTom,    false, 135,  130, 3.0, 11, 60, 400, 0.01, 0.12 },
                { "MC", DrumSynth::midTom,    true,  280,  100, 3.0, 10, 100, 600, 0.01, 0.1 },
                { "HT", DrumSynth::hiTom,     false, 185,  100, 3.5, 12, 80, 500, 0.01, 0.1 },
                { "HC", DrumSynth::hiTom,     true,  400,  80,  3.5, 12, 150, 900, 0.005, 0.08 },
                { "RS", DrumSynth::rim,       false, 455,  10,  3.0, 10, 200, 4000, 0.0005, 0.008 },
                { "CL", DrumSynth::rim,       true,  2500, 25,  2.5, 8,  1000, 5000, 0.001, 0.03 },
                { "CP", DrumSynth::clap,      false, 0,    100, 2.0, 6,  0, 0, 0, 0 },
                { "MA", DrumSynth::clap,      true,  0,    30,  3.0, 5,  0, 0, 0, 0 },
                { "CB", DrumSynth::cowbell,   false, 800,  50,  3.5, 12, 300, 1500, 0.005, 0.06 },
                { "CY", DrumSynth::cymbal,    false, 0,    800, 3.5, 7,  0, 0, 0, 0 },
                { "OH", DrumSynth::openHat,   false, 0,    450, 3.5, 7,  0, 0, 0, 0 },
                { "CH", DrumSynth::closedHat, false, 0,    50,  3.0, 6,  0, 0, 0, 0 },
            };
            std::ostringstream rep;
            rep.setf (std::ios::fixed);
            bool pitchOk = true, decayOk = true, levelOk = true, accentOk = true;
            setP ("drum_accent", 100.0f);
            setP ("drum_cy_decay", 50.0f);
            setP ("drum_oh_decay", 50.0f);
            const double bdPeak = peakOf (play (DrumSynth::kick, false, 1.0));   // 3.5 Vpp in the table
            for (const auto& r : rows)
            {
                if (DrumSynth::hasAltSound (r.v)) setP ("drum_" + DrumSynth::voiceId (r.v) + "_alt", r.alt ? 1.0f : 0.0f);
                const auto n = play (r.v, false, 2.5), a = play (r.v, true, 2.5);
                // noise voices vary hit to hit: level from the average of a few
                double peak = 0.0, peakAccent = 0.0;
                for (int k = 0; k < 8; ++k) peak += peakOf (play (r.v, false, 0.5)) / 8.0;
                for (int k = 0; k < 8; ++k) peakAccent += peakOf (play (r.v, true, 0.5)) / 8.0;
                const double accentX = peakAccent / std::max (1.0e-9, peak), decay = 1000.0 * decayOf (n);
                const double pitch = r.pitch > 0 ? pitchOf (n, r.from, r.to, r.fLo, r.fHi) : 0.0;
                rep << "    " << r.name << std::setprecision (0) << "  pitch " << pitch << " Hz (" << r.pitch << ")  decay " << decay << " ms (" << r.decayMs
                    << ")  level " << std::setprecision (3) << peak / bdPeak * 3.5 << std::setprecision (2) << " Vpp (" << r.vpp << ")  accent x" << accentX << " (" << r.vppAccent / r.vpp << ")\n";
                pitchOk = pitchOk && (r.pitch == 0 || std::abs (pitch / r.pitch - 1.0) < 0.08 || (r.v == DrumSynth::kick && pitch > 45.0 && pitch < 58.0));
                decayOk = decayOk && std::abs (decay / r.decayMs - 1.0) < 0.3;
                // (noise voices vary from hit to hit: 10%)
                levelOk = levelOk && std::abs (peak / bdPeak * 3.5 / r.vpp - 1.0) < (r.v == DrumSynth::clap ? 0.1 : 0.05);
                accentOk = accentOk && std::abs (accentX / (r.vppAccent / r.vpp) - 1.0) < 0.3;
                if (DrumSynth::hasAltSound (r.v)) setP ("drum_" + DrumSynth::voiceId (r.v) + "_alt", 0.0f);
            }
            setP ("drum_accent", 50.0f);
            // the three decay knobs: short / mid / long
            auto knobOk = [&] (const char* id, int v, std::array<double, 3> want)
            {
                bool ok = true;
                rep << "    " << id << " decay";
                for (int k = 0; k < 3; ++k)
                {
                    setP (juce::String ("drum_") + id + "_decay", 50.0f * (float) k);
                    const double d = 1000.0 * decayOf (play (v, false, 4.0));
                    rep << "  " << d << " ms (" << want[(size_t) k] << ")";
                    ok = ok && std::abs (d / want[(size_t) k] - 1.0) < 0.2;
                }
                rep << "\n";
                return ok;
            };
            const bool knobs = knobOk ("bd", DrumSynth::kick, { 50, 300, 800 }) && knobOk ("cy", DrumSynth::cymbal, { 350, 800, 1200 })
                               && knobOk ("oh", DrumSynth::openHat, { 90, 450, 600 });
            setP ("drum_bd_decay", 50.0f);
            setP ("drum_cy_decay", 40.0f);
            setP ("drum_oh_decay", 40.0f);
            std::cout << "  voice table (model, manual in brackets):\n" << rep.str();
            CHECK (pitchOk, "every voice's pitch is within 8% of the manual's (the kick: between its circuit's 49.5 Hz and the table's 56)");
            CHECK (decayOk && knobs, "every voice decays as the manual says (within 30%; the decay knobs' ends and middle within 20%)");
            CHECK (levelOk, "every voice's level matches the manual's heights");
            CHECK (accentOk, "accent at max makes each voice as much louder as the manual says (within 30%)");

            // the same at other sample rates: every voice stays finite and close to its level at 48 kHz
            {
                // the noisy voices (snare, clap, hats) vary from hit to hit, so each is the sum of 24 hits
                constexpr int takes = 24;
                std::array<double, DrumSynth::numVoices> ref {};
                for (int v = 0; v < DrumSynth::numVoices; ++v) { double pk = 0; for (int k = 0; k < takes; ++k) pk += peakOf (play (v, false, 0.4)); ref[(size_t) v] = pk; }
                bool sane = true;
                std::string bad;
                for (double rate : { 44100.0, 96000.0, 192000.0 })
                {
                    DrumSynth other;
                    other.attach (p.apvts);
                    other.prepare (rate);
                    for (int v = 0; v < DrumSynth::numVoices; ++v)
                    {
                        double total = 0;
                        for (int k = 0; k < takes; ++k)
                        {
                            other.reset();
                            const int n = (int) (0.4 * rate);
                            std::vector<float> l ((size_t) n), r ((size_t) n);
                            other.trigger (v, false);
                            other.render (l.data(), r.data(), n);
                            float m = 0;
                            for (auto x : l) { if (! std::isfinite (x)) sane = false; m = std::max (m, std::abs (x)); }
                            total += m;
                        }
                        const double db = 20.0 * std::log10 (total / ref[(size_t) v]);
                        if (std::abs (db) > 1.5) { sane = false; bad += " " + DrumSynth::voiceId (v).toStdString() + "@" + std::to_string ((int) rate) + " " + std::to_string (db) + "dB"; }
                    }
                }
                CHECK (sane, "the voices sound the same at 44.1, 96 and 192 kHz (within 1.5 dB)" + bad);
            }

            // light on the CPU: every voice on every 1/16 at 120 BPM, 10 seconds at 48 kHz
            {
                ds.reset();
                std::vector<float> l (512), r (512);
                const auto start = juce::Time::getMillisecondCounterHiRes();
                const int blocks = (int) (10.0 * fs / 512.0), every = (int) (0.125 * fs / 512.0);
                for (int k = 0; k < blocks; ++k)
                {
                    if (k % every == 0) for (int v = 0; v < DrumSynth::numVoices; ++v) ds.trigger (v, (k / every) % 4 == 0);
                    std::fill (l.begin(), l.end(), 0.0f);
                    ds.render (l.data(), r.data(), 512);
                }
                const double ms = juce::Time::getMillisecondCounterHiRes() - start;
                CHECK (ms < 500.0, "all 11 voices playing take " + std::to_string (ms / 100.0) + "% of one core");
            }

            // the kick's pitch: up more than an octave for the first ~6 ms on a loud hit, settling
            // just under 50 Hz, a touch higher early on (the sigh)
            setP ("drum_accent", 100.0f);
            const auto loud = play (DrumSynth::kick, true, 1.0);
            setP ("drum_accent", 50.0f);
            const double attack = pitchOf (loud, 0.0, 0.006, 40, 400), early = pitchOf (loud, 0.01, 0.06, 30, 150), late = pitchOf (loud, 0.2, 0.4, 30, 150);
            CHECK (attack > 1.8 * late && early >= late && late > 45.0 && late < 56.0,
                   "the kick jumps up on the attack and sighs down (" + std::to_string (attack) + " / " + std::to_string (early) + " / " + std::to_string (late) + " Hz)");
        }

        {
            constexpr int noteOffset = 173;
            struct Result { int kickHits; int snareHits; int onset; float peak; };
            const auto playNote = [&] (int channel, int note, juce::uint8 velocity)
            {
                SliceLabProcessor p;
                fresh (p);
                p.drumChannel.store (4);
                const auto audio = run (p, 20, [&] (int block, juce::MidiBuffer& midi)
                {
                    if (block == 0)
                        midi.addEvent (juce::MidiMessage::noteOn (channel, note, velocity), noteOffset);
                });
                return Result { hitsOf (p, DrumSynth::kick), hitsOf (p, DrumSynth::snare),
                                firstSound (audio), audio.getMagnitude (0, 0, audio.getNumSamples()) };
            };

            const auto rejected = playNote (1, 36, 100);
            const auto normal = playNote (4, 36, 100);
            const auto snare = playNote (4, 40, 100);
            const auto accented = playNote (4, 36, 127);
            CHECK (rejected.kickHits == 0 && rejected.snareHits == 0 && rejected.peak <= 0.0f,
                   "a kick on the wrong MIDI channel leaves the drum engine silent");
            CHECK (normal.kickHits == 1 && normal.snareHits == 0 && normal.onset == noteOffset,
                   "an accepted MIDI note starts exactly one kick at its host sample offset");
            CHECK (snare.kickHits == 0 && snare.snareHits == 1 && snare.onset >= noteOffset,
                   "the snare control hits its own voice");
            CHECK (accented.kickHits == 1 && accented.snareHits == 0 && accented.onset == noteOffset
                       && accented.peak > normal.peak * 1.5f,
                   "an accented kick preserves its sample offset and increases peak level");
        }

        {
            SliceLabProcessor p;
            fresh (p);
            CHECK (p.drumChannel.load() == 10 && p.apvts.getParameter ("drum_bd_decay") != nullptr && p.apvts.getParameter ("drum_flt_cutoff") != nullptr,
                   "drum parameters exist; drums listen on MIDI ch 10");
            const auto silent = run (p, 10, nullptr);
            CHECK (silent.getMagnitude (0, 0, silent.getNumSamples()) == 0.0f, "drums are silent until hit");

            bool allSane = true;
            juce::String report;
            for (int v = 0; v < DrumSynth::numVoices; ++v)
            {
                const auto out = run (p, 400, [v] (int k, juce::MidiBuffer& m)
                {
                    if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, DrumSynth::midiNote (v), (juce::uint8) 100), 0);
                });
                const float peak = out.getMagnitude (0, 0, 40 * 512);
                const float tail = out.getMagnitude (0, 350 * 512, 50 * 512);
                report << DrumSynth::voiceId (v) << " " << juce::String (peak, 2) << "  ";
                allSane = allSane && peak > 0.05f && peak < 2.5f && tail < 1.0e-3f;
            }
            CHECK (allSane, "every voice plays from its drum-map note on ch 10 and dies away (" + report.toStdString() + ")");

            {
                SliceLabProcessor gm;
                fresh (gm);
                setParam (gm, "drum_hybrid", 1.0f);
                auto playNotes = [&] (std::initializer_list<int> notes)
                {
                    return run (gm, 1, [&] (int, juce::MidiBuffer& midi)
                    {
                        for (int note : notes)
                            midi.addEvent (juce::MidiMessage::noteOn (10, note, (juce::uint8) 100), 32);
                    });
                };
                playNotes ({ 38, 49, 51 });
                CHECK (hitsOf (gm, DrumSynth::snare) == 0 && hitsOf (gm, DrumSynth::cowbell) == 0
                       && hitsOf (gm, DrumSynth::cymbal) == 1, "Hybrid defaults to the existing MIDI map");
                setParam (gm, "drum_gm_midi_map", 1.0f);
                const auto mapped = playNotes ({ 38, 45, 49, 51 });
                CHECK (hitsOf (gm, DrumSynth::snare) == 1 && hitsOf (gm, DrumSynth::lowTom) == 1
                       && hitsOf (gm, DrumSynth::cowbell) == 1 && hitsOf (gm, DrumSynth::cymbal) == 2
                       && mapped.getMagnitude (0, 32, 480) > 0.05f,
                       "the GM MIDI map routes snare, low tom, crash, and ride to Hybrid audio");
                setParam (gm, "drum_hybrid", 0.0f);
                playNotes ({ 38, 40, 56 });
                CHECK (hitsOf (gm, DrumSynth::snare) == 2 && hitsOf (gm, DrumSynth::cowbell) == 2,
                       "Analog uses the existing MIDI map even when the GM map is selected");
            }

            const auto quiet = run (p, 20, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), 0); });
            run (p, 300, nullptr);
            const auto loud = run (p, 20, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127), 0); });
            run (p, 300, nullptr);
            const float ratio = loud.getRMSLevel (0, 0, 20 * 512) / quiet.getRMSLevel (0, 0, 20 * 512);
            // accent makes the trigger pulse taller (4 V -> 9 V at the default Accent), as on the hardware
            CHECK (ratio > 1.8f && ratio < 3.0f, "velocity 110+ is an accented hit (" + std::to_string (ratio) + "x)");

            // every Tone knob makes an audible difference: brightness (how fast the wave moves) changes a lot
            {
                auto brightness = [&] (int v, float tone)
                {
                    setParam (p, "drum_" + DrumSynth::voiceId (v) + "_tone", tone);
                    const auto o = run (p, 3, [v] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, DrumSynth::midiNote (v), (juce::uint8) 100), 0); });
                    run (p, 400, nullptr);
                    // what each Tone does, as on the hardware: the kick's low-pass (share above 1 kHz), the
                    // snare's upper drum (share around 336 Hz), the cymbal's sizzle (share around 10 kHz);
                    // on the hats (no Tone on the original) it moves the filters (share above 12 kHz)
                    juce::IIRFilter hp;
                    hp.setCoefficients (v == DrumSynth::snare    ? juce::IIRCoefficients::makeBandPass (SR, 336.0, 4.0)
                                      : v == DrumSynth::cymbal   ? juce::IIRCoefficients::makeBandPass (SR, 10000.0, 8.0)
                                      : v >= DrumSynth::openHat  ? juce::IIRCoefficients::makeHighPass (SR, 12000.0)
                                                                 : juce::IIRCoefficients::makeHighPass (SR, 1000.0));
                    // the cymbal's sizzle is measured against its main ring (around 7 kHz) rather than the whole
                    juce::IIRFilter ref;
                    ref.setCoefficients (juce::IIRCoefficients::makeBandPass (SR, 7000.0, 8.0));
                    double high = 0.0, sum = 0.0;
                    for (int i = 0; i < o.getNumSamples(); ++i)
                    {
                        const double x = o.getSample (0, i), h = hp.processSingleSampleRaw ((float) x);
                        const double r = v == DrumSynth::cymbal ? (double) ref.processSingleSampleRaw ((float) x) : x;
                        high += h * h;
                        sum += r * r;
                    }
                    setParam (p, "drum_" + DrumSynth::voiceId (v) + "_tone", 50.0f);
                    return high / juce::jmax (1.0e-12, sum);
                };
                juce::String report;
                bool allClear = true;
                for (int v : { (int) DrumSynth::kick, (int) DrumSynth::snare, (int) DrumSynth::cymbal, (int) DrumSynth::openHat, (int) DrumSynth::closedHat })
                {
                    const double dark = brightness (v, 0.0f), bright = brightness (v, 100.0f);
                    const double db = 10.0 * std::log10 (bright / juce::jmax (1.0e-12, dark));
                    report << DrumSynth::voiceId (v) << " +" << juce::String (db, 1) << " dB (" << juce::String (100.0 * dark, 1)
                           << "% -> " << juce::String (100.0 * bright, 1) << "%)  ";
                    // at least 6 dB more top end (the cymbal: 3 dB more sizzle; on the circuit its Tone
                    // mostly trades the sizzle path against the longer-ringing ones)
                    allClear = allClear && db > (v == DrumSynth::cymbal ? 3.0 : 6.0);
                }
                CHECK (allClear, "every Tone knob changes the sound clearly (" + report.toStdString() + ")");
            }

            // closed hat cuts the open hat
            const auto openAlone = run (p, 40, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 46, (juce::uint8) 100), 0); });
            run (p, 300, nullptr);
            const auto choked = run (p, 40, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 46, (juce::uint8) 100), 0);
                if (k == 5) m.addEvent (juce::MidiMessage::noteOn (10, 42, (juce::uint8) 100), 0);
            });
            run (p, 300, nullptr);
            CHECK (choked.getRMSLevel (0, 20 * 512, 20 * 512) < 0.2f * openAlone.getRMSLevel (0, 20 * 512, 20 * 512),
                   "the closed hat chokes the open hat");

            // A closed hat can also interrupt the open hat while its trigger gate is high.
            auto openStem = [&] (bool withChoke)
            {
                SliceLabProcessor hats;
                fresh (hats);
                hats.drumChannel.store (4);
                hats.setStemTap (true, 512);
                run (hats, 1, [=] (int, juce::MidiBuffer& m)
                {
                    m.addEvent (juce::MidiMessage::noteOn (4, 46, (juce::uint8) 100), 0);
                    if (withChoke)
                        m.addEvent (juce::MidiMessage::noteOn (4, 42, (juce::uint8) 100), 25);
                });
                juce::AudioBuffer<float> stem (1, 512);
                stem.copyFrom (0, 0, hats.getStemBlock(),
                               2 * (SliceLabProcessor::stemDrumVoice0 + DrumSynth::openHat), 0, 512);
                return stem;
            };
            const auto ringingHat = openStem (false);
            const auto interruptedHat = openStem (true);
            CHECK (std::equal (ringingHat.getReadPointer (0), ringingHat.getReadPointer (0) + 25,
                               interruptedHat.getReadPointer (0))
                   && interruptedHat.getRMSLevel (0, 25, 19) < 0.95f * ringingHat.getRMSLevel (0, 25, 19)
                   && interruptedHat.getRMSLevel (0, 250, 262) < 0.05f * ringingHat.getRMSLevel (0, 250, 262),
                   "closed-hat MIDI starts choking the open stem before the open trigger gate falls");

            // alt sounds
            setParam (p, "drum_lt_alt", 1.0f);
            CHECK (p.isDrumAlt (DrumSynth::lowTom) && DrumSynth::voiceName (DrumSynth::lowTom, true) == "Low conga"
                   && ! DrumSynth::hasAltSound (DrumSynth::kick), "toms switch to congas");
            const auto conga = run (p, 100, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 45, (juce::uint8) 100), 0); });
            CHECK (conga.getMagnitude (0, 0, 20 * 512) > 0.05f && conga.getMagnitude (0, 60 * 512, 40 * 512) < 1.0e-3f, "the conga is short");

            // FX bus: a sent hat through a low-pass at 300 Hz is much quieter; unsent it's not filtered
            auto hatPeak = [&] ()
            {
                const auto o = run (p, 20, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 42, (juce::uint8) 100), 0); });
                run (p, 100, nullptr);
                return o.getRMSLevel (0, 0, o.getNumSamples());
            };
            const float dry = hatPeak();
            setParam (p, "drum_flt_on", 1.0f);
            setParam (p, "drum_flt_cutoff", 300.0f);
            const float notSent = hatPeak();
            setParam (p, "drum_ch_send", 1.0f);
            run (p, 200, nullptr);   // let the cutoff glide down
            const float sent = hatPeak();
            CHECK (std::abs (notSent - dry) < 0.15f * dry && sent < 0.2f * dry, "Send puts a voice through the FX filter; others go straight out (" + std::to_string (dry) + " " + std::to_string (notSent) + " " + std::to_string (sent) + ")");
            setParam (p, "drum_wd_attack", 100.0f);
            setParam (p, "drum_wd_sustain", -100.0f);
            setParam (p, "drum_flt_on", 0.0f);
            setParam (p, "drum_sd_send", 1.0f);
            const auto shaped = run (p, 40, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 40, (juce::uint8) 100), 0); });
            bool finite = true;
            for (int i = 0; i < shaped.getNumSamples(); ++i) finite = finite && std::isfinite (shaped.getSample (0, i));
            CHECK (finite && shaped.getMagnitude (0, 0, shaped.getNumSamples()) < 10.0f, "the Wave Designer at its extremes stays sane");
        }

        // page routing
        {
            SliceLabProcessor p;
            fresh (p);
            const int root = p.getRootNote();
            const auto onEdit = run (p, 10, [root] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, root + 1, 1.0f), 0); });
            p.viewMode = SliceLabProcessor::kDrumPage;
            const int before = hitsOf (p, DrumSynth::snare);
            const auto onDrums = run (p, 10, [root] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, root + 1, 1.0f), 0); });
            CHECK (onEdit.getMagnitude (0, 0, onEdit.getNumSamples()) == 0.0f && hitsOf (p, DrumSynth::snare) == before + 1
                   && onDrums.getMagnitude (0, 0, onDrums.getNumSamples()) > 0.05f, "on the Drums page pad 2 plays the snare");
            p.drumUiHit (DrumSynth::cowbell);
            run (p, 2, nullptr);
            CHECK (hitsOf (p, DrumSynth::cowbell) == 1, "clicking a voice on the page plays it");
        }

        // sequencer, its own Play (Live stopped)
        {
            SliceLabProcessor p;
            fresh (p);
            clearPattern (p);
            for (int s : { 0, 4, 8, 12 }) setStep (p, bdLane, s);
            run (p, 4, nullptr);
            CHECK (hitsOf (p, DrumSynth::kick) == 0 && ! p.getSequencer().isRunning(), "the sequencer waits for Play");
            p.getSequencerUnlocked().setInternalPlay (true);
            const auto out = run (p, (int) std::ceil (16.0 * stepLen / 512.0) - 1, nullptr);
            CHECK (hitsOf (p, DrumSynth::kick) == 4 && firstSound (out) == 0, "Play runs a bar of four kicks from step 1");
            p.getSequencerUnlocked().setInternalPlay (false);
            run (p, 40, nullptr);
            const int afterStop = hitsOf (p, DrumSynth::kick);
            run (p, 200, nullptr);
            CHECK (hitsOf (p, DrumSynth::kick) == afterStop, "Stop stops it");
        }

        // synced to Live, swing, repeat, flam, probability, accent, polymeter, mute / solo
        {
            SliceLabProcessor p;
            fresh (p);
            TestHead head;
            p.setPlayHead (&head);
            clearPattern (p);
            setStep (p, sdLane, 1);
            head.ppq = 0.0;
            auto out = run (p, 30, nullptr, &head);
            CHECK (std::abs (firstSound (out) - stepLen) <= 1, "steps lock to Live's song position (step 2 at " + std::to_string (firstSound (out)) + ")");

            p.getSequencerUnlocked().pattern().swing = 75;
            head.ppq = 0.0;
            run (p, 100, nullptr);   // (from where it was) let the snare die
            head.ppq = 0.0;
            out = run (p, 30, nullptr, &head);
            CHECK (std::abs (firstSound (out) - (int) (stepLen * 1.5)) <= 2, "swing 75% pushes the off-beat step half a step late");

            // a recorded (played) hit swings too, after Quantize: played a little early on step 2
            // it snaps to step 2, then swing moves it
            clearPattern (p);
            p.editSequencer ([] (seq::Sequencer& s)
            {
                auto& lane = s.pattern().lanes[(size_t) sdLane];
                lane.steps[0].on = true;
                lane.addHit ({ 0, 0.9, 0.0, 1.0f, 36 });
            });
            head.ppq = 0.0;
            run (p, 100, nullptr);
            head.ppq = 0.0;
            out = run (p, 30, nullptr, &head);
            CHECK (std::abs (firstSound (out) - (int) (stepLen * 1.5)) <= 2,
                   "a recorded hit swings after Quantize (at " + std::to_string (firstSound (out)) + ")");
            p.getSequencerUnlocked().pattern().swing = 50;
            head.ppq = 0.0;
            run (p, 100, nullptr);
            head.ppq = 0.0;
            out = run (p, 30, nullptr, &head);
            CHECK (std::abs (firstSound (out) - stepLen) <= 2, "swing 50% plays it straight again: the recording isn't changed");
            clearPattern (p);
            setStep (p, sdLane, 1);

            // starting mid-bar, a step already passed doesn't play
            run (p, 100, nullptr);
            head.ppq = 0.3;
            out = run (p, 30, nullptr, &head);
            CHECK (firstSound (out) == -1 || firstSound (out) > 3 * stepLen, "jumping in after a step skips it");

            clearPattern (p);
            setStep (p, bdLane, 0, [] (seq::Step& s) { s.repeat = 4; });
            head.playing = false;
            run (p, 2, nullptr, &head);
            head.playing = true;
            head.ppq = 0.0;
            int k0 = hitsOf (p, DrumSynth::kick);
            run (p, (int) (stepLen / 512) + 1, nullptr, &head);
            CHECK (hitsOf (p, DrumSynth::kick) - k0 == 4, "repeat 4 plays four hits in the step");

            clearPattern (p);
            setStep (p, bdLane, 2, [] (seq::Step& s) { s.flam = true; });
            run (p, 300, nullptr);
            head.ppq = 0.0;
            k0 = hitsOf (p, DrumSynth::kick);
            out = run (p, 25, nullptr, &head);
            const int flamAt = 2 * stepLen - (int) (8 * 0.002 * SR);
            CHECK (hitsOf (p, DrumSynth::kick) - k0 == 2 && std::abs (firstSound (out) - flamAt) <= 2, "flam adds a grace hit 16 ms before (" + std::to_string (hitsOf (p, DrumSynth::kick) - k0) + " hits, first at " + std::to_string (firstSound (out)) + " vs " + std::to_string (flamAt) + ")");

            clearPattern (p);
            for (int s = 0; s < 16; ++s) setStep (p, bdLane, s, [] (seq::Step& st) { st.prob = true; });
            auto barOfHits = [&]
            {
                head.ppq = 0.0;
                const int h0 = hitsOf (p, DrumSynth::kick);
                run (p, (int) (16 * stepLen / 512), nullptr, &head);
                return hitsOf (p, DrumSynth::kick) - h0;
            };
            p.getSequencerUnlocked().probability = 0;
            const int none = barOfHits();
            p.getSequencerUnlocked().probability = 100;
            const int every = barOfHits();
            p.getSequencerUnlocked().probability = 50;
            int some = 0;
            for (int i = 0; i < 4; ++i) some += barOfHits();
            CHECK (none == 0 && every == 16 && some > 12 && some < 52, "Prob steps play by chance (0%, 100%, 50% -> " + std::to_string (some) + "/64)");

            // Rand: of the voices with Rand on a step, exactly one plays, and the pick varies
            {
                clearPattern (p);
                constexpr int sdL = sdLane, bdL = bdLane;
                for (int st = 0; st < 16; ++st)
                {
                    setStep (p, bdL, st, [] (seq::Step& x) { x.rand = true; });
                    setStep (p, sdL, st, [] (seq::Step& x) { x.rand = true; });
                }
                head.ppq = 0.0;
                const int b0 = hitsOf (p, DrumSynth::kick), s0 = hitsOf (p, DrumSynth::snare);
                run (p, (int) (32 * stepLen / 512), nullptr, &head);
                const int kicks = hitsOf (p, DrumSynth::kick) - b0, snares = hitsOf (p, DrumSynth::snare) - s0;
                CHECK (kicks + snares >= 31 && kicks + snares <= 33 && kicks > 4 && snares > 4,
                       "Rand: one voice per step, picked at random (" + std::to_string (kicks) + " kicks, " + std::to_string (snares) + " snares in 32 steps)");

                // saved and loaded
                auto& sqr = p.getSequencerUnlocked();
                const auto tree = sqr.toTree ([] (int u) { return u; });
                seq::Sequencer copy;
                copy.fromTree (tree, [] (int i) { return i; });
                CHECK (copy.patterns[(size_t) sqr.current.load()].lanes[(size_t) bdL].steps[5].rand
                       && ! copy.patterns[(size_t) sqr.current.load()].lanes[0].steps[5].rand, "Rand flags are saved");
            }

            // Filter automation: the pattern's cutoff values drive the drum filter; Rec writes them
            {
                clearPattern (p);
                for (int st = 0; st < 16; ++st) setStep (p, sdLane, st);
                setParam (p, "drum_sd_send", 1.0f);
                setParam (p, "drum_flt_on", 1.0f);
                setParam (p, "drum_flt_hp", 0.0f);
                setParam (p, "drum_flt_auto", 1.0f);
                p.editSequencer ([] (seq::Sequencer& sq) { auto& c = sq.pattern().cutoff; c.fill (-1); c[0] = 10; c[8] = 250; });
                head.ppq = 0.0;
                auto& sqr = p.getSequencerUnlocked();
                run (p, (int) (2 * stepLen / 512), nullptr, &head);
                const int early = sqr.cutoffNow.load();
                const auto dark = run (p, (int) (4 * stepLen / 512), nullptr, &head);      // steps 2-5: still 10
                run (p, (int) (4 * stepLen / 512), nullptr, &head);                       // to step 9
                const int late = sqr.cutoffNow.load();
                const auto bright = run (p, (int) (4 * stepLen / 512), nullptr, &head);    // steps 10-13: 250
                // the snare's high end: difference between neighbouring samples
                auto edge = [] (const juce::AudioBuffer<float>& b) { double e = 0; auto* x = b.getReadPointer (0); for (int i = 1; i < b.getNumSamples(); ++i) e += std::abs (x[i] - x[i - 1]); return e; };
                CHECK (early == 10 && late == 250 && edge (bright) > 3.0 * edge (dark),
                       "filter automation follows the steps (" + std::to_string (early) + " -> " + std::to_string (late) + ", brightness x"
                       + juce::String (edge (bright) / juce::jmax (1.0e-9, edge (dark)), 1).toStdString() + ")");

                setParam (p, "drum_flt_auto", 0.0f);
                run (p, 4, nullptr, &head);
                const auto knob = run (p, (int) (4 * stepLen / 512), nullptr, &head);
                CHECK (edge (knob) < 0.5 * edge (bright), "Auto off: the Cutoff knob (2 kHz) plays instead of the automation");
                setParam (p, "drum_flt_auto", 1.0f);

                // Rec writes the value at the step playing (once the take's count-in is over)
                sqr.countInBars = 1;
                sqr.takeBars = 4;
                sqr.startTake (sqr.current.load());
                run (p, (int) (2 * 16 * stepLen / 512) + 2, nullptr, &head);   // to the next bar line, then a bar's count-in
                bool wrote = false;
                p.editSequencer ([&wrote] (seq::Sequencer& sq) { wrote = sq.recordCutoff (77); });
                const int at = sqr.getStep() % 16;
                sqr.stopTake();
                bool idle = true;
                p.editSequencer ([&idle] (seq::Sequencer& sq) { idle = ! sq.recordCutoff (5); });
                CHECK (wrote && idle && sqr.pattern().cutoff[(size_t) at] == 77, "Rec writes the cutoff into the step playing (not without Rec)");

                const auto tree = sqr.toTree ([] (int u) { return u; });
                seq::Sequencer copy;
                copy.fromTree (tree, [] (int i) { return i; });
                const auto& cp = copy.patterns[(size_t) sqr.current.load()].cutoff;
                CHECK (cp[0] == 10 && cp[8] == 250 && cp[(size_t) at] == 77 && cp[3] == -1, "filter automation is saved");

                p.editSequencer ([] (seq::Sequencer& sq) { sq.pattern().cutoff.fill (-1); });
                setParam (p, "drum_sd_send", 0.0f);
                setParam (p, "drum_flt_on", 0.0f);
            }

            // Solo wins over mute (a soloed voice plays even when muted)
            {
                clearPattern (p);
                setStep (p, bdLane, 0);
                setStep (p, sdLane, 0);
                auto& pat = p.getSequencerUnlocked().pattern();
                pat.lanes[(size_t) bdLane].mute = true;
                pat.lanes[(size_t) bdLane].solo = true;
                head.ppq = 0.0;
                const int b0 = hitsOf (p, DrumSynth::kick), s0 = hitsOf (p, DrumSynth::snare);
                run (p, (int) (stepLen / 512) + 2, nullptr, &head);
                CHECK (hitsOf (p, DrumSynth::kick) - b0 == 1 && hitsOf (p, DrumSynth::snare) - s0 == 0, "solo wins over mute");
                pat.lanes[(size_t) bdLane].mute = false;
                pat.lanes[(size_t) bdLane].solo = false;
            }

            // accent lane
            clearPattern (p);
            setStep (p, bdLane, 0);
            head.ppq = 0.0;
            const auto plain = run (p, 20, nullptr, &head);
            run (p, 300, nullptr);
            setStep (p, accentLane, 0);
            head.ppq = 0.0;
            const auto accented = run (p, 20, nullptr, &head);
            run (p, 300, nullptr);
            CHECK (accented.getMagnitude (0, 0, 20 * 512) > 1.2f * plain.getMagnitude (0, 0, 20 * 512), "the Accent lane accents its steps");

            // polymeter: a 3-step lane against 16
            clearPattern (p);
            p.editSequencer ([] (seq::Sequencer& s) { s.pattern().lanes[bdLane].length = 3; });
            setStep (p, bdLane, 0);
            const int poly = barOfHits();
            CHECK (poly == 6, "a lane of 3 steps plays every 3rd step (" + std::to_string (poly) + " in a bar)");

            // mute / solo
            p.editSequencer ([] (seq::Sequencer& s) { s.pattern().lanes[bdLane].mute = true; });
            CHECK (barOfHits() == 0, "a muted lane is silent");
            p.editSequencer ([] (seq::Sequencer& s)
            {
                auto& l = s.pattern().lanes;
                l[bdLane].mute = false;
                l[sdLane].solo = true;
            });
            CHECK (barOfHits() == 0, "solo on another lane silences the rest");
            p.editSequencer ([] (seq::Sequencer& s) { s.pattern().lanes[sdLane].solo = false; s.pattern().lanes[bdLane].length = 0; });

            // step size
            p.editSequencer ([] (seq::Sequencer& s) { s.pattern().stepSize = seq::eighth; });
            CHECK (barOfHits() == 1, "at 1/8 steps a 16-step bar takes twice as long");
            p.setPlayHead (nullptr);
        }

        // lanes for chops and track pads, and saving
        {
            SliceLabProcessor p;
            fresh (p);
            SampleData d;
            d.sampleRate = SR;
            d.audio = makeSine (440.0, (int) SR);
            p.addProgramFromAudio (d, "tone");
            p.setSliceParams (0, [] (Slice& s) { s.mode = TriggerMode::noteOn; });
            juce::String err;
            const int ti = p.sliceToNewTrack (err);
            p.editSequencer ([&] (seq::Sequencer& s)
            {
                auto& lanes = s.pattern().lanes;
                for (auto& l : lanes) l.clear();
                seq::Lane chop;
                chop.kind = seq::LaneKind::chop;
                chop.index = 0;
                chop.steps[0].on = true;
                lanes.push_back (chop);
                seq::Lane pad;
                pad.kind = seq::LaneKind::trackPad;
                pad.trackUid = p.getTrack (ti).uid;
                pad.index = 0;
                pad.steps[8].on = true;
                pad.steps[9] = { true, true, false, 2 };
                lanes.push_back (pad);
                s.current = 3;
                s.pattern().lanes = lanes;   // pattern 4 too
            });
            p.editSequencer ([] (seq::Sequencer& s) { s.current = 0; });
            const uint32_t chop0 = p.getTriggerCount (SliceLabProcessor::kEditorSource, 0);
            p.getSequencerUnlocked().setInternalPlay (true);
            const auto out = run (p, (int) (6 * stepLen / 512), nullptr);
            CHECK (p.getTriggerCount (SliceLabProcessor::kEditorSource, 0) == chop0 + 1 && out.getRMSLevel (0, 0, stepLen / 2) > 0.05f,
                   "a chop lane plays the program's chop");
            CHECK (out.getMagnitude (0, (int) (0.85 * stepLen), stepLen / 20) > 0.1f && out.getMagnitude (0, (int) (1.5 * stepLen), 3 * stepLen) == 0.0f,
                   "and lets it go near the end of the step (Note on mode)");
            run (p, (int) (4 * stepLen / 512), nullptr);
            CHECK (p.getTriggerCount (ti, 0) >= 1, "a track-pad lane plays the track's pad");
            p.getSequencerUnlocked().setInternalPlay (false);
            p.getSequencerUnlocked().patterns[3].swing = 61;
            p.getSequencerUnlocked().patterns[3].swingDivision = 8;

            juce::MemoryBlock state;
            p.getStateInformation (state);
            SliceLabProcessor q;
            fresh (q);
            q.setStateInformation (state.getData(), (int) state.getSize());
            const auto& s = q.getSequencer();
            const auto& chops = s.patterns[3].lanes;
            const int firstUid = q.getNumTracks() > 0 ? q.getTrack (0).uid : -1;
            const auto track = std::find_if (s.patterns.begin(), s.patterns.end(), [firstUid] (const auto& pattern)
            {
                return pattern.lanes.size() == 1 && pattern.lanes.front().kind == seq::LaneKind::trackPad
                    && pattern.lanes.front().trackUid == firstUid;
            });
            CHECK (s.patterns[3].swing == 61 && s.patterns[3].swingDivision == 8 && s.patterns[0].swing == 50 && track != s.patterns.end()
                   && (track->lanes[0].steps[9] == seq::Step { true, true, false, 2 })
                   && chops.size() == 1 && chops[0].steps[0].on && s.patterns[5].lanes.size() == 12,
                   "old projects restore each instrument's lanes and steps in its own pattern");
            // chops played whatever sample was on the Edit page: they open as a new track of that sample
            CHECK (q.getNumTracks() == 2 && chops[0].kind == seq::LaneKind::trackPad && chops[0].trackUid == q.getTrack (1).uid
                   && chops[0].index == 0 && q.getTrack (1).sample.slices.size() == q.getData().slices.size(),
                   "an old set's chop lanes become a new track of the sample on screen, chop n on pad n");
            {
                bool chopsRow = false, trackRow = false;
                for (const auto& row : s.song.rows)
                {
                    chopsRow = chopsRow || row.kind == seq::RowKind::chops;
                    trackRow = trackRow || row.sameAs (seq::RowKind::track, q.getTrack (1).uid);
                }
                CHECK (! chopsRow && trackRow, "the Grid has no Chops row: the new track has a row of its own");
            }

            seq::Lane l;
            l.steps[0] = { true, false, true, 8 };
            l.steps[63] = { true, true, true, 1 };
            seq::Lane back;
            seq::Sequencer::decodeSteps (back, seq::Sequencer::encodeSteps (l));
            CHECK (back.steps == l.steps, "step codes round-trip");
        }

        if (auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); snapshotPath.isNotEmpty())
        {
            SliceLabProcessor sp;
            fresh (sp);
            SampleData d;
            d.sampleRate = SR;
            d.audio = makeSine (220.0, (int) SR);
            sp.addProgramFromAudio (d, "Break");
            sp.editSequencer ([] (seq::Sequencer& s)
            {
                auto& l = s.pattern().lanes;
                for (int st : { 0, 6, 10 }) l[1].steps[(size_t) st].on = true;
                for (int st : { 4, 12 }) l[2].steps[(size_t) st].on = true;
                l[2].steps[15] = { true, true, false, 1 };
                for (int st = 0; st < 16; st += 2) l[11].steps[(size_t) st].on = true;
                l[11].steps[14].repeat = 4;
                l[11].steps[7] = { true, false, true, 1 };
                l[0].steps[0].on = l[0].steps[8].on = true;
                l[10].steps[2].on = true;
                l[7].length = 3;
                l[7].steps[0].on = true;
                seq::Lane chop;
                chop.kind = seq::LaneKind::chop;
                chop.index = 0;
                chop.steps[0].on = chop.steps[9].on = true;
                l.push_back (chop);
                seq::Lane bassLane;
                bassLane.kind = seq::LaneKind::bass;
                for (auto [st, n, t] : { std::tuple { 0, 36, 3 }, { 4, 43, 1 }, { 6, 41, 2 }, { 10, 36, 4 } })
                {
                    bassLane.steps[(size_t) st].on = true;
                    bassLane.steps[(size_t) st].note = (uint8_t) n;
                    bassLane.steps[(size_t) st].ties = (uint8_t) t;
                }
                l.push_back (bassLane);
                s.pattern().swing = 58;
            });
            sp.viewMode = SliceLabProcessor::kDrumPage;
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
            snap ("_drums");
            ed->setSize (1000, 800);
            snap ("_drums_small");
            {
                // the Hybrid machine's knobs
                auto* hy = sp.apvts.getParameter ("drum_hybrid");
                hy->setValueNotifyingHost (1.0f);
                ed.reset (sp.createEditor());
                ed->setSize (1100, 880);
                snap ("_drums_hybrid");
                hy->setValueNotifyingHost (0.0f);
                ed.reset (sp.createEditor());
                ed->setSize (1100, 880);
            }
            ed->setSize (1100, 880);
            sp.viewMode = SliceLabProcessor::kSeqPage;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            snap ("_seq");
            for (auto* c : ed->getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == "Export" && b->onClick)
                    b->onClick();
            snap ("_export");
            ed->setSize (1000, 800);
            snap ("_export_small");

            // the Grid page with a song
            sp.editSequencer ([] (seq::Sequencer& s)
            {
                auto& p2 = s.patterns[1];
                for (auto& ln : p2.lanes) ln.clear();
                for (int st = 0; st < 16; st += 4) p2.lanes[1].steps[(size_t) st].on = true;
                for (int st = 0; st < 16; st += 2) p2.lanes[11].steps[(size_t) st].on = true;
                p2.lanes[2].steps[4].on = p2.lanes[2].steps[12].on = true;
                s.syncRows ([] (int) { return true; }, {});
                for (auto& r : s.song.rows)
                {
                    if (r.kind == seq::RowKind::drums)
                        for (int b = 0; b < 12; ++b) r.blocks.push_back ({ b < 2 ? 1 : 0, b, 1 });
                    if (r.kind == seq::RowKind::chops) r.blocks = { { 0, 0, 1 }, { 0, 4, 1 }, { 0, 5, 1 }, { 0, 8, 1 } };
                    if (r.kind == seq::RowKind::bass) r.blocks = { { 0, 2, 1 }, { 0, 3, 1 }, { 0, 6, 1 }, { 0, 7, 1 }, { 0, 8, 1 }, { 0, 9, 1 } };
                }
                s.song.loop = true;
                s.song.loopStart = 4;
                s.song.loopEnd = 7;
            });
            sp.viewMode = SliceLabProcessor::kGridPage;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            snap ("_grid");
            sp.editSequencer ([] (seq::Sequencer& s) { s.patterns[1].swing = 62; });
            sp.viewMode = SliceLabProcessor::kPatternsPage;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            snap ("_patterns");
            sp.viewMode = SliceLabProcessor::kGridPage;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            for (auto* c : ed->getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == "Export" && b->onClick)
                    b->onClick();
            snap ("_export_grid");
            ed->setSize (1000, 800);
            snap ("_export_grid_small");
            for (auto* c : ed->getChildren())
                if (auto* panel = dynamic_cast<ExportPanel*> (c))
                {
                    CHECK (panel->getView() == ExportPanel::gridView, "Export opens on the Grid tracks");
                    std::vector<juce::ToggleButton*> ticks;
                    juce::TextButton* goButton = nullptr;
                    const auto find = [&] (auto&& self, juce::Component& comp) -> void
                    {
                        for (auto* ch : comp.getChildren())
                        {
                            if (auto* t = dynamic_cast<juce::ToggleButton*> (ch); t && t->getTooltip() == "Export this track as one WAV file") ticks.push_back (t);
                            if (auto* b = dynamic_cast<juce::TextButton*> (ch); b && b->getButtonText().startsWith ("Export ")) goButton = b;
                            self (self, *ch);
                        }
                    };
                    find (find, *panel);
                    CHECK (ticks.size() == 3 && goButton != nullptr && goButton->getButtonText() == "Export 3 tracks",
                           "it lists the Grid's three tracks, all ticked (" + std::to_string (ticks.size()) + ")");
                    if (ticks.size() == 3 && goButton != nullptr)
                    {
                        ticks[2]->setToggleState (false, juce::dontSendNotification);
                        ticks[2]->onClick();
                        CHECK (goButton->getButtonText() == "Export 2 tracks", "unticking a track updates the Export button");
                    }
                    panel->setVisible (false);
                }
            ed->setSize (1100, 880);
        }

        // the Grid page's song: each row plays only its own instrument's lanes of a pattern
        {
            SliceLabProcessor p;
            fresh (p);
            TestHead head;
            p.setPlayHead (&head);
            p.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& pat : s.patterns) for (auto& l : pat.lanes) l.clear();
                s.patterns[0].lanes[1].steps[0].on = true;        // pattern 1: one kick
                seq::Lane b;
                b.kind = seq::LaneKind::bass;
                b.steps[0].on = true;
                b.steps[0].note = 40;
                b.steps[0].ties = 4;
                s.patterns[0].lanes.push_back (b);                  // ... and a bass note
                s.patterns[1].lanes[2].steps[0].on = true;        // pattern 2: one snare
            });
            const auto& rows = p.getSequencer().song.rows;
            CHECK (rows.size() == 2 && rows[0].kind == seq::RowKind::drums && rows[1].kind == seq::RowKind::bass,
                   "instruments with steps get a row each, in order (" + std::to_string (rows.size()) + " rows)");
            CHECK (! p.getSequencer().playsSong(), "an empty song plays nothing different: the pattern plays");

            p.editSequencer ([] (seq::Sequencer& s)
            {
                s.song.rows[0].blocks = { { 0, 0, 1 }, { 1, 2, 1 } };   // drums: pattern 1 in bar 1, pattern 2 in bar 3
                s.songMode = true;
            });
            CHECK (p.getSequencer().playsSong() && p.getSequencer().song.lengthBars() == 3, "a song of 3 bars");
            const int barLen = (int) std::lround (4.0 * 60.0 / 120.0 * SR);
            head.ppq = 0.0;
            run (p, barLen / 512, nullptr, &head);
            CHECK (hitsOf (p, DrumSynth::kick) == 1 && hitsOf (p, DrumSynth::snare) == 0 && p.getBassNote() < 0,
                   "bar 1: the drums row plays pattern 1's kick, and not its bass (no bass block)");
            run (p, 2 * barLen / 512 - barLen / 512, nullptr, &head);   // up to the start of bar 3
            CHECK (hitsOf (p, DrumSynth::kick) == 1 && hitsOf (p, DrumSynth::snare) == 0, "bar 2: nothing placed, nothing plays");
            run (p, barLen / 512, nullptr, &head);
            CHECK (hitsOf (p, DrumSynth::kick) == 1 && hitsOf (p, DrumSynth::snare) == 1, "bar 3: pattern 2's snare");
            CHECK (p.getSequencer().getSongBeat() > 8.0, "the playhead follows Live");

            // the bass row plays the bass notes, for their length
            p.editSequencer ([] (seq::Sequencer& s) { s.song.rows[1].blocks = { { 0, 0, 1 } }; s.song.rows[0].mute = true; });
            head.ppq = 0.0;
            run (p, 4, nullptr, &head);
            CHECK (p.getBassNote() == 40 && hitsOf (p, DrumSynth::kick) == 1, "the bass row plays its note (E1); a muted row stays quiet");

            // SliceLab playing by itself: the loop wraps, and without a loop it stops at the end
            head.playing = false;
            p.editSequencer ([] (seq::Sequencer& s)
            {
                s.song.rows[0].mute = false;
                s.song.rows[1].blocks.clear();
                s.song.loop = true;
                s.song.loopStart = s.song.loopEnd = 2;
            });
            const int snares = hitsOf (p, DrumSynth::snare);
            p.getSequencerUnlocked().setInternalPlay (true);
            run (p, 3 * barLen / 512 - 1, nullptr, &head);   // just under 3 bars
            CHECK (hitsOf (p, DrumSynth::snare) - snares == 3 && hitsOf (p, DrumSynth::kick) == 1,
                   "Loop on bar 3 plays its snare every bar (" + std::to_string (hitsOf (p, DrumSynth::snare) - snares) + ")");
            p.editSequencer ([] (seq::Sequencer& s) { s.song.loop = false; });
            p.getSequencerUnlocked().setInternalPlay (false);
            run (p, 2, nullptr, &head);
            p.getSequencerUnlocked().setInternalPlay (true);
            run (p, 4 * barLen / 512, nullptr, &head);
            CHECK (! p.getSequencer().isRunning(), "without the loop, Play stops at the end of the song");

            // saved with the set
            juce::MemoryBlock mb;
            p.getStateInformation (mb);
            SliceLabProcessor q;
            q.setStateInformation (mb.getData(), (int) mb.getSize());
            const auto& qs = q.getSequencer();
            CHECK (qs.song.rows.size() == 2 && qs.song.rows[0].blocks.size() == 2 && qs.song.rows[0].blocks[1].start == 2
                     && qs.song.rows[0].blocks[1].pattern == 1 && qs.songMode.load(),
                   "the song is saved with the set");
            const auto bassRow = std::find_if (qs.song.rows.begin(), qs.song.rows.end(), [] (const auto& row)
            {
                return row.kind == seq::RowKind::bass;
            });
            CHECK (bassRow != qs.song.rows.end(), "the bass row is saved with the set");
            if (bassRow != qs.song.rows.end())
            {
                // This fixture removed the arranged bass blocks before saving, so find the migrated bass pattern.
                const auto bassPattern = std::find_if (qs.patterns.begin(), qs.patterns.end(), [&] (const auto& pattern)
                {
                    return seq::patternHasRow (pattern, *bassRow);
                });
                CHECK (bassPattern != qs.patterns.end() && bassPattern->lanes.size() == 1,
                       "a legacy bass lane loads into its own pattern");
                if (bassPattern != qs.patterns.end())
                {
                    const auto& ql = bassPattern->lanes.front();
                    CHECK (ql.kind == seq::LaneKind::bass && ql.steps[0].on && ql.steps[0].note == 40 && ql.steps[0].ties == 4,
                           "bass notes are saved with the set (pitch and length)");
                }
            }
        }

        // Rec: a take counts in for exactly the bars chosen, then hits go into the pattern on the nearest step
        {
            SliceLabProcessor p;
            fresh (p);
            clearPattern (p);
            auto& sq = p.getSequencerUnlocked();
            sq.countInBars = 2;
            sq.takeBars = 1;
            juce::String err;
            CHECK (p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum }) == 0 && sq.getTakeState() == seq::TakeState::armed,
                   "Rec from a stop takes the empty pattern on screen");
            // the count-in: 2 bars = 8 clicks, one a beat, the first of each bar a downbeat, nothing recorded yet
            const int beatLen = 4 * stepLen;
            std::vector<std::pair<int, bool>> heard;
            juce::AudioBuffer<float> io (2, 512);
            int clock = 0;
            while (clock < 8 * beatLen - 256)
            {
                io.clear();
                juce::MidiBuffer none;
                p.processBlock (io, none);
                const seq::Click* cl = nullptr;
                for (int i = 0, n = sq.getClicks (cl); i < n; ++i) heard.push_back ({ clock + cl[i].offset, cl[i].downbeat });
                clock += 512;
            }
            // Click is on by default, so the take's first beat clicks too (a downbeat), right after the count-in
            const bool takeClicks = heard.size() == 9 && std::abs (heard[8].first - (int) std::lround (8 * 0.5 * SR)) <= 1 && heard[8].second;
            if (heard.size() == 9) heard.pop_back();
            bool onTime = heard.size() == 8;
            for (size_t i = 0; onTime && i < heard.size(); ++i)
                onTime = std::abs (heard[i].first - (int) std::lround (i * 0.5 * SR)) <= 1 && heard[i].second == (i % 4 == 0);
            CHECK (onTime, "the count-in is 2 bars: 8 clicks a beat apart, a downbeat each bar (" + std::to_string (heard.size()) + " clicks)");
            CHECK (takeClicks, "with Click on, the click goes on into the take (its first beat)");
            CHECK (sq.getTakeState() == seq::TakeState::countIn && sq.countInBeatsLeft() == 1, "Rec shows the beats left (1 near the end)");
            // a hit a moment before the first step lands on it
            p.drumUiHit (DrumSynth::kick);
            run (p, 1, nullptr);
            CHECK (sq.getTakeState() == seq::TakeState::recording, "recording starts right after the count-in (8 beats)");
            run (p, (int) std::lround (4.0 * stepLen / 512.0) - 1, nullptr);   // to step 5
            p.drumUiHit (DrumSynth::snare);
            p.bassUiNote (43, 0.8f);
            run (p, (int) std::lround (2.0 * stepLen / 512.0), nullptr);   // hold it 2 steps
            p.bassUiNote (43, 0.0f);
            run (p, 1, nullptr);
            p.drainRecordedHits();
            const auto& pat = p.getSequencer().pattern();
            const seq::Lane* bassRec = nullptr;
            for (const auto& l : pat.lanes) if (l.kind == seq::LaneKind::bass) bassRec = &l;
            CHECK (pat.lanes[(size_t) sdLane].steps[4].on, "a snare played on step 5 is recorded on step 5");
            CHECK (pat.lanes[(size_t) bdLane].steps[0].on, "a kick played just before the first step lands on step 1");
            CHECK (bassRec == nullptr, "a bass note played during a drum take stays out of the drum pattern");
            run (p, (int) std::lround (10.0 * stepLen / 512.0) + 1, nullptr);   // past the take's 1 bar
            CHECK (sq.getTakeState() == seq::TakeState::idle && ! sq.recording.load() && sq.isRunning(),
                   "the take stops by itself after its length, and the pattern keeps playing");
            const int snaresBefore = hitsOf (p, DrumSynth::snare);
            run (p, (int) std::lround (16.0 * stepLen / 512.0) + 1, nullptr);
            CHECK (hitsOf (p, DrumSynth::snare) == snaresBefore + 1, "and plays back from the pattern");
            p.undo();
            CHECK (seq::partsOf (sq.patterns[0]).empty(), "Undo removes the entire recorded pattern take");
            p.redo();
            CHECK (sq.patterns[0].lanes[(size_t) sdLane].steps[4].on
                   && sq.patterns[0].lanes[(size_t) bdLane].steps[0].on, "Redo restores the recorded pattern take");

            // the next take goes into the next empty pattern, as long as asked
            sq.takeBars = 16;
            CHECK (p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum }) == 1 && sq.current.load() == 1 && p.getSequencer().patterns[1].length == 256,
                   "the next take gets the next empty pattern (Pattern 2), 16 bars = 256 steps");
            sq.stopTake();
            CHECK (! sq.recording.load(), "pressing Rec again ends the take");

            // Delete take: clears the last take and keeps its slot for the retake
            p.editSequencer ([] (seq::Sequencer& s) { s.patterns[1].lanes[1].steps[3].on = true; });   // a take that didn't work
            CHECK (p.deleteLastTake() == 1 && seq::partsOf (p.getSequencer().patterns[1]).empty() && sq.current.load() == 1
                       && ! seq::partsOf (p.getSequencer().patterns[0]).empty(),
                   "Delete take clears only the last take's pattern and stays on it");
            CHECK (p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum }) == 1, "the retake records into the same slot");
            p.editSequencer ([] (seq::Sequencer& s) { s.patterns[1].lanes[1].steps[0].on = true; });
            CHECK (p.deleteLastTake() == 1 && ! sq.recording.load() && seq::partsOf (p.getSequencer().patterns[1]).empty(),
                   "during a take, Delete take stops it and clears it");
            p.editSequencer ([] (seq::Sequencer& s) { for (int i = 1; i < seq::kNumPatterns; ++i) s.patterns[(size_t) i].lanes[1].steps[0].on = true; });
            CHECK (p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum }) == seq::kNumPatterns && sq.patternCount() == seq::kNumPatterns + 1,
                   "with every pattern in use, Rec records into a new one");
            sq.stopTake();
            p.editSequencer ([] (seq::Sequencer& s)
            {
                while (s.patternCount() < seq::kMaxPatterns) s.claim (s.patternCount());
                for (auto& pattern : s.patterns)
                {
                    if (pattern.lanes.size() < 2) pattern.lanes = seq::Sequencer::defaultLanes();
                    pattern.lanes[1].steps[0].on = true;
                }
            });
            CHECK (p.startRecordingTake (err) < 0 && err.isNotEmpty(), "at the most patterns a set can hold, Rec says so");

            // the Rec settings are saved
            CHECK (seq::Sequencer().clickWhileRecording.load() && seq::Sequencer().countInBars.load() == 1 && seq::Sequencer().takeBars.load() == 4,
                   "by default: a 1-bar count-in, 4-bar takes and the click on");
            sq.countInBars = 4;
            sq.clickWhileRecording = false;
            seq::Sequencer copy;
            copy.fromTree (p.getSequencer().toTree ([] (int u) { return u; }), [] (int i) { return i; });
            CHECK (copy.countInBars.load() == 4 && copy.takeBars.load() == 16 && ! copy.clickWhileRecording.load(), "the Rec settings are saved (Click off stays off)");
        }

        // the Seq page's pattern slots (a host's seqPageWithPatterns): banks of 16, past pattern 16
        {
            SliceLabProcessor p;
            PatternSlots slots (p);
            slots.setSize (900, 44);
            auto& sq = p.getSequencerUnlocked();
            juce::String status;
            slots.onStatus = [&status] (const juce::String& m, bool) { status = m; };
            CHECK (sq.patternCount() == PatternSlots::numSlots && slots.getBank() == 0 && slots.lastBank() == 1,
                   "16 patterns: the strip shows 1-16, and a second bank starts with the next new one");
            CHECK (slots.slotAt (slots.slotBounds (3).getCentre().toInt()) == 3 && slots.slotBounds (16).isEmpty(),
                   "slots are pattern numbers; one in another bank isn't on show");
            CHECK (slots.arrowAt ({ 2, 20 }) == -1 && slots.arrowAt ({ 897, 20 }) == 1 && slots.arrowAt (slots.slotBounds (0).getCentre().toInt()) == 0,
                   "an arrow at each end");
            slots.showBank (1);
            CHECK (slots.getBank() == 1 && slots.slotAt (slots.slotBounds (16).getCentre().toInt()) == 16, "the right arrow shows 17-32");
            slots.showBank (5);
            CHECK (slots.getBank() == 1, "and no further than the next new pattern");
            slots.openSlot (16);
            CHECK (sq.patternCount() == 17 && sq.current.load() == 16, "tapping slot 17 starts a new pattern 17 and shows it");
            p.editSequencer ([] (seq::Sequencer& s) { for (auto& pattern : s.patterns) pattern.lanes[1].steps[0].on = true; });
            slots.showBank (0);
            const int copy = slots.copyNow (2);
            CHECK (copy == 17 && sq.patternCount() == 18 && sq.current.load() == 17 && slots.getBank() == 1
                       && sq.patterns[17].lanes[1].steps[0].on && status.contains ("pattern 18"),
                   "with 1-17 in use, Copy makes pattern 18 and the strip goes to its bank: " + status);
            p.openPattern (4);
            slots.tick();
            CHECK (slots.getBank() == 0, "opening a pattern elsewhere brings the strip to its bank");
            slots.deleteNow (17);
            slots.deleteNow (16);
            slots.showBank (1);
            CHECK (slots.getBank() == 1, "the bank with the next new pattern stays there after deleting");
        }

        // Rec while already playing: the count-in starts at the next bar line, and the take starts on a bar
        {
            SliceLabProcessor p;
            fresh (p);
            clearPattern (p);
            auto& sq = p.getSequencerUnlocked();
            sq.setInternalPlay (true);
            run (p, (int) std::lround (6.0 * stepLen / 512.0), nullptr);   // mid-bar (step 7)
            sq.countInBars = 1;
            sq.takeBars = 2;
            juce::String err;
            p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum });
            run (p, 1, nullptr);
            CHECK (sq.getTakeState() == seq::TakeState::countIn && std::abs (sq.takeOrigin() - 8.0) < 1.0e-9,
                   "mid-bar, a 1-bar count-in runs from the next bar line: the take starts at bar 3 (beat 8)");
            CHECK (sq.countInBeatsLeft() > 4, "it waits for the bar line before counting the 4 beats");
        }

        // Live's loop wraps in the middle of a take: the take carries on for all its bars
        {
            seq::Sequencer sq;
            const double sr = 48000.0, bpm = 120.0, loopBeats = 32.0;   // an 8-bar loop in Live
            const int block = 512;
            const double bpb = block * bpm / 60.0 / sr;
            seq::Event ev[256];
            double ppq = 16.0;                                           // Live at bar 5
            double played = 0.0, recorded = 0.0;
            auto step = [&]
            {
                sq.process (block, sr, bpm, true, ppq, ev, 256);
                if (sq.getTakeState() == seq::TakeState::recording) recorded += bpb;
                ppq += bpb; played += bpb;
                if (ppq >= loopBeats) ppq -= loopBeats;                  // Live wraps back to bar 1
            };
            step();
            sq.takeBars = 4;
            sq.countInBars = 1;
            sq.startTake (0);
            bool wrappedWhileRecording = false, acceptsAfterWrap = false;
            double offsetAfterWrap = -1.0;
            for (int i = 0; i < 4000 && (sq.getTakeState() != seq::TakeState::idle || played < 1.0); ++i)
            {
                const double before = ppq;
                step();
                if (ppq < before && sq.getTakeState() == seq::TakeState::recording) wrappedWhileRecording = true;
                if (wrappedWhileRecording && offsetAfterWrap < 0.0 && ppq > 2.0)
                {
                    acceptsAfterWrap = sq.takeAccepts (ppq);
                    offsetAfterWrap = ppq - sq.takeOrigin();
                }
            }
            CHECK (wrappedWhileRecording, "the test's loop wraps during the take");
            CHECK (std::abs (recorded - 16.0) < 2.0 * bpb, "a 4-bar take records 4 bars even when Live's loop wraps in the middle ("
                                                           + std::to_string (recorded / 4.0) + " bars)");
            CHECK (acceptsAfterWrap && offsetAfterWrap > 10.0 && offsetAfterWrap < 11.0,
                   "hits after the wrap land later in the take, not back at its start (beat " + std::to_string (offsetAfterWrap) + ")");
        }

        // Patterns page: play one pattern, pause it where it is, carry on, stop back to the start
        {
            SliceLabProcessor p;
            fresh (p);
            auto& sq = p.getSequencerUnlocked();
            sq.auditionPlay (3);
            run (p, (int) std::lround (6.0 * stepLen / 512.0), nullptr);   // to step 7
            const int at = sq.getStep();
            CHECK (sq.current.load() == 3 && sq.isRunning() && (at == 5 || at == 6), "play runs that pattern from its first step (" + std::to_string (at) + ")");
            sq.auditionPause();
            run (p, 20, nullptr);
            CHECK (! sq.isRunning() && sq.getPausedPattern() == 3 && sq.getPausedStep() == at, "pause stops it and holds its place");
            sq.auditionPlay (3);
            run (p, 1, nullptr);
            CHECK (sq.isRunning() && sq.getStep() == at + 1 && sq.getPausedPattern() < 0, "play again carries on from where it paused");
            sq.auditionPause();
            sq.auditionPlay (5);
            run (p, 1, nullptr);
            CHECK (sq.current.load() == 5 && sq.getStep() == 0, "playing another pattern starts that one from the top");
            sq.auditionStop();
            run (p, 1, nullptr);
            CHECK (! sq.isRunning() && sq.getPausedPattern() < 0, "stop stops it");
            sq.auditionPlay (5);
            run (p, 1, nullptr);
            CHECK (sq.getStep() == 0, "after stop, play starts from the top");
        }
    }


    std::cout << "Stem export\n";
    {
        struct Head : juce::AudioPlayHead
        {
            double ppq = 0.0, bpm = 120.0;
            bool playing = true;
            juce::Optional<PositionInfo> getPosition() const override
            {
                PositionInfo i;
                i.setBpm (bpm);
                i.setPpqPosition (ppq);
                i.setPpqPositionOfLastBarStart (std::floor (ppq / 4.0) * 4.0);
                i.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
                i.setIsPlaying (playing);
                return i;
            }
        };
        auto prepare = [] (SliceLabProcessor& p, double rate)
        {
            p.setPlayConfigDetails (0, 2, rate, 512);
            auto layout = p.getBusesLayout();
            for (auto& in : layout.inputBuses) in = juce::AudioChannelSet::disabled();
            p.setBusesLayout (layout);
            p.prepareToPlay (rate, 512);
        };
        auto readWav = [] (const juce::File& f, double* rate = nullptr, int* bits = nullptr, bool* isFloat = nullptr)
        {
            juce::WavAudioFormat wav;
            juce::AudioBuffer<float> b;
            if (auto r = std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (f.createInputStream().release(), true)))
            {
                b.setSize ((int) r->numChannels, (int) r->lengthInSamples);
                r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
                if (rate != nullptr) *rate = r->sampleRate;
                if (bits != nullptr) *bits = (int) r->bitsPerSample;
                if (isFloat != nullptr) *isFloat = r->usesFloatingPointData;
            }
            return b;
        };
        auto firstAbove = [] (const juce::AudioBuffer<float>& b, float th)
        {
            for (int i = 0; i < b.getNumSamples(); ++i)
                if (std::abs (b.getSample (0, i)) > th) return i;
            return -1;
        };
        auto byName = [] (const juce::Array<juce::File>& files, const juce::String& part)
        {
            for (const auto& f : files) if (f.getFileName().contains (part)) return f;
            return juce::File();
        };

        // a program to chop: a 0.3 s sine as one slice
        auto makeSet = [] (SliceLabProcessor& p)
        {
            SampleData d;
            d.audio = makeSine (440.0, 13230);
            d.sampleRate = SR;
            d.name = "Keys";
            Slice sl; sl.start = 0; sl.end = 13230;
            d.slices.push_back (sl);
            p.addProgramFromAudio (d, "Keys");
            p.editSequencer ([] (seq::Sequencer& s)
            {
                auto& lanes = s.pattern().lanes;
                for (auto& l : lanes) l.clear();
                for (int i : { 0, 4, 8, 12 }) lanes[1].steps[(size_t) i].on = true;       // kick
                for (int i : { 4, 12 }) lanes[2].steps[(size_t) i].on = true;             // snare
                for (int i = 0; i < 16; i += 2) lanes[11].steps[(size_t) i].on = true;    // closed hat
                lanes[10].steps[15].on = true;                                             // open hat on the last step: rings past the end
                seq::Lane chop;
                chop.kind = seq::LaneKind::chop;
                chop.index = 0;
                chop.steps[2].on = true;
                lanes.push_back (chop);
            });
        };

        const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("SliceLabStemTest");
        tmp.deleteRecursively();

        SliceLabProcessor src;
        prepare (src, SR);
        makeSet (src);
        const auto list = stems::patternStems (src, 0, true);
        CHECK (list.size() == 5 && list.back() == SliceLabProcessor::stemSampler && src.getStemName (list.back()) == "Keys"
                 && src.getStemName (SliceLabProcessor::stemDrumVoice0) == "Analog Kick"
                 && src.getStemName (SliceLabProcessor::stemHybridVoice0) == "Hybrid Kick",
               "the pattern's stems: kick, snare, open hat, closed hat and the program's chops (" + std::to_string (list.size()) + ")");

        std::array<juce::String, stems::mixIndex + 1> names;
        for (int k = 0; k <= stems::mixIndex; ++k) names[(size_t) k] = src.getStemName (k);

        stems::Settings st;
        st.bars = 1;
        st.bpm = 120.0;
        st.sampleRate = 48000.0;
        st.mix = true;
        st.folder = tmp;
        auto copy = src.createRenderCopy();
        const auto r = stems::renderPattern (*copy, st, names);
        CHECK (r.error.isEmpty() && r.files.size() == 6, "renders 5 stems and the mix (" + std::to_string (r.files.size()) + " files) "
                                                          + r.error.toStdString());
        CHECK (r.folder.getFileName() == "Pattern 01 - 1 bar - 120 BPM" && byName (r.files, "01 Analog Kick.wav").existsAsFile()
                 && byName (r.files, "05 Keys.wav").existsAsFile() && byName (r.files, "00 Full mix.wav").existsAsFile(),
               "files are named and numbered: " + r.folder.getFileName().toStdString() + " / " + [&] { juce::StringArray n; for (auto& f : r.files) n.add (f.getFileName()); return n.joinIntoString (", "); }().toStdString());

        double rate = 0; int bits = 0; bool isFloat = false;
        const auto kick = readWav (byName (r.files, "Kick"), &rate, &bits, &isFloat);
        CHECK (rate == 48000.0 && bits == 32 && isFloat && kick.getNumChannels() == 2,
               "WAV, 48 kHz, 32-bit float, stereo");
        CHECK (kick.getNumSamples() == 96000, "loop-ready: exactly 1 bar at 120 BPM (96000 samples, got " + std::to_string (kick.getNumSamples()) + ")");
        const int kickStart = firstAbove (kick, 1.0e-3f);
        CHECK (kickStart >= 0 && kickStart < 10, "the kick starts on the downbeat (" + std::to_string (kickStart) + ")");
        const auto snare = readWav (byName (r.files, "Snare"));
        const int snareStart = firstAbove (snare, 1.0e-3f);
        CHECK (std::abs (snareStart - 24000) < 30, "the snare lands on beat 2 (" + std::to_string (snareStart) + ")");
        const auto keys = readWav (byName (r.files, "Keys"));
        const int keysStart = firstAbove (keys, 1.0e-3f);
        CHECK (std::abs (keysStart - 12000) < 30 && kick.getMagnitude (0, 0, 96000) > 0.05f,
               "the chop lands on step 3 (" + std::to_string (keysStart) + ")");

        // the stems add up to the mix
        const auto mix = readWav (byName (r.files, "Full mix"));
        juce::AudioBuffer<float> sum (2, 96000);
        sum.clear();
        for (const auto& f : r.files)
            if (! f.getFileName().contains ("Full mix"))
            {
                const auto b = readWav (f);
                for (int c = 0; c < 2; ++c) sum.addFrom (c, 0, b, c, 0, 96000);
            }
        float maxDiff = 0.0f;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 96000; ++i) maxDiff = juce::jmax (maxDiff, std::abs (sum.getSample (c, i) - mix.getSample (c, i)));
        CHECK (maxDiff < 1.0e-5f, "the stems add up to the full mix (max difference " + std::to_string (maxDiff) + ")");

        // what's rendered is what plays: the same pattern played live at 48 kHz (from a fresh copy)
        {
            auto live = src.createRenderCopy();
            prepare (*live, 48000.0);
            Head h;
            live->setPlayHead (&h);
            juce::AudioBuffer<float> out (2, 512), all (2, 96000 + 48000 * 3);
            all.clear();
            juce::MidiBuffer none;
            for (int pos = 0; pos < all.getNumSamples(); pos += 512)
            {
                const int n = juce::jmin (512, all.getNumSamples() - pos, pos < 96000 ? 96000 - pos : 512);
                h.playing = pos < 96000;
                h.ppq = pos * 120.0 / 60.0 / 48000.0;
                out.setSize (2, n, false, false, true);
                out.clear();
                live->processBlock (out, none);
                for (int c = 0; c < 2; ++c) all.copyFrom (c, pos, out, c, 0, n);
                if (n < 512) pos -= 512 - n;
            }
            live->setPlayHead (nullptr);
            // fold the tail onto the start, as loop-ready does
            for (int c = 0; c < 2; ++c)
                for (int i = 96000; i < all.getNumSamples(); ++i) all.addSample (c, (i - 96000) % 96000, all.getSample (c, i));
            float d = 0.0f;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 96000; ++i) d = juce::jmax (d, std::abs (all.getSample (c, i) - mix.getSample (c, i)));
            CHECK (d < 1.0e-6f, "the rendered mix is the same, sample for sample, as SliceLab playing it (max difference " + std::to_string (d) + ")");
        }

        // loop-ready = the "with tail" render with its tail folded back onto the start
        {
            auto s2 = st;
            s2.loopReady = false;
            s2.mix = false;
            auto c2 = src.createRenderCopy();
            const auto r2 = stems::renderPattern (*c2, s2, names);
            const auto oh = readWav (byName (r2.files, "Open hat"));
            const auto ohLoop = readWav (byName (r.files, "Open hat"));
            CHECK (oh.getNumSamples() > 96000 + 4800 && oh.getNumSamples() < 96000 + 48000 * 10,
                   "with tail: the open hat rings on past the bar (" + std::to_string (oh.getNumSamples()) + " samples)");
            float d = 0.0f;
            for (int i = 0; i < 96000; ++i)
            {
                const float folded = oh.getSample (0, i) + (96000 + i < oh.getNumSamples() ? oh.getSample (0, 96000 + i) : 0.0f);
                d = juce::jmax (d, std::abs (folded - ohLoop.getSample (0, i)));
            }
            CHECK (d < 1.0e-6f && ohLoop.getMagnitude (0, 0, 2000) > 1.0e-3f,
                   "loop-ready: the tail that rings past the end is mixed back onto the start");
        }

        // 24-bit, 44.1 kHz, drums as one stem, an unticked stem
        {
            auto s3 = st;
            s3.bitDepth = 24;
            s3.sampleRate = 44100.0;
            s3.drumsPerVoice = false;
            s3.mix = false;
            s3.skip[(size_t) SliceLabProcessor::stemSampler] = true;
            auto c3 = src.createRenderCopy();
            const auto r3 = stems::renderPattern (*c3, s3, names);
            double rate3 = 0; int bits3 = 0; bool float3 = true;
            const auto d3 = readWav (byName (r3.files, "Drums"), &rate3, &bits3, &float3);
            CHECK (r3.files.size() == 1 && rate3 == 44100.0 && bits3 == 24 && ! float3 && d3.getNumSamples() == 88200,
                   "24-bit at 44.1 kHz, drums in one stem, unticked stems left out (" + std::to_string (r3.files.size()) + " files)");
        }

        // an empty pattern exports nothing (and leaves no folder)
        {
            SliceLabProcessor e;
            prepare (e, SR);
            e.editSequencer ([] (seq::Sequencer& s) { for (auto& l : s.pattern().lanes) l.clear(); });
            auto ce = e.createRenderCopy();
            const auto re = stems::renderPattern (*ce, st, names);
            CHECK (re.files.isEmpty() && re.error.isNotEmpty() && ! re.folder.exists(), "an empty pattern: no files, and it says so");
        }

        // the stem tap doesn't change what Live hears
        {
            auto a = src.createRenderCopy(), b = src.createRenderCopy();
            prepare (*a, SR);
            prepare (*b, SR);
            b->setStemTap (true, 512);
            Head ha, hb;
            a->setPlayHead (&ha);
            b->setPlayHead (&hb);
            float d = 0.0f;
            juce::AudioBuffer<float> oa (2, 512), ob (2, 512);
            juce::MidiBuffer none;
            for (int k = 0; k < 200; ++k)
            {
                oa.clear(); ob.clear();
                a->processBlock (oa, none);
                b->processBlock (ob, none);
                ha.ppq = hb.ppq += 512.0 / SR * 2.0;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < 512; ++i) d = juce::jmax (d, std::abs (oa.getSample (c, i) - ob.getSample (c, i)));
            }
            a->setPlayHead (nullptr);
            b->setPlayHead (nullptr);
            CHECK (d == 0.0f, "turning the stem tap on doesn't change the output at all");
        }

        // Record from Live: MIDI from Live (bass on ch 16, a kick on ch 10), started mid-bar
        {
            SliceLabProcessor p;
            prepare (p, SR);
            p.editSequencer ([] (seq::Sequencer& s) { for (auto& l : s.pattern().lanes) l.clear(); });
            stems::Settings rs;
            rs.folder = tmp;
            rs.mix = true;
            auto rec = std::make_unique<stems::LiveRecording> (p, rs);
            CHECK (rec->isOk() && rec->getState() == SliceLabProcessor::StemCapture::armed, "record from Live: armed");
            Head h;
            h.ppq = 6.0;   // bar 2, beat 3
            h.playing = false;
            p.setPlayHead (&h);
            juce::AudioBuffer<float> out (2, 512);
            juce::MidiBuffer none;
            for (int k = 0; k < 5; ++k) { out.clear(); p.processBlock (out, none); }
            CHECK (rec->getState() == SliceLabProcessor::StemCapture::armed && rec->getSeconds() == 0.0, "waits while Live is stopped");
            h.playing = true;
            for (int k = 0; k < 200; ++k)
            {
                juce::MidiBuffer m;
                if (k == 0)
                {
                    m.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), 0);
                    m.addEvent (juce::MidiMessage::noteOn (16, 40, (juce::uint8) 100), 0);
                }
                if (k == 40) m.addEvent (juce::MidiMessage::noteOff (16, 40), 0);
                out.clear();
                p.processBlock (out, m);
                h.ppq += 512.0 / SR * 2.0;
            }
            CHECK (rec->getState() == SliceLabProcessor::StemCapture::recording, "records once Live plays");
            h.playing = false;
            out.clear();
            p.processBlock (out, none);
            CHECK (rec->getState() == SliceLabProcessor::StemCapture::finished, "stops when Live stops");
            const auto res = rec->finish();
            p.setPlayHead (nullptr);
            CHECK (res.error.isEmpty() && res.folder.getFileName() == "Recording from bar 2 - 120 BPM",
                   "the folder says where it starts in Live: " + res.folder.getFileName().toStdString() + " " + res.error.toStdString());
            const auto bassF = byName (res.files, "Bass"), kickF = byName (res.files, "Kick");
            CHECK (bassF.getFileName() == "02 Bass.wav" && kickF.getFileName() == "01 Analog Kick.wav",
                   "the stems left are numbered 01, 02 ... with no gaps (" + bassF.getFileName().toStdString() + ")");
            CHECK (res.files.size() == 3 && bassF.existsAsFile() && kickF.existsAsFile() && byName (res.files, "Full mix").existsAsFile(),
                   "keeps only the stems that played: kick, bass and the mix (" + std::to_string (res.files.size()) + " files)");
            double rr = 0;
            const auto bassB = readWav (bassF, &rr);
            const auto kickB = readWav (kickF);
            const int pad = (int) std::lround (1.0 * SR);   // 2 beats at 120 BPM back to the bar line
            CHECK (rr == SR && bassB.getNumSamples() == pad + 200 * 512,
                   "at Live's sample rate, padded back to the bar line (" + std::to_string (bassB.getNumSamples()) + " samples)");
            const int kickAt = firstAbove (kickB, 1.0e-3f);
            CHECK (kickB.getMagnitude (0, 0, pad) == 0.0f && kickAt >= pad && kickAt < pad + 20,
                   "the kick sits where Live played it (" + std::to_string (kickAt - pad) + " samples in)");
            CHECK (bassB.getMagnitude (0, pad, 40 * 512) > 0.01f && kickB.getMagnitude (0, pad + 150 * 512, 50 * 512) < 1.0e-3f,
                   "the bass stem has the bass; the kick stem only the kick");
        }
        // the Grid page's song: one file per track, the whole song long
        {
            SliceLabProcessor sp;
            prepare (sp, SR);
            makeSet (sp);
            sp.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& r : s.song.rows)
                {
                    if (r.kind == seq::RowKind::drums) r.blocks = { { 0, 0, 1 }, { 0, 3, 1 } };
                    if (r.kind == seq::RowKind::chops) r.blocks = { { 0, 1, 1 } };
                }
                s.songMode = true;
            });
            const auto sl = stems::songStems (sp, false);
            CHECK (sl.size() == 2 && sl[0] == SliceLabProcessor::stemDrums && sl[1] == SliceLabProcessor::stemSampler,
                   "the song's stems: the drums and the chops (" + std::to_string (sl.size()) + ")");
            std::array<juce::String, stems::mixIndex + 1> nm;
            for (int k = 0; k <= stems::mixIndex; ++k) nm[(size_t) k] = sp.getStemName (k);
            stems::Settings ss;
            ss.song = true;
            ss.bpm = 120.0;
            ss.sampleRate = 48000.0;
            ss.drumsPerVoice = false;
            ss.mix = true;
            ss.folder = tmp;
            auto songCopy = sp.createRenderCopy();
            // Live runs plug-ins from "/", where nothing can be written: temp files must go in the export folder
            const auto startDir = juce::File::getCurrentWorkingDirectory();
            juce::File ("/").setAsCurrentWorkingDirectory();
            const auto rs = stems::renderPattern (*songCopy, ss, nm);
            startDir.setAsCurrentWorkingDirectory();
            CHECK (rs.error.isEmpty() && rs.files.size() == 3 && rs.folder.getFileName() == "Grid - 4 bars - 120 BPM",
                   "renders the song: drums, chops and the mix (" + std::to_string (rs.files.size()) + " files in "
                     + rs.folder.getFileName().toStdString() + ") " + rs.error.toStdString());
            if (! byName (rs.files, "Drums").existsAsFile() || ! byName (rs.files, "Keys").existsAsFile()) { CHECK (false, "song files missing"); }
            else {
            const auto drumsB = readWav (byName (rs.files, "Drums"));
            const auto chopsB = readWav (byName (rs.files, "Keys"));
            const int barS = 96000;                                   // 1 bar at 120 BPM, rendered at 48 kHz
            CHECK (drumsB.getNumSamples() == chopsB.getNumSamples() && drumsB.getNumSamples() >= 4 * barS,
                   "every file is the same length, at least the 4 bars (" + std::to_string (drumsB.getNumSamples()) + ")");
            const int chopAt = firstAbove (chopsB, 1.0e-3f);
            CHECK (std::abs (chopAt - (barS + 12000)) < 30,          // step 3 of bar 2
                   "the chops start in bar 2, where their block is (" + std::to_string (chopAt - barS) + " samples into bar 2)");
            CHECK (drumsB.getMagnitude (0, 2 * barS, barS / 2) < 1.0e-3f && drumsB.getMagnitude (0, 3 * barS, barS) > 0.01f,
                   "the drums are quiet in bar 3 and play again in bar 4");
            }
            CHECK (! sp.getSequencer().song.loop && sp.getSequencer().playsSong(), "rendering doesn't change the set");

            // Grid tracks: only the ticked rows (even a muted one), a range of bars, and how the files end
            sp.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& r : s.song.rows) if (r.kind == seq::RowKind::chops) r.mute = true;
            });
            int chopsRow = -1, drumsRow = -1;
            for (int i = 0; i < (int) sp.getSequencer().song.rows.size(); ++i)
            {
                if (sp.getSequencer().song.rows[(size_t) i].kind == seq::RowKind::chops) chopsRow = i;
                if (sp.getSequencer().song.rows[(size_t) i].kind == seq::RowKind::drums) drumsRow = i;
            }
            auto gridSettings = [&] (std::vector<int> chosen, int start, int barsN, int endsMode)
            {
                stems::Settings g;
                g.song = true;
                g.bpm = 120.0;
                g.sampleRate = 48000.0;
                g.drumsPerVoice = false;
                g.folder = tmp;
                g.songRows = chosen;
                g.songStartBar = start;
                g.songBars = barsN;
                g.songEnds = endsMode;
                g.skip.fill (true);
                for (int row : chosen) for (int k : stems::rowStems (sp, row, false)) g.skip[(size_t) k] = false;
                return g;
            };
            {
                auto c = sp.createRenderCopy();
                const auto res = stems::renderPattern (*c, gridSettings ({ chopsRow }, 0, 0, stems::Settings::endsRingOut), nm);
                CHECK (res.files.size() == 1 && byName (res.files, "Keys").existsAsFile(),
                       "a ticked track renders even when it's muted on the Grid, and only the ticked ones ("
                         + std::to_string (res.files.size()) + " files) " + res.error.toStdString());
            }
            {
                auto c = sp.createRenderCopy();
                const auto res = stems::renderPattern (*c, gridSettings ({ drumsRow, chopsRow }, 1, 3, stems::Settings::endsCut), nm);
                const int barS = 96000;
                const auto d = res.files.size() == 2 ? readWav (byName (res.files, "Drums")) : juce::AudioBuffer<float>();
                const auto k = res.files.size() == 2 ? readWav (byName (res.files, "Keys")) : juce::AudioBuffer<float>();
                CHECK (res.files.size() == 2 && d.getNumSamples() == 3 * barS && k.getNumSamples() == 3 * barS
                       && res.folder.getFileName() == "Grid bars 2-4 - 120 BPM",
                       "bars 2-4, cut at the end: every file is exactly 3 bars (" + std::to_string (d.getNumSamples()) + ", "
                         + res.folder.getFileName().toStdString() + ")");
                if (k.getNumSamples() > 0)
                    CHECK (std::abs (firstAbove (k, 1.0e-3f) - 12000) < 30, "the files start at the first exported bar (the chops in bar 2)");
            }
            {
                auto c = sp.createRenderCopy();
                const auto res = stems::renderPattern (*c, gridSettings ({ drumsRow }, 3, 1, stems::Settings::endsLoopReady), nm);
                const auto d = res.files.size() == 1 ? readWav (res.files[0]) : juce::AudioBuffer<float>();
                CHECK (d.getNumSamples() == 96000 && d.getMagnitude (0, 0, 2000) > 0.01f,
                       "loop-ready: exactly the bars, starting on the beat (" + std::to_string (d.getNumSamples()) + ")");
            }
            {
                // SliceBox's "Main mix": the ticked tracks play, only the mix is written, and it rings out
                auto g = gridSettings ({ drumsRow, chopsRow }, 0, 0, stems::Settings::endsRingOut);
                g.mix = true;
                g.skip.fill (true);
                auto c = sp.createRenderCopy();
                const auto res = stems::renderPattern (*c, g, nm);
                const auto m = res.files.size() == 1 ? readWav (res.files[0]) : juce::AudioBuffer<float>();
                CHECK (res.files.size() == 1 && res.files[0].getFileName().containsIgnoreCase ("mix"),
                       "the main mix alone: one file (" + std::to_string (res.files.size()) + ") " + res.error.toStdString());
                CHECK (m.getNumSamples() > 4 * 96000 && m.getMagnitude (0, 3 * 96000, 96000) > 0.01f,
                       "it's the whole song, with the drums in bar 4, and its tail rings out ("
                         + std::to_string (m.getNumSamples()) + " samples)");
            }
        }
        tmp.deleteRecursively();
    }

    // The Hybrid machine: a model of the TR-909's voicing board (service notes, June 1984).
    {
        std::cout << "\nHybrid drum machine\n";
        SliceLabProcessor p;
        DrumSynth ds;
        ds.attach (p.apvts);
        constexpr double fs = 48000.0;
        ds.prepare (fs);
        auto setP = [&] (const juce::String& id, float v) { auto* q = p.apvts.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };
        setP ("drum_hybrid", 1.0f);
        auto play = [&] (int v, bool accent, double seconds)
        {
            ds.reset();
            const int n = (int) (seconds * fs);
            std::vector<float> l ((size_t) n), r ((size_t) n);
            ds.trigger (v, accent);
            ds.render (l.data(), r.data(), n);
            return l;
        };
        auto peakOf = [] (const std::vector<float>& x, size_t a = 0, size_t b = SIZE_MAX)
        { float m = 0; for (size_t i = a; i < std::min (b, x.size()); ++i) m = std::max (m, std::abs (x[i])); return m; };
        auto decayOf = [&] (const std::vector<float>& x)
        {
            const size_t w = (size_t) (0.01 * fs), hop = (size_t) (0.001 * fs);
            std::vector<float> env;
            for (size_t i = 0; i + w <= x.size(); i += hop)
            {
                float e = 0.0f;
                for (size_t j = i; j < i + w; ++j) e = std::max (e, std::abs (x[j]));
                env.push_back (e);
            }
            size_t at = 0;
            for (size_t i = 0; i < env.size(); ++i) if (env[i] > env[at]) at = i;
            size_t last = at;
            for (size_t i = at; i < env.size(); ++i) if (env[i] >= 0.1f * env[at]) last = i;
            return (double) (last - at) * (double) hop / fs;
        };
        auto pitchOf = [&] (const std::vector<float>& x, double from, double to, double lo, double hi)
        {
            const int a = (int) (from * fs), b = std::min ((int) x.size(), (int) (to * fs));
            double best = 0.0, bestF = 0.0;
            for (double f = lo; f < hi; f *= 1.002)
            {
                const double w = juce::MathConstants<double>::twoPi * f / fs;
                double cr = 1, ci = 0, re = 0, im = 0;
                const double rr = std::cos (w), ri = std::sin (w);
                for (int i = a; i < b; ++i)
                {
                    const double win = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (i - a) / (b - a));
                    re += x[(size_t) i] * win * cr; im += x[(size_t) i] * win * ci;
                    const double t = cr * rr - ci * ri; ci = cr * ri + ci * rr; cr = t;
                }
                if (re * re + im * im > best) { best = re * re + im * im; bestF = f; }
            }
            return bestF;
        };
        auto at = [&] (const std::vector<float>& x, double from, double to) { return peakOf (x, (size_t) (from * fs), (size_t) (to * fs)); };
        auto knob = [&] (int v, const char* k, float value) { setP (DrumSynth::hybridParamId (v, k), value); };
        using H = DrumSynth;

        CHECK (ds.isHybrid() && ds.nameOf (H::cowbell) == "Ride" && ds.nameOf (H::cymbal) == "Crash" && ds.nameOf (H::kick) == "Kick",
               "the Hybrid machine names its voices: Ride and Crash in the cowbell and cymbal slots");
        setP ("drum_lt_alt", 1.0f);
        CHECK (! ds.isAlt (H::lowTom) && ds.nameOf (H::lowTom) == "Low tom", "the Analog machine's conga switch doesn't apply to it");
        setP ("drum_lt_alt", 0.0f);

        // every voice: a normal hit at the knobs' defaults peaks with the Analog machine's levels,
        // and accented hits are louder (page 9: about twice as tall with the knobs centred)
        for (int v = 0; v < H::numVoices; ++v)
        {
            const auto n = play (v, false, 2.0), a = play (v, true, 2.0);
            const float pn = peakOf (n), pa = peakOf (a);
            CHECK (pn > 0.4f && pn < 0.7f && pa > pn * (v == H::rim ? 1.2f : 1.8f) && pa < pn * 2.2f,
                   (ds.nameOf (v) + ": normal peak " + juce::String (pn, 2) + ", accent " + juce::String (pa, 2)).toStdString());
        }

        // Kick: the pitch drops from the attack to ~52 Hz; Tune sets how long the drop takes,
        // Decay how long it rings, Attack how big the click is
        {
            const auto k = play (H::kick, false, 1.0);
            const double early = pitchOf (k, 0.004, 0.016, 60, 300), late = pitchOf (k, 0.12, 0.3, 30, 150);
            CHECK (std::abs (late - 52.0) < 4.0 && early > 1.5 * late,
                   "kick: pitch falls from " + std::to_string ((int) early) + " to " + std::to_string ((int) late) + " Hz");
            knob (H::kick, "tune", 100.0f);
            const double longSweep = pitchOf (play (H::kick, false, 1.0), 0.03, 0.07, 30, 200);
            knob (H::kick, "tune", 0.0f);
            const double shortSweep = pitchOf (play (H::kick, false, 1.0), 0.03, 0.07, 30, 200);
            knob (H::kick, "tune", 50.0f);
            CHECK (longSweep > shortSweep * 1.15, "kick: Tune stretches the pitch drop (" + std::to_string ((int) shortSweep)
                                                   + " -> " + std::to_string ((int) longSweep) + " Hz at 30-70 ms)");
            knob (H::kick, "decay", 0.0f);
            const double dShort = decayOf (play (H::kick, false, 3.0));
            knob (H::kick, "decay", 100.0f);
            const double dLong = decayOf (play (H::kick, false, 3.0));
            knob (H::kick, "decay", 50.0f);
            CHECK (dShort < 0.06 && dLong > 0.6, "kick: Decay " + std::to_string ((int) (dShort * 1000)) + " .. "
                                                  + std::to_string ((int) (dLong * 1000)) + " ms");
            // the click is the pulse generator's negative-going pulse, before the body swings up
            auto dip = [&] (const std::vector<float>& x) { float m = 0; for (int i = 0; i < (int) (0.0008 * fs); ++i) m = std::min (m, x[(size_t) i]); return m; };
            knob (H::kick, "attack", 0.0f);
            const float noClick = dip (play (H::kick, false, 0.1));
            knob (H::kick, "attack", 100.0f);
            const float click = dip (play (H::kick, false, 0.1));
            knob (H::kick, "attack", 50.0f);
            CHECK (click < -0.2f && noClick > -0.05f, "kick: Attack adds the click (" + juce::String (noClick, 2).toStdString()
                                                        + " -> " + juce::String (click, 2).toStdString() + ")");
        }

        // Snare: VCO-1 at ~180 Hz (VCO-2 1.47x above); Tone lengthens the noise; Snappy adds the high noise
        {
            const double f = pitchOf (play (H::snare, false, 0.5), 0.0, 0.04, 100, 400);
            CHECK (f > 170.0 && f < 195.0, "snare: " + std::to_string ((int) f) + " Hz");
            knob (H::snare, "tone", 0.0f);
            const double tShort = decayOf (play (H::snare, false, 1.0));
            knob (H::snare, "tone", 100.0f);
            const double tLong = decayOf (play (H::snare, false, 1.0));
            knob (H::snare, "tone", 50.0f);
            CHECK (tLong > tShort * 1.5, "snare: Tone lengthens the noise (" + std::to_string ((int) (tShort * 1000)) + " -> "
                                          + std::to_string ((int) (tLong * 1000)) + " ms)");
            auto highs = [&] (const std::vector<float>& x) { double e = 0; for (size_t i = 1; i < x.size(); ++i) e += (x[i] - x[i - 1]) * (x[i] - x[i - 1]); return e; };
            knob (H::snare, "snappy", 0.0f);
            const double dull = highs (play (H::snare, false, 0.3));
            knob (H::snare, "snappy", 100.0f);
            const double bright = highs (play (H::snare, false, 0.3));
            knob (H::snare, "snappy", 50.0f);
            CHECK (bright > 2.0 * dull, "snare: Snappy adds high noise");
        }

        // Toms: the body VCO (C19 / C33 / C102) at ~105 / 128 / 157 Hz, Tune moves it, Decay lengthens it
        {
            const double lt = pitchOf (play (H::lowTom, false, 0.5), 0.0, 0.1, 60, 250);
            const double mt = pitchOf (play (H::midTom, false, 0.5), 0.0, 0.1, 60, 250);
            const double ht = pitchOf (play (H::hiTom, false, 0.5), 0.0, 0.1, 60, 250);
            CHECK (lt > 95 && lt < 115 && mt > 117 && mt < 140 && ht > 143 && ht < 172,
                   "toms: " + std::to_string ((int) lt) + " / " + std::to_string ((int) mt) + " / " + std::to_string ((int) ht) + " Hz");
            knob (H::lowTom, "tune", 100.0f);
            const double up = pitchOf (play (H::lowTom, false, 0.5), 0.0, 0.1, 60, 300);
            knob (H::lowTom, "tune", 50.0f);
            CHECK (up > lt * 1.3, "toms: Tune raises the pitch (" + std::to_string ((int) up) + " Hz)");
            knob (H::lowTom, "decay", 100.0f);
            const double dl = decayOf (play (H::lowTom, false, 2.0));
            knob (H::lowTom, "decay", 0.0f);
            const double ds0 = decayOf (play (H::lowTom, false, 2.0));
            knob (H::lowTom, "decay", 50.0f);
            CHECK (dl > 3.0 * ds0, "toms: Decay " + std::to_string ((int) (ds0 * 1000)) + " .. " + std::to_string ((int) (dl * 1000)) + " ms");
        }

        // Rim shot: the three band-passes (~219, 495, 1053 Hz), the 495 strongest after the high-pass; short
        {
            const auto r = play (H::rim, false, 0.3);
            const double f = pitchOf (r, 0.0, 0.012, 150, 1500);
            CHECK (f > 450 && f < 550 && decayOf (r) < 0.02, "rim shot: " + std::to_string ((int) f) + " Hz, "
                                                             + std::to_string ((int) (decayOf (r) * 1000)) + " ms");
        }

        // Clap: band-passed noise around 1 kHz, three quick claps ~10 ms apart then the reverb tail (page 9)
        {
            const auto c = play (H::clap, false, 0.5);
            // each clap starts loud after a quiet moment: at 9.5, 19 and 28.5 ms
            auto energy = [&] (double a, double b) { double e = 0; for (int i = (int) (a * fs); i < (int) (b * fs); ++i) e += c[(size_t) i] * c[(size_t) i]; return e; };
            int bursts = 1;
            for (int k = 1; k <= 3; ++k)
                if (energy (k * 0.0095, k * 0.0095 + 0.0015) > 2.5 * energy (k * 0.0095 - 0.0015, k * 0.0095)) ++bursts;
            const double f = pitchOf (c, 0.0, 0.1, 300, 3000);
            CHECK (bursts == 4 && f > 800 && f < 1400, "clap: " + std::to_string (bursts) + " claps, " + std::to_string ((int) f) + " Hz");
        }

        // Hi-hats: the 6-bit samples; the closed hat is shorter, each decay knob works, and the
        // closed hat cuts the open one (they're one circuit)
        {
            const auto& hat = HybridDrums::rom (0);
            std::set<int> levels;
            bool inRange = true;
            for (auto x : hat) { levels.insert (x); inRange = inRange && x >= -32 && x <= 31; }
            CHECK (hat.size() == 32768 && inRange && levels.size() > 40, "hi-hat ROM: 32768 6-bit samples (" + std::to_string (levels.size()) + " levels)");
            const double oh = decayOf (play (H::openHat, false, 1.5)), ch = decayOf (play (H::closedHat, false, 1.5));
            CHECK (ch < 0.5 * oh, "hats: closed " + std::to_string ((int) (ch * 1000)) + " ms, open " + std::to_string ((int) (oh * 1000)) + " ms");
            knob (H::openHat, "decay", 0.0f);
            const double ohShort = decayOf (play (H::openHat, false, 1.5));
            knob (H::openHat, "decay", 50.0f);
            knob (H::closedHat, "decay", 100.0f);
            const double chLong = decayOf (play (H::closedHat, false, 1.5));
            knob (H::closedHat, "decay", 50.0f);
            CHECK (ohShort < 0.6 * oh && chLong > 1.5 * ch, "hats: the decay knobs work");

            ds.reset();
            const int n = (int) (0.6 * fs), cut = (int) (0.05 * fs);
            std::vector<float> l ((size_t) n), r ((size_t) n);
            ds.trigger (H::openHat, false);
            ds.render (l.data(), r.data(), cut);
            ds.trigger (H::closedHat, false);
            ds.render (l.data() + cut, r.data() + cut, n - cut);
            const auto alone = play (H::openHat, false, 0.6);
            CHECK (at (l, 0.3, 0.4) < 0.05f * at (alone, 0.3, 0.4), "hats: the closed hat cuts the open hat");
        }

        // Hats, crash and ride: Tune raises the pitch (zero crossings per second over the first 40 ms)
        {
            auto zcr = [&] (const std::vector<float>& x)
            {
                int z = 0;
                for (size_t i = 1; i < (size_t) (0.04 * fs); ++i) if ((x[i - 1] < 0) != (x[i] < 0)) ++z;
                return z / 0.04;
            };
            for (int v : { (int) H::openHat, (int) H::closedHat, (int) H::cymbal, (int) H::cowbell })
            {
                knob (v, "tune", 0.0f);
                const double lo = zcr (play (v, false, 0.1));
                knob (v, "tune", 50.0f);
                const double mid = zcr (play (v, false, 0.1));
                knob (v, "tune", 100.0f);
                const double hi = zcr (play (v, false, 0.1));
                knob (v, "tune", 50.0f);
                CHECK (lo < 0.85 * mid && mid < 0.85 * hi, ds.nameOf (v).toStdString() + ": Tune raises the pitch ("
                       + std::to_string ((int) lo) + " / " + std::to_string ((int) mid) + " / " + std::to_string ((int) hi) + " crossings/s)");
            }
        }

        // Crash and ride: Tune speeds up the sample clock, so the sound gets higher and shorter
        {
            for (int v : { (int) H::cymbal, (int) H::cowbell })
            {
                knob (v, "tune", 0.0f);
                const double slow = decayOf (play (v, false, 3.0));
                knob (v, "tune", 100.0f);
                const double fast = decayOf (play (v, false, 3.0));
                knob (v, "tune", 50.0f);
                CHECK (fast < 0.75 * slow, ds.nameOf (v).toStdString() + ": Tune shortens it (" + std::to_string ((int) (slow * 1000))
                                               + " -> " + std::to_string ((int) (fast * 1000)) + " ms)");
            }
        }

        // the same at any sample rate
        {
            DrumSynth d2;
            d2.attach (p.apvts);
            auto playAt = [&] (double rate, int v)
            {
                d2.prepare (rate);
                const int n = (int) (0.5 * rate);
                std::vector<float> l ((size_t) n), r ((size_t) n);
                d2.trigger (v, false);
                d2.render (l.data(), r.data(), n);
                return l;
            };
            bool same = true;
            std::string worst;
            for (int v : { (int) H::kick, (int) H::snare, (int) H::closedHat, (int) H::cymbal })
            {
                const float a = peakOf (playAt (44100.0, v)), b = peakOf (playAt (96000.0, v));
                if (std::abs (a / b - 1.0f) > 0.15f) { same = false; worst += d2.nameOf (v).toStdString() + " "; }
            }
            CHECK (same, "the Hybrid voices peak the same at 44.1 and 96 kHz " + worst);
        }

        // stems: each voice on its own, adding up to the mix
        {
            ds.reset();
            const int n = (int) (0.5 * fs);
            std::vector<float> l ((size_t) n), r ((size_t) n);
            std::vector<std::vector<float>> per ((size_t) H::numVoices, std::vector<float> ((size_t) n));
            float* outs[H::numVoices];
            for (int v = 0; v < H::numVoices; ++v) outs[v] = per[(size_t) v].data();
            ds.trigger (H::kick, false);
            ds.trigger (H::closedHat, false);
            ds.render (l.data(), r.data(), n, outs);
            float err = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                float sum = 0.0f;
                for (auto& x : per) sum += x[(size_t) i];
                err = std::max (err, std::abs (sum - l[(size_t) i]));
            }
            CHECK (peakOf (per[H::kick]) > 0.4f && peakOf (per[H::closedHat]) > 0.3f && peakOf (per[H::snare]) == 0.0f && err < 1.0e-5f,
                   "Hybrid stems: each voice on its own, adding up to the mix");
        }

        // switching machines lets the last hit ring on
        {
            setP ("drum_hybrid", 0.0f);
            ds.reset();
            const int n = (int) (0.3 * fs);
            std::vector<float> l ((size_t) n), r ((size_t) n);
            ds.trigger (H::kick, false);
            ds.render (l.data(), r.data(), 480);
            setP ("drum_hybrid", 1.0f);
            ds.render (l.data() + 480, r.data() + 480, n - 480);
            CHECK (at (l, 0.05, 0.1) > 0.05f && ds.nameOf (H::cowbell) == "Ride", "switching machines lets the last hit ring on");
        }

        // CPU: every voice retriggered every 125 ms for 10 s
        {
            const int n = (int) (10.0 * fs), block = 512;
            std::vector<float> l ((size_t) block), r ((size_t) block);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            for (int i = 0, k = 0; i < n; i += block, ++k)
            {
                if (k % 12 == 0) for (int v = 0; v < H::numVoices; ++v) ds.trigger (v, v % 2 == 0);
                ds.render (l.data(), r.data(), block);
            }
            const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
            CHECK (ms < 800.0, "Hybrid CPU: 10 s of all 11 voices in " + std::to_string ((int) ms) + " ms");
        }
        setP ("drum_hybrid", 0.0f);
    }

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

    std::cout << (failures == 0 ? "\nALL PASSED\n" : "\nFAILURES: " + std::to_string (failures) + "\n");
    return failures == 0 ? 0 : 1;
}
