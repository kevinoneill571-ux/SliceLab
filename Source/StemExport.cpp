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
    if (stem == SliceLabProcessor::stemDrums || stem == SliceLabProcessor::stemHybridDrums) return ! s.drumsPerVoice;
    if (stem >= SliceLabProcessor::stemDrumVoice0) return s.drumsPerVoice;
    return true;
}

namespace
{
    /** Stems the lanes of a pattern play (only `row`'s lanes when given). */
    void addPatternStems (const SliceLabProcessor& p, const seq::Pattern& pat, const seq::SongRow* row,
                          bool drumsPerVoice, std::vector<int>& out)
    {
    bool anySolo = false;
    for (const auto& l : pat.lanes) anySolo = anySolo || (l.isSound() && l.solo);
    for (const auto& l : pat.lanes)
    {
        if (! l.isSound() || l.mute || (anySolo && ! l.solo)) continue;
        if (row != nullptr && ! row->owns (l)) continue;
        const int len = juce::jlimit (1, seq::kMaxSteps, l.lengthIn (pat.length));
        bool hasSteps = false;
        for (int i = 0; i < len; ++i) hasSteps = hasSteps || l.steps[(size_t) i].on;
        if (! hasSteps) continue;
        if (l.kind == seq::LaneKind::drum)
        {
            const bool hybrid = (row != nullptr ? row->machine : seq::drumMachineOf (pat)) == 1;
            out.push_back (drumsPerVoice ? (hybrid ? SliceLabProcessor::stemHybridVoice0 : SliceLabProcessor::stemDrumVoice0)
                                               + juce::jlimit (0, DrumSynth::numVoices - 1, l.index)
                                         : (int) (hybrid ? SliceLabProcessor::stemHybridDrums : SliceLabProcessor::stemDrums));
        }
        else if (l.kind == seq::LaneKind::chop)
            out.push_back (SliceLabProcessor::stemSampler);
        else if (l.kind == seq::LaneKind::bass)
            out.push_back (SliceLabProcessor::stemBass);
        else if (const int t = p.trackIndexForUid (l.trackUid); t >= 0 && t < SliceLabProcessor::kMaxTracks)
            out.push_back (SliceLabProcessor::stemTrack0 + t);
    }
    }
}

std::vector<int> patternStems (const SliceLabProcessor& p, int pattern, bool drumsPerVoice)
{
    std::vector<int> out;
    addPatternStems (p, p.getSequencer().patterns[(size_t) p.getSequencer().patternIndex (pattern)], nullptr, drumsPerVoice, out);
    sortStems (out);
    return out;
}

std::vector<int> songStems (const SliceLabProcessor& p, bool drumsPerVoice)
{
    std::vector<int> out;
    const auto& sq = p.getSequencer();
    bool anySolo = false;
    for (const auto& r : sq.song.rows) anySolo = anySolo || r.solo;
    for (const auto& r : sq.song.rows)
    {
        if (r.mute || (anySolo && ! r.solo)) continue;
        for (const auto& b : r.blocks)
            addPatternStems (p, sq.patterns[(size_t) sq.patternIndex (b.pattern)], &r, drumsPerVoice, out);
    }
    sortStems (out);
    return out;
}

std::vector<int> rowStems (const SliceLabProcessor& p, int row, bool drumsPerVoice)
{
    std::vector<int> out;
    const auto& rows = p.getSequencer().song.rows;
    if (row < 0 || row >= (int) rows.size()) return out;
    const auto& r = rows[(size_t) row];
    switch (r.kind)
    {
        case seq::RowKind::drums:
        {
            const bool hybrid = r.machine == 1;
            if (! drumsPerVoice) out.push_back (hybrid ? SliceLabProcessor::stemHybridDrums : SliceLabProcessor::stemDrums);
            else for (int v = 0; v < DrumSynth::numVoices; ++v)
                out.push_back ((hybrid ? SliceLabProcessor::stemHybridVoice0 : SliceLabProcessor::stemDrumVoice0) + v);
            break;
        }
        case seq::RowKind::chops: out.push_back (SliceLabProcessor::stemSampler); break;
        case seq::RowKind::bass:  out.push_back (SliceLabProcessor::stemBass); break;
        case seq::RowKind::track:
            if (const int t = p.trackIndexForUid (r.trackUid); t >= 0 && t < SliceLabProcessor::kMaxTracks)
                out.push_back (SliceLabProcessor::stemTrack0 + t);
            break;
    }
    return out;
}

std::vector<int> liveStems (const SliceLabProcessor& p, bool drumsPerVoice, bool everyMachine)
{
    std::vector<int> out;
    // the machine selected on the Drums page, and any machine with blocks on the Grid
    // (a recording takes both, in case the machine changes while it runs: silent files are dropped)
    bool machines[2] { everyMachine, everyMachine };
    machines[p.isDrumHybrid() ? 1 : 0] = true;
    for (const auto& r : p.getSequencer().song.rows)
        if (r.kind == seq::RowKind::drums && ! r.blocks.empty()) machines[juce::jlimit (0, 1, r.machine)] = true;
    for (int m = 0; m < 2; ++m)
    {
        if (! machines[m]) continue;
        if (drumsPerVoice)
            for (int v = 0; v < DrumSynth::numVoices; ++v)
                out.push_back ((m == 1 ? SliceLabProcessor::stemHybridVoice0 : SliceLabProcessor::stemDrumVoice0) + v);
        else
            out.push_back (m == 1 ? SliceLabProcessor::stemHybridDrums : SliceLabProcessor::stemDrums);
    }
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
namespace
{
    /** The Grid page's song, written straight to the files as it renders (a song can be long).
        Each stem's file starts at bar 1 and every file is the same length: the song plus the
        tails that ring past its end. */
    Result renderSong (SliceLabProcessor& p, const Settings& s, const std::array<juce::String, mixIndex + 1>& names,
                       std::atomic<float>* progress, std::atomic<bool>* cancel)
    {
        Result r;
        const double sr = juce::jlimit (8000.0, 384000.0, s.sampleRate);
        const double bpm = juce::jlimit (20.0, 999.0, s.bpm);
        const int block = 512;
        const int songBars = p.getSequencer().song.lengthBars();
        if (songBars <= 0)
        {
            r.error = "Nothing to export: the song on the Grid page is empty.";
            return r;
        }
        const int firstBar = juce::jlimit (0, seq::kMaxSongBars - 1, s.songStartBar);
        const int bars = s.songBars > 0 ? juce::jlimit (1, seq::kMaxSongBars - firstBar, s.songBars) : juce::jmax (1, songBars - firstBar);
        const double firstBeat = firstBar * seq::kBeatsPerBar;
        const bool ringOut = s.songEnds == Settings::endsRingOut, wrap = s.songEnds == Settings::endsLoopReady;

        std::vector<int> wanted;
        for (int k = 0; k <= mixIndex; ++k)
            if (usesStem (s, k)) wanted.push_back (k);
        sortStems (wanted);

        r.folder = newFolder (s.folder, (firstBar > 0 ? "Grid bars " + juce::String (firstBar + 1) + "-" + juce::String (firstBar + bars)
                                                      : "Grid - " + juce::String (bars) + (bars == 1 ? " bar" : " bars"))
                                            + " - " + bpmText (bpm), r.error);
        if (r.error.isNotEmpty()) return r;

        RenderHead head;
        head.bpm = bpm;
        p.setPlayHead (&head);
        juce::MidiBuffer none;

        const int64_t len = (int64_t) std::llround (bars * seq::kBeatsPerBar * 60.0 / bpm * sr);
        const int64_t total = ringOut ? len + (int64_t) (sr * 10.0) : len;

        // Loop-ready: play the bars once without writing, so what rings past the end is
        // already sounding when the written pass starts at the top. The files then loop seamlessly.
        if (wrap)
        {
            juce::AudioBuffer<float> pre (2, block);
            for (int64_t q = 0; q < len; q += block)
            {
                if (cancel != nullptr && cancel->load()) { p.setPlayHead (nullptr); r.folder.deleteRecursively(); r.error = "Cancelled."; return r; }
                const int n = (int) juce::jmin ((int64_t) block, len - q);
                head.playing = true;
                head.ppq = firstBeat + (double) q * bpm / 60.0 / sr;
                pre.setSize (2, n, false, false, true);
                pre.clear();
                p.processBlock (pre, none);
                if (progress != nullptr) progress->store (0.45f * (float) q / (float) len);
            }
        }
        std::array<std::unique_ptr<juce::AudioFormatWriter>, mixIndex + 1> writers;
        std::array<float, mixIndex + 1> peaks {};
        juce::AudioBuffer<float> out (2, block), zeros (2, block);
        zeros.clear();
        int64_t pos = 0, lastSound = len;

        auto fail = [&] (const juce::String& why)
        {
            p.setPlayHead (nullptr);
            for (auto& w : writers) w.reset();
            r.folder.deleteRecursively();
            r.files.clear();
            r.error = why;
            return r;
        };

        while (pos < total)
        {
            if (cancel != nullptr && cancel->load()) return fail ("Cancelled.");
            const int n = (int) (pos < len ? juce::jmin ((int64_t) block, len - pos) : juce::jmin ((int64_t) block, total - pos));
            head.playing = pos < len;
            head.ppq = firstBeat + (double) pos * bpm / 60.0 / sr;
            out.setSize (2, n, false, false, true);
            out.clear();
            p.processBlock (out, none);

            const auto& st = p.getStemBlock();
            bool sounding = false;
            for (const int k : wanted)
            {
                const float* ch[2] { k == mixIndex ? out.getReadPointer (0) : st.getReadPointer (2 * k),
                                     k == mixIndex ? out.getReadPointer (1) : st.getReadPointer (2 * k + 1) };
                float pk = 0.0f;
                for (auto* c : ch)
                {
                    const auto range = juce::FloatVectorOperations::findMinAndMax (c, n);
                    pk = juce::jmax (pk, std::abs (range.getStart()), std::abs (range.getEnd()));
                }
                peaks[(size_t) k] = juce::jmax (peaks[(size_t) k], pk);
                if (pk > 0.0f && writers[(size_t) k] == nullptr)
                {
                    // first sound: open its file and catch it up with silence from bar 1
                    const auto tmp = r.folder.getChildFile ("stem" + juce::String (k) + ".part.wav");
                    writers[(size_t) k] = createWavWriter (tmp, sr, s.bitDepth, r.error);
                    if (writers[(size_t) k] == nullptr) return fail (r.error);
                    for (int64_t done = 0; done < pos; done += block)
                        writers[(size_t) k]->writeFromAudioSampleBuffer (zeros, 0, (int) juce::jmin ((int64_t) block, pos - done));
                }
                if (auto* w = writers[(size_t) k].get())
                    if (! w->writeFromFloatArrays (ch, 2, n)) return fail ("Couldn't write the stems (is the disk full?).");
                if (pk > tailFloor && (k != mixIndex || wanted.size() == 1)) sounding = true;   // the mix counts when it is all there is
            }
            pos += n;
            if (pos > len)
            {
                if (sounding) lastSound = pos;
                else if (pos - lastSound > (int64_t) (sr * 0.25)) break;
            }
            if (progress != nullptr)
                progress->store ((wrap ? 0.45f : 0.0f) + (wrap ? 0.5f : 0.95f) * (float) juce::jmin (1.0, (double) pos / ((double) len + (ringOut ? sr : 0.0))));
        }
        p.setPlayHead (nullptr);

        int order = 0;
        for (const int k : wanted)
        {
            if (writers[(size_t) k] == nullptr) continue;
            writers[(size_t) k].reset();   // closes the file
            const auto tmp = r.folder.getChildFile ("stem" + juce::String (k) + ".part.wav");
            if (peaks[(size_t) k] < silent) { tmp.deleteFile(); continue; }
            if (s.bitDepth == 24 && peaks[(size_t) k] > 1.0f) r.clipped = true;
            const auto file = r.folder.getChildFile (fileNameFor (k == mixIndex ? 0 : ++order, names[(size_t) k]));
            if (! tmp.moveFileTo (file)) return fail ("Couldn't name " + file.getFileName() + ".");
            r.files.add (file);
        }
        if (r.files.isEmpty())
        {
            r.folder.deleteRecursively();
            r.error = "Nothing to export: the song made no sound.";
        }
        if (progress != nullptr) progress->store (1.0f);
        return r;
    }
}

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
    p.getSequencerUnlocked().current = p.getSequencer().patternIndex (s.pattern);
    p.editSequencer ([song = s.song, rows = s.songRows] (seq::Sequencer& q)
    {
        q.songMode = song;
        q.song.loop = false;
        if (! song || rows.empty()) return;
        // the chosen Grid rows play, even if muted on the Grid; the others stay quiet
        for (int i = 0; i < (int) q.song.rows.size(); ++i)
        {
            auto& row = q.song.rows[(size_t) i];
            row.solo = false;
            row.mute = std::find (rows.begin(), rows.end(), i) == rows.end();
        }
    });
    if (s.song) return renderSong (p, s, names, progress, cancel);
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
            if (pk > tailFloor && (k != mixIndex || wanted.size() == 1)) sounding = true;   // the mix counts when it is all there is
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
    auto list = liveStems (proc, s.drumsPerVoice, true);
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
