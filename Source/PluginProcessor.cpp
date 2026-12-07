#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "SampleOps.h"
#include <cstring>
#include <cmath>

using namespace slicelab;

namespace
{
    constexpr int kMaxLoadSeconds = 20 * 60;

    /** 4-point Hermite interpolation on one channel, with edge clamping. */
    inline float readHermite (const float* d, int n, double pos)
    {
        const int i = (int) std::floor (pos);
        const float t = (float) (pos - i);
        auto at = [d, n] (int k) { return d[juce::jlimit (0, n - 1, k)]; };
        const float xm1 = at (i - 1), x0 = at (i), x1 = at (i + 1), x2 = at (i + 2);
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }

    bool encodeAudio (const SampleData& d, juce::MemoryBlock& out)
    {
        auto tryFormat = [&] (juce::AudioFormat& fmt, int bits)
        {
            out.reset();
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (out, false);
            auto writer = fmt.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                           .withSampleRate (d.sampleRate)
                                                           .withNumChannels (d.audio.getNumChannels())
                                                           .withBitsPerSample (bits));
            if (writer == nullptr) return false;
            const bool ok = writer->writeFromAudioSampleBuffer (d.audio, 0, d.numSamples());
            writer.reset(); // flushes into `out`
            return ok;
        };

        juce::FlacAudioFormat flac;
        if (tryFormat (flac, 24)) return true;
        juce::WavAudioFormat wav;
        return tryFormat (wav, 32);
    }
}

//==============================================================================
SliceLabProcessor::SliceLabProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    formatManager.registerBasicFormats();
    masterParam = apvts.getRawParameterValue ("master");
    for (auto& p : voicePlayheads) p.store (-1);
    for (auto& p : voiceSources) p.store (kEditorSource);
}

SliceLabProcessor::~SliceLabProcessor()
{
    ++renderGen;                              // tells a running render to drop its result
    renderPool.removeAllJobs (true, 60000);
}

juce::AudioProcessorValueTreeState::ParameterLayout SliceLabProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "master", 1 }, "Master",
        juce::NormalisableRange<float> (-48.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));
    return layout;
}

bool SliceLabProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void SliceLabProcessor::prepareToPlay (double sampleRate, int)
{
    hostRate = sampleRate;
    for (auto& v : voices) v.active = false;
}

//==============================================================================
void SliceLabProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    buffer.clear();

    if (killAllVoices.exchange (false))
        for (auto& v : voices) v.active = false;

    const juce::SpinLock::ScopedTryLockType lock (dataLock);
    if (! lock.isLocked())
        return; // the editor is swapping in an edit right now; skip this block

    if (chokeEditorVoices.exchange (false))
        for (auto& v : voices)
            if (v.active && v.source == kEditorSource) v.choking = true;   // tempo render swapped in

    handleUiEvents();

    int pos = 0;
    for (const auto meta : midi)
    {
        const int t = juce::jlimit (0, numSamples, meta.samplePosition);
        if (t > pos) { renderVoices (buffer, pos, t - pos); pos = t; }
        handleMidi (meta.getMessage());
    }
    if (pos < numSamples) renderVoices (buffer, pos, numSamples - pos);

    buffer.applyGain (juce::Decibels::decibelsToGain (masterParam->load()));

    for (size_t i = 0; i < voices.size(); ++i)
    {
        voicePlayheads[i].store (voices[i].active ? (int) (voices[i].pos / voices[i].posScale) : -1, std::memory_order_relaxed);
        voiceSources[i].store (voices[i].source, std::memory_order_relaxed);
    }
}

void SliceLabProcessor::handleMidi (const juce::MidiMessage& m)
{
    const int ch = m.getChannel();
    const int note = m.getNoteNumber();

    if (m.isNoteOn() && learningLowKey.load (std::memory_order_relaxed))
    {
        rootNote.store (note, std::memory_order_relaxed);
        learningLowKey.store (false, std::memory_order_relaxed);
        ++dataVersion;
        return;
    }

    const int rootNote = getRootNote();
    if (m.isNoteOn())
    {
        // Every track listening on this channel plays; channels no track uses play the sample editor.
        bool anyTrack = false;
        for (int t = 0; t < (int) tracks.size(); ++t)
            if (tracks[(size_t) t]->midiChannel == ch)
            {
                anyTrack = true;
                startVoice (t, note - rootNote, note, ch, m.getFloatVelocity());
            }
        if (! anyTrack)
            startVoice (kEditorSource, note - rootNote, note, ch, m.getFloatVelocity());
    }
    else if (m.isNoteOff())
    {
        for (auto& v : voices)
            if (v.active && v.channel == ch && v.note == note && ! v.oneShot) v.released = true;
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
    {
        for (auto& v : voices) if (v.active) v.choking = true;
    }
}

void SliceLabProcessor::uiNoteOn (int source, int index, float velocity)
{
    const juce::AbstractFifo::ScopedWrite w (uiFifo, 1);
    if (w.blockSize1 > 0) uiEvents[(size_t) w.startIndex1] = { source, index, velocity, true };
}

void SliceLabProcessor::uiNoteOff (int source, int index)
{
    const juce::AbstractFifo::ScopedWrite w (uiFifo, 1);
    if (w.blockSize1 > 0) uiEvents[(size_t) w.startIndex1] = { source, index, 0.0f, false };
}

void SliceLabProcessor::handleUiEvents()
{
    const int n = uiFifo.getNumReady();
    const juce::AbstractFifo::ScopedRead r (uiFifo, n);
    auto handle = [this] (const UiEvent& e)
    {
        if (e.on) startVoice (e.source, e.index, getRootNote() + e.index, 0, e.velocity);
        else releaseVoices (e.source, getRootNote() + e.index, 0);
    };
    for (int i = 0; i < r.blockSize1; ++i) handle (uiEvents[(size_t) (r.startIndex1 + i)]);
    for (int i = 0; i < r.blockSize2; ++i) handle (uiEvents[(size_t) (r.startIndex2 + i)]);
}

void SliceLabProcessor::releaseVoices (int source, int note, int channel)
{
    for (auto& v : voices)
        if (v.active && v.source == source && v.channel == channel && v.note == note && ! v.oneShot)
            v.released = true;
}

const juce::AudioBuffer<float>* SliceLabProcessor::sourceAudio (int source) const noexcept
{
    if (source == kEditorSource && rendered != nullptr) return rendered.get();
    const auto* d = sourceData (source);
    return d != nullptr ? &d->audio : nullptr;
}

const SampleData* SliceLabProcessor::sourceData (int source) const noexcept
{
    if (source == kEditorSource) return &data;
    if (source >= 0 && source < (int) tracks.size()) return &tracks[(size_t) source]->sample;
    return nullptr;
}

void SliceLabProcessor::startVoice (int source, int idx, int note, int channel, float velocity)
{
    const SampleData* src = sourceData (source);
    if (src == nullptr || ! src->hasAudio() || idx < 0 || idx >= kMaxSlices) return;

    const Slice* sp = nullptr;
    if (source == kEditorSource)
    {
        if (idx >= (int) data.slices.size()) return;
        sp = &data.slices[(size_t) idx];
    }
    else
    {
        const auto& t = *tracks[(size_t) source];
        if (! t.padHasChop (idx)) return;
        sp = &t.pads[(size_t) idx];
    }
    const Slice& s = *sp;
    if (s.length() <= 0) return;

    // Mute groups: a new hit cuts off every other voice in the same group (e.g. open/closed hat).
    if (s.muteGroup > 0)
        for (auto& v : voices)
            if (v.active && v.source == source && v.muteGroup == s.muteGroup) v.choking = true;

    Voice* target = nullptr;
    for (auto& v : voices) if (! v.active) { target = &v; break; }
    if (target == nullptr) // steal the oldest
    {
        target = &voices[0];
        for (auto& v : voices) if (v.age < target->age) target = &v;
    }

    Voice& v = *target;
    v = Voice{};
    v.active = true;
    v.source = source;
    v.channel = channel;
    v.note = note;
    v.slice = idx;
    // the editor's sample may be playing a tempo-changed render: map the slice onto it
    const double scale = (source == kEditorSource && rendered != nullptr) ? renderedRatio : 1.0;
    const int playLen = sourceAudio (source)->getNumSamples();
    v.posScale = scale;
    v.start = juce::jlimit (0, playLen, (int) std::lround (s.start * scale));
    v.end = juce::jlimit (v.start, playLen, (int) std::lround (s.end * scale));
    if (v.end <= v.start) { v.active = false; return; }
    v.reverse = s.reverse;
    v.oneShot = s.mode == TriggerMode::oneShot;
    v.muteGroup = s.muteGroup;
    v.inc = std::pow (2.0, (s.tuneSemis + s.fineCents / 100.0) / 12.0) * src->sampleRate / hostRate;
    v.pos = v.reverse ? (double) (v.end - 1) : (double) v.start;

    const float g = juce::Decibels::decibelsToGain (s.gainDb) * velocity;
    const float angle = (s.pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
    v.gainL = g * std::cos (angle) * juce::MathConstants<float>::sqrt2;
    v.gainR = g * std::sin (angle) * juce::MathConstants<float>::sqrt2;

    const double msToSamples = hostRate * 0.001;
    v.env = s.attackMs > 0.0f ? 0.0f : 1.0f;
    v.attackStep = s.attackMs > 0.0f ? (float) (1.0 / (s.attackMs * msToSamples)) : 1.0f;
    v.releaseStep = (float) (1.0 / (juce::jmax (1.0f, s.decayMs) * msToSamples));
    v.tailSamples = (float) ((v.oneShot ? s.decayMs : 2.0f) * msToSamples);
    v.age = ++voiceCounter;

    triggerCounts[(size_t) ((source + 1) * kMaxSlices + idx)].fetch_add (1, std::memory_order_relaxed);
}

void SliceLabProcessor::renderVoices (juce::AudioBuffer<float>& out, int startSample, int numSamples)
{
    float* outL = out.getWritePointer (0, startSample);
    float* outR = out.getNumChannels() > 1 ? out.getWritePointer (1, startSample) : nullptr;
    const float chokeStep = (float) (1.0 / (0.005 * hostRate));

    for (auto& v : voices)
    {
        if (! v.active) continue;

        const auto* src = sourceAudio (v.source);
        const int srcLen = src != nullptr ? src->getNumSamples() : 0;
        const int srcCh = src != nullptr ? src->getNumChannels() : 0;
        if (srcLen == 0 || srcCh == 0) { v.active = false; continue; }
        const float* srcL = src->getReadPointer (0);
        const float* srcR = src->getReadPointer (juce::jmin (1, srcCh - 1));

        const int lo = juce::jlimit (0, srcLen, v.start);
        const int hi = juce::jlimit (0, srcLen, v.end);

        for (int i = 0; i < numSamples; ++i)
        {
            if (v.pos < lo || v.pos >= hi) { v.active = false; break; }

            // envelope
            if (! v.released) v.env = juce::jmin (1.0f, v.env + v.attackStep);
            else
            {
                v.env -= v.releaseStep;
                if (v.env <= 0.0f) { v.active = false; break; }
            }

            float tail = 1.0f;
            if (v.tailSamples > 0.0f)
            {
                const double remaining = v.reverse ? (v.pos - lo) : (hi - v.pos);
                tail = (float) juce::jmin (1.0, remaining / v.inc / v.tailSamples);
            }

            if (v.choking)
            {
                v.choke -= chokeStep;
                if (v.choke <= 0.0f) { v.active = false; break; }
            }

            const float g = v.env * tail * v.choke;
            const float l = readHermite (srcL, srcLen, v.pos);
            const float r = srcCh > 1 ? readHermite (srcR, srcLen, v.pos) : l;

            if (outR != nullptr)
            {
                outL[i] += l * v.gainL * g;
                outR[i] += r * v.gainR * g;
            }
            else
            {
                outL[i] += 0.5f * (l * v.gainL + r * v.gainR) * g;
            }

            v.pos += v.reverse ? -v.inc : v.inc;
        }
    }
}

//==============================================================================
void SliceLabProcessor::publish (SampleData&& newData, bool killVoices)
{
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        std::swap (data, newData);
        if (killVoices) killAllVoices = true;
    }

    // newData now holds the old sample: only re-render the tempo/pitch version if the audio changed
    bool audioChanged = newData.audio.getNumSamples() != data.audio.getNumSamples()
                        || newData.audio.getNumChannels() != data.audio.getNumChannels()
                        || newData.sampleRate != data.sampleRate;
    for (int ch = 0; ! audioChanged && ch < data.audio.getNumChannels(); ++ch)
        audioChanged = std::memcmp (newData.audio.getReadPointer (ch), data.audio.getReadPointer (ch),
                                    sizeof (float) * (size_t) data.audio.getNumSamples()) != 0;
    if (audioChanged || isRenderPending()) requestRender (true);

    selectedSlice = juce::jlimit (0, juce::jmax (0, (int) data.slices.size() - 1), selectedSlice);
    ++audioRevision;
    ++dataVersion;
    // newData (the old state) is freed here, outside the lock
}

void SliceLabProcessor::pushUndoSnapshot()
{
    undoStack.push_back (data);
    if (undoStack.size() > kUndoLimit) undoStack.pop_front();
    redoStack.clear();
}

void SliceLabProcessor::setSlicesLive (const std::vector<Slice>& slices)
{
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        data.slices = slices;
    }
    selectedSlice = juce::jlimit (0, juce::jmax (0, (int) data.slices.size() - 1), selectedSlice);
    ++dataVersion;
}

void SliceLabProcessor::applyEdit (const std::function<void (SampleData&)>& edit, bool killVoices)
{
    SampleData copy = data;
    edit (copy);

    undoStack.push_back (data);
    if (undoStack.size() > kUndoLimit) undoStack.pop_front();
    redoStack.clear();

    publish (std::move (copy), killVoices);
}

void SliceLabProcessor::setSliceParams (int index, const std::function<void (Slice&)>& fn)
{
    if (index < 0 || index >= (int) data.slices.size()) return;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        fn (data.slices[(size_t) index]);
    }
    ++dataVersion;
}

void SliceLabProcessor::undo()
{
    if (undoStack.empty()) return;
    redoStack.push_back (data);
    SampleData prev = std::move (undoStack.back());
    undoStack.pop_back();
    publish (std::move (prev), true);
}

void SliceLabProcessor::redo()
{
    if (redoStack.empty()) return;
    undoStack.push_back (data);
    SampleData next = std::move (redoStack.back());
    redoStack.pop_back();
    publish (std::move (next), true);
}

void SliceLabProcessor::setSelectedSlice (int i)
{
    selectedSlice = juce::jlimit (0, juce::jmax (0, (int) data.slices.size() - 1), i);
    ++dataVersion;
}

void SliceLabProcessor::chop (const ChopSettings& settings)
{
    chopSettings = settings;
    if (! data.hasAudio()) return;

    applyEdit ([&settings] (SampleData& d)
    {
        auto b = computeChopBoundaries (d.audio, d.sampleRate, settings);
        if ((int) b.size() > kMaxSlices - 1) b.resize ((size_t) kMaxSlices - 1);
        d.slices = slicesFromBoundaries (b, d.numSamples(), d.slices);
    }, true);
    selectedSlice = 0;
}

bool SliceLabProcessor::loadFile (const juce::File& file, juce::String& error)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));
    if (reader == nullptr) { error = "Couldn't read " + file.getFileName(); return false; }

    if (reader->lengthInSamples > (juce::int64) (reader->sampleRate * kMaxLoadSeconds))
    { error = "File is longer than 20 minutes"; return false; }

    SampleData d;
    const int len = (int) reader->lengthInSamples;
    const int nCh = (int) juce::jmin (2u, reader->numChannels);
    d.audio.setSize (nCh, len);
    reader->read (&d.audio, 0, len, 0, true, nCh > 1);
    d.sampleRate = reader->sampleRate;
    d.name = file.getFileName();
    d.slices = slicesFromBoundaries ({}, len);

    if (data.hasAudio())
    {
        undoStack.push_back (data);
        if (undoStack.size() > kUndoLimit) undoStack.pop_front();
        redoStack.clear();
    }
    selectedSlice = 0;
    const auto name = d.name;
    {
        // key and tempo of the new sample; its pitch and tempo start where they are
        const auto saved = d.audio;   // analysed before publishing so render uses the new tune
        const double sr = d.sampleRate;
        const auto hints = parseNameHints (name);
        tune = {};
        tune.preserveKey = true;
        tune.originalBpm = hints.bpm > 0.0 ? hints.bpm : detectTempo (saved, sr);
        tune.originalKey = hints.key >= 0 ? hints.key : detectKey (saved, sr);
        tune.targetBpm = tune.originalBpm;
    }
    publish (std::move (d), true);
    return true;
}

//==============================================================================
// Tracks
//==============================================================================
//==============================================================================
bool SliceLabProcessor::isTuneActive() const noexcept
{
    const bool tempo = tune.originalBpm > 0.0 && tune.targetBpm > 0.0
                       && std::abs (tune.targetBpm / tune.originalBpm - 1.0) > 1.0e-6;
    return tempo || tune.semitones != 0;
}

double SliceLabProcessor::getMinTargetBpm() const
{
    if (tune.originalBpm <= 0.0) return 0.0;
    double lo = tune.originalBpm * kMinTempoRatio;
    // keep the slowed-down render under an hour so it can't eat all the memory
    if (data.hasAudio())
        lo = juce::jmax (lo, tune.originalBpm * (data.numSamples() / data.sampleRate) / 3600.0);
    return lo;
}

double SliceLabProcessor::getMaxTargetBpm() const
{
    return tune.originalBpm * kMaxTempoRatio;
}

void SliceLabProcessor::setOriginalBpm (double bpm)
{
    bpm = bpm <= 0.0 ? 0.0 : juce::jlimit (20.0, 400.0, bpm);
    // keep the same speed change (as a ratio) relative to the new original
    const double ratio = tune.originalBpm > 0.0 && tune.targetBpm > 0.0 ? tune.targetBpm / tune.originalBpm : 1.0;
    tune.originalBpm = bpm;
    tune.targetBpm = bpm > 0.0 ? juce::jlimit (getMinTargetBpm(), getMaxTargetBpm(), bpm * ratio) : 0.0;
    requestRender (false);
}

void SliceLabProcessor::setOriginalKey (KeyId key)
{
    tune.originalKey = key >= 0 && key < 24 ? key : -1;
    ++dataVersion;
}

void SliceLabProcessor::setTargetBpm (double bpm)
{
    if (tune.originalBpm <= 0.0) return;
    tune.targetBpm = juce::jlimit (getMinTargetBpm(), getMaxTargetBpm(), bpm);
    requestRender (false);
}

void SliceLabProcessor::setSemitones (int st)
{
    tune.semitones = juce::jlimit (-kMaxSemitones, kMaxSemitones, st);
    requestRender (false);
}

void SliceLabProcessor::setPreserveKey (bool on)
{
    if (tune.preserveKey == on) return;
    tune.preserveKey = on;
    requestRender (false);
}

void SliceLabProcessor::resetTune()
{
    tune.targetBpm = tune.originalBpm;
    tune.semitones = 0;
    requestRender (false);
}

double SliceLabProcessor::getPitchShiftSemis() const
{
    double st = tune.semitones;
    if (! tune.preserveKey && tune.originalBpm > 0.0 && tune.targetBpm > 0.0)
        st += 12.0 * std::log2 (tune.targetBpm / tune.originalBpm);
    return st;
}

KeyId SliceLabProcessor::getCurrentKey() const
{
    return transposeKey (tune.originalKey, (int) std::lround (getPitchShiftSemis()));
}

juce::AudioBuffer<float> SliceLabProcessor::renderTune (const juce::AudioBuffer<float>& source, double sr, const Tune& t)
{
    const int n = source.getNumSamples();
    const double lengthRatio = t.originalBpm > 0.0 && t.targetBpm > 0.0 ? t.originalBpm / t.targetBpm : 1.0;
    const double pitch = std::pow (2.0, t.semitones / 12.0);

    // Preserve key: stretch the time (WSOLA) then resample by the pitch factor only.
    // Off: like speeding up a record - the resample does the tempo change and moves the pitch with it.
    const double stretch = t.preserveKey ? lengthRatio * pitch : pitch;
    const double speed   = t.preserveKey ? pitch : pitch / lengthRatio;

    auto doStretch = [&] (juce::AudioBuffer<float> b)
    {
        // the stretcher handles 0.25x-4x per pass; bigger changes take more passes
        for (double remaining = stretch; std::abs (remaining - 1.0) > 1.0e-6;)
        {
            const double step = juce::jlimit (0.25, 4.0, remaining);
            b = ops::wsolaStretch (b, step, sr);
            remaining /= step;
        }
        return b;
    };
    auto doResample = [] (juce::AudioBuffer<float> b, double speedFactor)
    {
        for (double remaining = speedFactor; std::abs (remaining - 1.0) > 1.0e-6;)
        {
            const double step = juce::jlimit (0.05, 20.0, remaining);
            b = ops::resample (b, step);
            remaining /= step;
        }
        return b;
    };

    // Pitching up: stretching before resampling sounds best (the stretcher works on the sound at
    // its real speed), but it would make the in-between version very long. So stretch first while
    // it stays under ~5 minutes (or the result's length, if that's longer), and only resample part
    // of the way up front when it wouldn't.
    const double budget = juce::jmax ((double) n * juce::jmax (1.0, lengthRatio), 5.0 * 60.0 * sr);
    // (Pitching down always stretches first: the stretcher needs the sound at its real pitch,
    // as very low tones are too slow for its 40 ms grains.)
    const double preSpeed = speed >= 1.0 ? juce::jlimit (1.0, speed, (double) n * stretch / budget) : 1.0;
    juce::AudioBuffer<float> out = doResample (doStretch (doResample (source, preSpeed)), speed / preSpeed);
    out.setSize (out.getNumChannels(), juce::jmax (1, (int) std::lround (n * lengthRatio)), true, true);
    return out;
}

void SliceLabProcessor::requestRender (bool audioChanged)
{
    const int gen = ++renderGen;
    ++dataVersion;

    if (! isTuneActive() || ! data.hasAudio())
    {
        std::unique_ptr<juce::AudioBuffer<float>> old;
        {
            const juce::SpinLock::ScopedLockType lock (dataLock);
            if (rendered != nullptr) chokeEditorVoices = true;
            std::swap (rendered, old);
            renderedRatio = 1.0;
            renderDone = gen;
        }
        return;   // `old` is freed here, outside the lock
    }

    if (audioChanged)
    {
        // the old render no longer matches the slices: play the plain sample until the new one is ready
        std::unique_ptr<juce::AudioBuffer<float>> old;
        {
            const juce::SpinLock::ScopedLockType lock (dataLock);
            if (rendered != nullptr) chokeEditorVoices = true;
            std::swap (rendered, old);
            renderedRatio = 1.0;
        }
    }

    auto source = std::make_shared<juce::AudioBuffer<float>> (data.audio);
    const double sr = data.sampleRate;
    const Tune t = tune;
    renderPool.addJob ([this, source, sr, t, gen]
    {
        if (gen != renderGen.load()) return;   // superseded before it started
        auto out = std::make_unique<juce::AudioBuffer<float>> (renderTune (*source, sr, t));
        const double ratio = (double) out->getNumSamples() / juce::jmax (1, source->getNumSamples());
        {
            const juce::SpinLock::ScopedLockType lock (dataLock);
            if (gen != renderGen.load()) return;   // superseded while rendering (`out` freed outside)
            std::swap (rendered, out);
            renderedRatio = ratio;
            chokeEditorVoices = true;
            renderDone = gen;
        }
        ++dataVersion;
        // `out` (the previous render) is freed here, outside the lock
    });
}

bool SliceLabProcessor::waitForRender (int timeoutMs) const
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    while (isRenderPending())
    {
        if (juce::Time::getMillisecondCounter() > end) return false;
        juce::Thread::sleep (5);
    }
    return true;
}

void SliceLabProcessor::setRootNote (int note)
{
    rootNote.store (juce::jlimit (0, 127, note));
    ++dataVersion;
}

int SliceLabProcessor::nextFreeChannel() const
{
    for (int ch = 1; ch <= 16; ++ch)
    {
        bool used = false;
        for (const auto& t : tracks) used |= t->midiChannel == ch;
        if (! used) return ch;
    }
    return 1;
}

void SliceLabProcessor::addTrack (std::unique_ptr<Track> t)
{
    t->uid = nextTrackUid++;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        tracks.push_back (std::move (t));
    }
    currentTrack = (int) tracks.size() - 1;
    selectedTrackPad = 0;
    ++dataVersion;
}

int SliceLabProcessor::sliceToNewTrack (juce::String& error)
{
    if (! data.hasAudio()) { error = "Load and chop a sample first"; return -1; }
    if (data.slices.empty()) { error = "Chop the sample first"; return -1; }
    if ((int) tracks.size() >= kMaxTracks) { error = "You can have up to 16 tracks, one per MIDI channel"; return -1; }

    auto t = std::make_unique<Track>();
    t->sample = data;                                   // the track keeps its own copy of the audio
    if (isTuneActive())
    {
        // the track gets what you hear: the tempo / pitch is baked into its audio
        t->sample.audio = (! isRenderPending() && rendered != nullptr) ? *rendered
                                                                       : renderTune (data.audio, data.sampleRate, tune);
        const double ratio = (double) t->sample.audio.getNumSamples() / juce::jmax (1, data.numSamples());
        for (auto& sl : t->sample.slices)
        {
            sl.start = (int) std::lround (sl.start * ratio);
            sl.end = (int) std::lround (sl.end * ratio);
        }
        sanitiseSlices (t->sample.slices, t->sample.numSamples());
    }
    t->name = juce::File::createFileWithoutCheckingPath ("/" + data.name).getFileNameWithoutExtension();
    if (t->name.isEmpty()) t->name = "Track";
    t->midiChannel = nextFreeChannel();
    t->assignChopsInOrder();
    addTrack (std::move (t));
    return currentTrack;
}

void SliceLabProcessor::deleteTrack (int index)
{
    if (index < 0 || index >= (int) tracks.size()) return;
    std::unique_ptr<Track> removed;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        removed = std::move (tracks[(size_t) index]);
        tracks.erase (tracks.begin() + index);
        killAllVoices = true;   // track indices have shifted
    }
    currentTrack = juce::jlimit (0, juce::jmax (0, (int) tracks.size() - 1), currentTrack);
    ++dataVersion;
    // `removed` (and its audio) is freed here, outside the lock
}

void SliceLabProcessor::renameTrack (int index, const juce::String& name)
{
    if (index < 0 || index >= (int) tracks.size() || name.trim().isEmpty()) return;
    tracks[(size_t) index]->name = name.trim();   // the audio thread never reads names
    ++dataVersion;
}

void SliceLabProcessor::setTrackChannel (int index, int channel)
{
    if (index < 0 || index >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) index]->midiChannel = juce::jlimit (1, 16, channel);
    ++dataVersion;
}

void SliceLabProcessor::assignChopToPad (int track, int pad, int chop)
{
    if (track < 0 || track >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) track]->assignChop (pad, chop);
    ++dataVersion;
}

void SliceLabProcessor::resetTrackPads (int track)
{
    if (track < 0 || track >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) track]->assignChopsInOrder();
    ++dataVersion;
}

void SliceLabProcessor::setTrackPadParams (int track, int pad, const std::function<void (Slice&)>& fn)
{
    if (track < 0 || track >= (int) tracks.size() || pad < 0 || pad >= Track::numPads) return;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        fn (tracks[(size_t) track]->pads[(size_t) pad]);
    }
    ++dataVersion;
}

bool SliceLabProcessor::decodeAudio (const juce::MemoryBlock& block, SampleData& d)
{
    if (block.getSize() == 0) return false;
    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (
        std::make_unique<juce::MemoryInputStream> (block, false)));
    if (reader == nullptr) return false;
    const int len = (int) reader->lengthInSamples;
    const int nCh = (int) juce::jmin (2u, reader->numChannels);
    d.audio.setSize (nCh, len);
    reader->read (&d.audio, 0, len, 0, true, nCh > 1);
    d.sampleRate = reader->sampleRate;
    return true;
}

juce::ValueTree SliceLabProcessor::trackToTree (const Track& t) const
{
    juce::ValueTree tree ("TRACK");
    tree.setProperty ("name", t.name, nullptr);
    tree.setProperty ("channel", t.midiChannel, nullptr);
    tree.setProperty ("sampleName", t.sample.name, nullptr);
    tree.setProperty ("sampleRate", t.sample.sampleRate, nullptr);

    juce::MemoryBlock audioBlock;
    if (encodeAudio (t.sample, audioBlock))
        tree.setProperty ("audio", juce::var (audioBlock), nullptr);

    juce::ValueTree chops ("CHOPS");
    for (const auto& c : t.sample.slices) chops.appendChild (sliceToTree (c), nullptr);
    tree.appendChild (chops, nullptr);

    juce::ValueTree pads ("PADS");
    for (int i = 0; i < (int) t.pads.size(); ++i)
    {
        if (t.padChop[(size_t) i] < 0) continue;
        auto pt = sliceToTree (t.pads[(size_t) i]);
        pt.setProperty ("pad", i, nullptr);
        pt.setProperty ("chop", t.padChop[(size_t) i], nullptr);
        pads.appendChild (pt, nullptr);
    }
    tree.appendChild (pads, nullptr);
    return tree;
}

std::unique_ptr<Track> SliceLabProcessor::trackFromTree (const juce::ValueTree& tree)
{
    if (! tree.hasType ("TRACK")) return nullptr;
    auto t = std::make_unique<Track>();
    t->name = tree.getProperty ("name", "Track").toString();
    t->midiChannel = juce::jlimit (1, 16, (int) tree.getProperty ("channel", 1));
    t->sample.name = tree.getProperty ("sampleName").toString();
    t->sample.sampleRate = tree.getProperty ("sampleRate", 44100.0);

    if (const auto* block = tree.getProperty ("audio").getBinaryData())
        decodeAudio (*block, t->sample);
    if (! t->sample.hasAudio()) return nullptr;

    for (const auto& c : tree.getChildWithName ("CHOPS"))
        t->sample.slices.push_back (sliceFromTree (c));
    sanitiseSlices (t->sample.slices, t->sample.numSamples());

    t->pads.assign ((size_t) Track::numPads, Slice{});
    t->padChop.assign ((size_t) Track::numPads, -1);
    for (const auto& pt : tree.getChildWithName ("PADS"))
    {
        const int pad = pt.getProperty ("pad", -1);
        const int chop = pt.getProperty ("chop", -1);
        if (pad < 0 || pad >= Track::numPads || chop < 0 || chop >= (int) t->sample.slices.size()) continue;
        auto s = sliceFromTree (pt);
        s.start = juce::jlimit (0, t->sample.numSamples(), s.start);
        s.end = juce::jlimit (s.start, t->sample.numSamples(), s.end);
        t->pads[(size_t) pad] = s;
        t->padChop[(size_t) pad] = chop;
    }
    return t;
}

bool SliceLabProcessor::saveTrackToFile (int index, const juce::File& file, juce::String& error)
{
    if (index < 0 || index >= (int) tracks.size()) { error = "No track to save"; return false; }
    juce::ValueTree root ("SLICELAB_TRACK");
    root.setProperty ("version", 1, nullptr);
    root.appendChild (trackToTree (*tracks[(size_t) index]), nullptr);

    juce::TemporaryFile temp (file);
    {
        juce::FileOutputStream out (temp.getFile());
        if (out.failedToOpen()) { error = "Couldn't write " + file.getFileName(); return false; }
        root.writeToStream (out);
    }
    if (! temp.overwriteTargetFileWithTemporary()) { error = "Couldn't write " + file.getFileName(); return false; }
    return true;
}

int SliceLabProcessor::loadTrackFromFile (const juce::File& file, juce::String& error)
{
    if ((int) tracks.size() >= kMaxTracks) { error = "You can have up to 16 tracks, one per MIDI channel"; return -1; }
    juce::FileInputStream in (file);
    if (in.failedToOpen()) { error = "Couldn't open " + file.getFileName(); return -1; }
    const auto root = juce::ValueTree::readFromStream (in);
    auto t = root.hasType ("SLICELAB_TRACK") ? trackFromTree (root.getChild (0)) : nullptr;
    if (t == nullptr) { error = file.getFileName() + " isn't a SliceLab track"; return -1; }
    t->midiChannel = nextFreeChannel();
    addTrack (std::move (t));
    return currentTrack;
}

//==============================================================================
void SliceLabProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::ValueTree root ("SLICELAB");
    root.setProperty ("version", 1, nullptr);
    root.appendChild (apvts.copyState(), nullptr);

    root.setProperty ("name", data.name, nullptr);
    root.setProperty ("sampleRate", data.sampleRate, nullptr);
    root.setProperty ("selected", selectedSlice, nullptr);
    root.setProperty ("padBank", padBank, nullptr);
    root.setProperty ("rootNote", getRootNote(), nullptr);
    juce::ValueTree tuneTree ("TUNE");
    tuneTree.setProperty ("originalBpm", tune.originalBpm, nullptr);
    tuneTree.setProperty ("originalKey", tune.originalKey, nullptr);
    tuneTree.setProperty ("targetBpm", tune.targetBpm, nullptr);
    tuneTree.setProperty ("semitones", tune.semitones, nullptr);
    tuneTree.setProperty ("preserveKey", tune.preserveKey, nullptr);
    root.appendChild (tuneTree, nullptr);
    root.setProperty ("viewMode", viewMode, nullptr);
    root.setProperty ("currentTrack", currentTrack, nullptr);
    root.setProperty ("selectedTrackPad", selectedTrackPad, nullptr);

    juce::ValueTree tracksTree ("TRACKS");
    for (const auto& t : tracks) tracksTree.appendChild (trackToTree (*t), nullptr);
    root.appendChild (tracksTree, nullptr);

    juce::ValueTree chopTree ("CHOP");
    chopTree.setProperty ("mode", (int) chopSettings.mode, nullptr);
    chopTree.setProperty ("sensitivity", chopSettings.sensitivity, nullptr);
    chopTree.setProperty ("minSliceMs", chopSettings.minSliceMs, nullptr);
    chopTree.setProperty ("regions", chopSettings.regions, nullptr);
    chopTree.setProperty ("bpm", chopSettings.bpm, nullptr);
    chopTree.setProperty ("beatsPerSlice", chopSettings.beatsPerSlice, nullptr);
    chopTree.setProperty ("snap", chopSettings.snapToZero, nullptr);
    root.appendChild (chopTree, nullptr);

    juce::ValueTree slicesTree ("SLICES");
    for (const auto& s : data.slices) slicesTree.appendChild (sliceToTree (s), nullptr);
    root.appendChild (slicesTree, nullptr);

    if (data.hasAudio())
    {
        juce::MemoryBlock audioBlock;
        if (encodeAudio (data, audioBlock))
            root.setProperty ("audio", juce::var (audioBlock), nullptr);
    }

    juce::MemoryOutputStream mos (destData, false);
    root.writeToStream (mos);
}

void SliceLabProcessor::setStateInformation (const void* bytes, int sizeInBytes)
{
    const auto root = juce::ValueTree::readFromData (bytes, (size_t) sizeInBytes);
    if (! root.hasType ("SLICELAB")) return;

    const auto params = root.getChildWithName (apvts.state.getType());
    if (params.isValid()) apvts.replaceState (params);

    if (const auto c = root.getChildWithName ("CHOP"); c.isValid())
    {
        chopSettings.mode          = (ChopMode) (int) c.getProperty ("mode", 0);
        chopSettings.sensitivity   = c.getProperty ("sensitivity", 50.0f);
        chopSettings.minSliceMs    = c.getProperty ("minSliceMs", 60.0f);
        chopSettings.regions       = c.getProperty ("regions", 16);
        chopSettings.bpm           = c.getProperty ("bpm", 90.0);
        chopSettings.beatsPerSlice = c.getProperty ("beatsPerSlice", 1.0);
        chopSettings.snapToZero    = c.getProperty ("snap", true);
    }
    padBank = root.getProperty ("padBank", 0);
    rootNote.store (juce::jlimit (0, 127, (int) root.getProperty ("rootNote", 36)));
    tune = {};
    if (const auto tt = root.getChildWithName ("TUNE"); tt.isValid())
    {
        tune.originalBpm = tt.getProperty ("originalBpm", 0.0);
        tune.originalKey = juce::jlimit (-1, 23, (int) tt.getProperty ("originalKey", -1));
        tune.targetBpm = tt.getProperty ("targetBpm", tune.originalBpm);
        tune.semitones = juce::jlimit (-kMaxSemitones, kMaxSemitones, (int) tt.getProperty ("semitones", 0));
        tune.preserveKey = tt.getProperty ("preserveKey", true);
    }

    SampleData d;
    d.name = root.getProperty ("name").toString();
    d.sampleRate = root.getProperty ("sampleRate", 44100.0);

    if (const auto* block = root.getProperty ("audio").getBinaryData())
        decodeAudio (*block, d);

    for (const auto& st : root.getChildWithName ("SLICES"))
        d.slices.push_back (sliceFromTree (st));
    sanitiseSlices (d.slices, d.numSamples());

    undoStack.clear();
    redoStack.clear();
    selectedSlice = root.getProperty ("selected", 0);

    std::vector<std::unique_ptr<Track>> loaded;
    for (const auto& tt : root.getChildWithName ("TRACKS"))
        if (auto t = trackFromTree (tt))
        {
            t->uid = nextTrackUid++;
            loaded.push_back (std::move (t));
        }
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        std::swap (tracks, loaded);
    }
    loaded.clear();
    viewMode = juce::jlimit (0, 1, (int) root.getProperty ("viewMode", 0));
    currentTrack = juce::jlimit (0, juce::jmax (0, (int) tracks.size() - 1), (int) root.getProperty ("currentTrack", 0));
    selectedTrackPad = juce::jlimit (0, Track::numPads - 1, (int) root.getProperty ("selectedTrackPad", 0));

    publish (std::move (d), true);
}

//==============================================================================
juce::AudioProcessorEditor* SliceLabProcessor::createEditor()
{
    return new SliceLabEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SliceLabProcessor();
}
