#include "StemExport.h"

namespace stems
{
namespace
{
    constexpr float silent = 1.0e-6f;      // -120 dB: below this a stem counts as empty
    constexpr float tailFloor = 1.0e-5f;   // -100 dB: where a tail is over

    struct RenderHead : juce::AudioPlayHead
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

    int stemOrder (int stem)
    {
        // drums first, then the sampler, tracks and bass; the mix last
        if (stem == mixIndex) return 1000;
        if (stem == SliceLabProcessor::stemDrums || stem >= SliceLabProcessor::stemDrumVoice0) return stem - 100;
        return stem;
    }

    void sortStems (std::vector<int>& v)
    {
        std::sort (v.begin(), v.end(), [] (int a, int b) { return stemOrder (a) < stemOrder (b); });
        v.erase (std::unique (v.begin(), v.end()), v.end());
    }

    juce::File newFolder (const juce::File& parent, const juce::String& name, juce::String& error)
    {
        if (! parent.isDirectory() && ! parent.createDirectory())
        {
            error = "Couldn't create the folder " + parent.getFullPathName() + ".";
            return {};
        }
        auto f = parent.getNonexistentChildFile (juce::File::createLegalFileName (name), {}, false);
        if (! f.createDirectory())
        {
            error = "Couldn't create the folder " + f.getFullPathName() + ".";
            return {};
        }
        return f;
    }

    juce::String bpmText (double bpm)
    {
        return juce::String (bpm, std::abs (bpm - std::round (bpm)) < 0.005 ? 0 : 2) + " BPM";
    }
}

bool usesStem (const Settings& s, int stem)
{
    if (stem == mixIndex) return s.mix;
    if (stem < 0 || stem >= SliceLabProcessor::numStems || s.skip[(size_t) stem]) return false;
    if (stem == SliceLabProcessor::stemDrums) return ! s.drumsPerVoice;
    if (stem >= SliceLabProcessor::stemDrumVoice0) return s.drumsPerVoice;
    return true;
}

std::vector<int> patternStems (const SliceLabProcessor& p, int pattern, bool drumsPerVoice)
{
    std::vector<int> out;
    const auto& pat = p.getSequencer().patterns[(size_t) juce::jlimit (0, seq::kNumPatterns - 1, pattern)];
    bool anySolo = false;
    for (const auto& l : pat.lanes) anySolo = anySolo || (l.isSound() && l.solo);
    for (const auto& l : pat.lanes)
    {
        if (! l.isSound() || l.mute || (anySolo && ! l.solo)) continue;
        const int len = juce::jlimit (1, seq::kMaxSteps, l.lengthIn (pat.length));
        bool hasSteps = false;
        for (int i = 0; i < len; ++i) hasSteps = hasSteps || l.steps[(size_t) i].on;
        if (! hasSteps) continue;
        if (l.kind == seq::LaneKind::drum)
            out.push_back (drumsPerVoice ? SliceLabProcessor::stemDrumVoice0 + juce::jlimit (0, DrumSynth::numVoices - 1, l.index)
                                         : (int) SliceLabProcessor::stemDrums);
        else if (l.kind == seq::LaneKind::chop)
            out.push_back (SliceLabProcessor::stemSampler);
        else if (const int t = p.trackIndexForUid (l.trackUid); t >= 0 && t < SliceLabProcessor::kMaxTracks)
            out.push_back (SliceLabProcessor::stemTrack0 + t);
    }
    sortStems (out);
    return out;
}

std::vector<int> liveStems (const SliceLabProcessor& p, bool drumsPerVoice)
{
    std::vector<int> out;
    if (drumsPerVoice)
        for (int v = 0; v < DrumSynth::numVoices; ++v) out.push_back (SliceLabProcessor::stemDrumVoice0 + v);
    else
        out.push_back (SliceLabProcessor::stemDrums);
    out.push_back (SliceLabProcessor::stemSampler);
    for (int t = 0; t < juce::jmin (p.getNumTracks(), (int) SliceLabProcessor::kMaxTracks); ++t)
        out.push_back (SliceLabProcessor::stemTrack0 + t);
    out.push_back (SliceLabProcessor::stemBass);
    sortStems (out);
    return out;
}

juce::String fileNameFor (int order, const juce::String& stemName)
{
    return juce::File::createLegalFileName (juce::String (order).paddedLeft ('0', 2) + " " + stemName) + ".wav";
}

std::unique_ptr<juce::AudioFormatWriter> createWavWriter (const juce::File& file, double sampleRate, int bitDepth, juce::String& error)
{
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream().release());
    if (stream == nullptr)
    {
        error = "Couldn't write " + file.getFullPathName() + ".";
        return {};
    }
    using Opts = juce::AudioFormatWriterOptions;
    const auto opts = Opts{}.withSampleRate (sampleRate)
                            .withNumChannels (2)
                            .withBitsPerSample (bitDepth == 24 ? 24 : 32)
                            .withSampleFormat (bitDepth == 24 ? Opts::SampleFormat::integral : Opts::SampleFormat::floatingPoint);
    juce::WavAudioFormat wav;
    auto w = wav.createWriterFor (stream, opts);
    if (w == nullptr) error = "Couldn't make a WAV file at " + juce::String (sampleRate) + " Hz.";
    return w;
}

//==============================================================================
Result renderPattern (SliceLabProcessor& p, const Settings& s, const std::array<juce::String, mixIndex + 1>& names,
                      std::atomic<float>* progress, std::atomic<bool>* cancel)
{
    Result r;
    const double sr = juce::jlimit (8000.0, 384000.0, s.sampleRate);
    const double bpm = juce::jlimit (20.0, 999.0, s.bpm);
    const int block = 512;

    p.setPlayConfigDetails (0, 2, sr, block);
    auto layout = p.getBusesLayout();
    for (auto& in : layout.inputBuses) in = juce::AudioChannelSet::disabled();
    p.setBusesLayout (layout);
    p.prepareToPlay (sr, block);
    p.setStemTap (true, block);
    p.getSequencerUnlocked().current = juce::jlimit (0, seq::kNumPatterns - 1, s.pattern);
    RenderHead head;
    head.bpm = bpm;
    p.setPlayHead (&head);

    std::vector<int> wanted;
    for (int k = 0; k <= mixIndex; ++k)
        if (usesStem (s, k)) wanted.push_back (k);
    sortStems (wanted);   // files are numbered in list order

    const int bars = juce::jlimit (1, 64, s.bars);
    const int64_t len = (int64_t) std::llround (bars * 4.0 * 60.0 / bpm * sr);   // exactly the bars
    const int64_t maxTail = (int64_t) (sr * 10.0);
    const int64_t total = len + maxTail;

    std::array<std::unique_ptr<juce::AudioBuffer<float>>, mixIndex + 1> bufs;
    std::array<float, mixIndex + 1> peaks {};
    juce::AudioBuffer<float> out (2, block);
    juce::MidiBuffer none;
    int64_t pos = 0, lastSound = len;

    while (pos < total)
    {
        if (cancel != nullptr && cancel->load())
        {
            p.setPlayHead (nullptr);
            r.error = "Cancelled.";
            return r;
        }
        const int n = (int) (pos < len ? juce::jmin ((int64_t) block, len - pos) : juce::jmin ((int64_t) block, total - pos));
        head.playing = pos < len;   // the pattern stops at the last bar; only tails ring on
        head.ppq = (double) pos * bpm / 60.0 / sr;
        out.setSize (2, n, false, false, true);
        out.clear();
        p.processBlock (out, none);

        const auto& st = p.getStemBlock();
        bool sounding = false;
        for (const int k : wanted)
        {
            const float* l = k == mixIndex ? out.getReadPointer (0) : st.getReadPointer (2 * k);
            const float* rr = k == mixIndex ? out.getReadPointer (1) : st.getReadPointer (2 * k + 1);
            const auto range = juce::FloatVectorOperations::findMinAndMax (l, n);
            const auto range2 = juce::FloatVectorOperations::findMinAndMax (rr, n);
            const float pk = juce::jmax (std::abs (range.getStart()), std::abs (range.getEnd()),
                                         std::abs (range2.getStart()), std::abs (range2.getEnd()));
            peaks[(size_t) k] = juce::jmax (peaks[(size_t) k], pk);
            if (pk > 0.0f && bufs[(size_t) k] == nullptr)
            {
                bufs[(size_t) k] = std::make_unique<juce::AudioBuffer<float>> (2, (int) total);
                bufs[(size_t) k]->clear();
            }
            if (auto* b = bufs[(size_t) k].get())
            {
                b->copyFrom (0, (int) pos, l, n);
                b->copyFrom (1, (int) pos, rr, n);
            }
            if (pk > tailFloor && k != mixIndex) sounding = true;
        }
        pos += n;
        if (pos > len)
        {
            if (sounding) lastSound = pos;
            else if (pos - lastSound > (int64_t) (sr * 0.25)) break;   // every tail has died away
        }
        if (progress != nullptr) progress->store (0.9f * (float) juce::jmin (1.0, (double) pos / ((double) len + sr)));
    }
    p.setPlayHead (nullptr);

    const int tail = (int) (lastSound - len);
    const int fileLen = (int) (s.loopReady ? len : len + tail);

    juce::String folderName = "Pattern " + juce::String (s.pattern + 1).paddedLeft ('0', 2) + " - " + juce::String (bars)
                              + (bars == 1 ? " bar - " : " bars - ") + bpmText (bpm);
    r.folder = newFolder (s.folder, folderName, r.error);
    if (r.error.isNotEmpty()) return r;

    int order = 0;
    for (const int k : wanted)
    {
        auto* b = bufs[(size_t) k].get();
        if (b == nullptr || peaks[(size_t) k] < silent) continue;
        if (s.loopReady)   // what rings past the end goes back over the start, as when it loops
            for (int c = 0; c < 2; ++c)
            {
                float* d = b->getWritePointer (c);
                for (int i = 0; i < tail; ++i) d[(int64_t) i % len] += d[len + i];
            }
        float filePeak = 0.0f;
        for (int c = 0; c < 2; ++c) filePeak = juce::jmax (filePeak, b->getMagnitude (c, 0, fileLen));
        if (s.bitDepth == 24 && filePeak > 1.0f) r.clipped = true;

        const auto file = r.folder.getChildFile (fileNameFor (k == mixIndex ? 0 : ++order, names[(size_t) k]));
        auto w = createWavWriter (file, sr, s.bitDepth, r.error);
        if (w == nullptr || ! w->writeFromAudioSampleBuffer (*b, 0, fileLen))
        {
            if (r.error.isEmpty()) r.error = "Couldn't write " + file.getFileName() + " (is the disk full?).";
            return r;
        }
        w.reset();
        r.files.add (file);
        bufs[(size_t) k].reset();
    }
    if (r.files.isEmpty())
    {
        r.folder.deleteRecursively();
        r.error = "Nothing to export: the pattern made no sound.";
    }
    if (progress != nullptr) progress->store (1.0f);
    return r;
}

//==============================================================================
RenderJob::RenderJob (SliceLabProcessor& source, const Settings& s, std::function<void (const Result&)> done)
    : juce::Thread ("SliceLab stem render"), settings (s), onDone (std::move (done))
{
    for (int k = 0; k <= mixIndex; ++k) names[(size_t) k] = source.getStemName (k);
    copy = source.createRenderCopy();
    startThread();
}

RenderJob::~RenderJob()
{
    alive->store (false);
    cancel = true;
    stopThread (30000);
}

void RenderJob::run()
{
    auto result = renderPattern (*copy, settings, names, &progress, &cancel);
    juce::MessageManager::callAsync ([a = alive, cb = onDone, result]
    {
        if (a->load() && cb) cb (result);
    });
}

//==============================================================================
LiveRecording::LiveRecording (SliceLabProcessor& p, const Settings& s)
    : proc (p), settings (s)
{
    if (proc.getStemCapture() != nullptr)
    {
        error = "Already recording.";
        return;
    }
    const double sr = proc.getHostSampleRate();
    folder = newFolder (s.folder, "Recording " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S"), error);
    if (error.isNotEmpty()) return;

    capture = std::make_unique<SliceLabProcessor::StemCapture>();
    auto list = liveStems (proc, s.drumsPerVoice);
    list.push_back (mixIndex);
    int order = 0;
    for (const int k : list)
    {
        if (! usesStem (s, k)) continue;
        this->order.push_back (k);
        files[(size_t) k] = folder.getChildFile (fileNameFor (k == mixIndex ? 0 : ++order, proc.getStemName (k)));
        auto w = createWavWriter (files[(size_t) k], sr, s.bitDepth, error);
        if (w == nullptr)
        {
            capture.reset();
            folder.deleteRecursively();
            return;
        }
        capture->writers[(size_t) k] = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (w.release(), diskThread, (int) (sr * 4));
    }
    diskThread.startThread();
    proc.setStemTap (true);
    proc.setStemCapture (capture.get());
}

LiveRecording::~LiveRecording()
{
    finish();
}

int LiveRecording::getState() const noexcept
{
    return capture != nullptr ? capture->state.load() : (int) SliceLabProcessor::StemCapture::finished;
}

double LiveRecording::getSeconds() const noexcept
{
    return capture != nullptr ? (double) capture->samples.load() / juce::jmax (1.0, proc.getHostSampleRate()) : 0.0;
}

bool LiveRecording::hadOverflow() const noexcept
{
    return capture != nullptr && capture->overflow.load();
}

Result LiveRecording::finish()
{
    Result r;
    if (done || capture == nullptr) return r;
    done = true;
    proc.setStemCapture (nullptr);
    proc.setStemTap (false);
    for (auto& w : capture->writers) w.reset();   // writes out what's still buffered
    diskThread.stopThread (10000);

    const bool recorded = capture->samples.load() > 0;
    for (int k = 0; k <= mixIndex; ++k)
    {
        const auto& f = files[(size_t) k];
        if (f == juce::File()) continue;
        if (! recorded || capture->peak[(size_t) k] < silent) f.deleteFile();
        else if (settings.bitDepth == 24 && capture->peak[(size_t) k] > 1.0f) r.clipped = true;
    }
    // number the stems that are left 01, 02 ... (silent ones are gone)
    int n = 0;
    for (const int k : order)
    {
        const auto& f = files[(size_t) k];
        if (k == mixIndex || ! f.existsAsFile()) continue;
        const auto renamed = f.getSiblingFile (fileNameFor (++n, proc.getStemName (k)));
        if (renamed != f) f.moveFileTo (renamed);
    }

    if (! recorded)
    {
        folder.deleteRecursively();
        r.error = "Nothing was recorded: Live didn't play while it was armed.";
        return r;
    }

    // name the folder after where it starts in Live
    auto named = folder.getSiblingFile (juce::File::createLegalFileName (
        "Recording from bar " + juce::String (capture->startBar.load()) + " - " + bpmText (proc.getHostBpm())));
    named = named.getParentDirectory().getNonexistentChildFile (named.getFileName(), {}, false);
    r.folder = folder.moveFileTo (named) ? named : folder;
    for (const auto& f : r.folder.findChildFiles (juce::File::findFiles, false, "*.wav"))
        r.files.add (f);
    r.files.sort();
    if (r.files.isEmpty())
    {
        r.folder.deleteRecursively();
        r.error = "Nothing was recorded: SliceLab made no sound while Live played.";
    }
    if (capture->overflow.load())
        r.error = "Some audio was lost: the disk couldn't keep up. Try again with fewer stems.";
    return r;
}
}
