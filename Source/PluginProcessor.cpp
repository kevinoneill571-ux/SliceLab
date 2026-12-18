#include "PluginProcessor.h"
#include "StemExport.h"
#include "SampleOps.h"
#include <cstring>
#include <cmath>
#include <unordered_set>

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

    struct HistoryAudio final : juce::ReferenceCountedObject
    {
        explicit HistoryAudio (const juce::AudioBuffer<float>& source) : buffer (source) {}
        const juce::AudioBuffer<float> buffer;
    };

    juce::var audioForHistory (const SampleData& sample)
    {
        if (! sample.hasAudio()) return {};
        if (sample.historyAudio.isVoid()) sample.historyAudio = juce::var (new HistoryAudio (sample.audio));
        return sample.historyAudio;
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
namespace
{
    /** Sets a pattern's length in steps. Growing by a whole multiple repeats what's there, so a
        1-bar loop lengthened to 4 bars still plays the same; lanes with their own length repeat by themselves. */
    void resizeRepeating (seq::Pattern& work, int steps)
    {
        steps = juce::jlimit (1, seq::kMaxSteps, steps);
        const int old = juce::jlimit (1, seq::kMaxSteps, work.length);
        if (steps == old) return;
        if (steps > old && steps % old == 0)
        {
            for (auto& lane : work.lanes)
            {
                if (lane.length > 0) continue;
                for (int i = old; i < steps; ++i) lane.steps[(size_t) i] = lane.steps[(size_t) (i % old)];
                std::vector<seq::StepHit> tiled;
                for (int k = 0; k < steps / old; ++k)
                    for (auto hit : lane.hits)
                        if (hit.step < old) { hit.step += k * old; tiled.push_back (hit); }
                lane.hits = std::move (tiled);
            }
            for (int i = old; i < steps; ++i) work.cutoff[(size_t) i] = work.cutoff[(size_t) (i % old)];
        }
        work.length = steps;
    }

    /** A Rec take into a page's working pattern runs for the Rec menu's take length: an empty pattern
        takes that length, and a shorter one with steps grows to it (repeating what it has). */
    void fitWorkToTake (seq::Sequencer& s, seq::Pattern& work)
    {
        const int bars = juce::jlimit (1, 16, s.takeBars.load());
        const int steps = juce::roundToInt (bars * seq::kBeatsPerBar / seq::stepBeats (work.stepSize));
        if (seq::partsOf (work).empty() || steps > work.length) resizeRepeating (work, steps);
    }

    bool loadedAsStandalone()
    {
        return juce::PluginHostType::getPluginLoadedAs() == juce::AudioProcessor::wrapperType_Standalone;
    }

    // The standalone app asks for up to this many inputs; the audio interface opens as many as it has.
    constexpr int kMaxStandaloneInputs = 32;
}

juce::AudioProcessor::BusesProperties SliceLabProcessor::makeBuses()
{
    auto b = BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true);
    if (loadedAsStandalone())
        return b.withInput ("Input", juce::AudioChannelSet::discreteChannels (kMaxStandaloneInputs), true);
    return b.withInput ("Input", juce::AudioChannelSet::stereo(), false)
            .withInput ("Sidechain", juce::AudioChannelSet::stereo(), true);
}

SliceLabProcessor::SliceLabProcessor()
    : AudioProcessor (makeBuses()),
      apvts (*this, nullptr, "PARAMS", createLayout()),
      standaloneApp (loadedAsStandalone())
{
    formatManager.registerBasicFormats();
    masterParam = apvts.getRawParameterValue ("master");
    limitParam = apvts.getRawParameterValue ("master_limit");
    clickLevelParam = apvts.getRawParameterValue ("click_level");
    bass.attach (apvts);
    drums.attach (apvts);
    fltAutoParam = apvts.getRawParameterValue ("drum_flt_auto");
    cutoffRange = apvts.getParameterRange ("drum_flt_cutoff");
    for (auto& p : voicePlayheads) p.store (-1);
    for (auto& p : voiceSources) p.store (kEditorSource);

    auto first = std::make_unique<ProgramSlot>();
    first->name = "Program 1";
    library.push_back (std::move (first));
    startTimer (20);   // applies MIDI program changes
}

SliceLabProcessor::~SliceLabProcessor()
{
    stopTimer();
    stemRecording.reset();   // closes the files with what was recorded
    ++renderGen;                              // tells a running render to drop its result
    renderPool.removeAllJobs (true, 60000);
}

juce::AudioProcessorValueTreeState::ParameterLayout SliceLabProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "master", 1 }, "Master",
        juce::NormalisableRange<float> (kMasterMinDb, 0.0f, 0.1f), kMasterDefaultDb,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));
    // the output's safety limiter, on by default: off to compare with the unlimited output
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "master_limit", 1 }, "Master Limiter", true));
    // the metronome click's level, on top of Master: 0 dB is the level it always had
    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "click_level", 1 }, "Click Level",
        juce::NormalisableRange<float> (kClickMinDb, kClickMaxDb, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));
    BassSynth::addParameters (layout);
    DrumSynth::addParameters (layout);
    return layout;
}

bool SliceLabProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono()) return false;
    // the standalone app takes however many inputs the audio interface has
    if (standaloneApp)
        return layouts.inputBuses.size() == 1 && layouts.inputBuses[0].size() <= kMaxStandaloneInputs;
    // the audio inputs (only used by the Sampler) may be off, mono or stereo
    for (const auto& in : layouts.inputBuses)
        if (! in.isDisabled() && in != juce::AudioChannelSet::stereo() && in != juce::AudioChannelSet::mono())
            return false;
    return true;
}

void SliceLabProcessor::prepareToPlay (double sampleRate, int)
{
    hostRate = sampleRate;
    if (recState.load() == (int) RecState::idle) recRate = sampleRate;
    for (auto& v : voices) v.active = false;
    bass.prepare (sampleRate);
    for (auto& ch : bassMap) ch.fill (0);
    bassKeysDown.fill (0);
    drums.prepare (sampleRate);
    for (auto& o : pendingOffs) o.used = false;
    lastMasterGain = -1.0f;
    limiterGain = 1.0f;
}

//==============================================================================
void SliceLabProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();

    // Sampler: record the audio coming in (sidechain first, else the main input) before it's cleared
    const int rs = recState.load (std::memory_order_relaxed);
    const bool wantsInput = sampler.source == RecSource::sidechain;
    if (standaloneApp)
    {
        // the interface's inputs are the first channels of the buffer
        const int nIn = getTotalNumInputChannels();
        numAudioInputs.store (nIn, std::memory_order_relaxed);
        if (wantsInput && nIn > 0)
        {
            int l = sampler.inputFirst, r = sampler.inputPair ? l + 1 : l;
            if (r >= nIn) { l = 0; r = juce::jmin (1, nIn - 1); }   // that input has gone: fall back to In 1+2
            recordBlock (buffer.getReadPointer (l), buffer.getReadPointer (r), numSamples);
        }
    }
    else if (wantsInput)
    {
        const juce::AudioBuffer<float>* inBuf = nullptr;
        juce::AudioBuffer<float> bus;
        for (int b = getBusCount (true) - 1; b >= 0; --b)
            if (getBus (true, b) != nullptr && getBus (true, b)->isEnabled() && getBus (true, b)->getNumberOfChannels() > 0)
            {
                bus = getBusBuffer (buffer, true, b);
                inBuf = &bus;
                break;
            }
        if (inBuf != nullptr && inBuf->getNumChannels() > 0)
            recordBlock (inBuf->getReadPointer (0), inBuf->getReadPointer (juce::jmin (1, inBuf->getNumChannels() - 1)), numSamples);
    }
    juce::ignoreUnused (rs);
    buffer.clear();

    if (killAllVoices.exchange (false))
        for (auto& v : voices) v.active = false;

    const juce::SpinLock::ScopedTryLockType lock (dataLock);
    if (! lock.isLocked())
        return; // the editor is swapping in an edit right now; skip this block

    if (releaseToolbarNotes.exchange (false))
    {
        // Release only sequenced notes. Live MIDI and pads played by hand keep their own gates.
        for (auto& voice : voices)
            if (voice.active && voice.channel == kSeqChannel) voice.choking = true;
        for (auto& off : pendingOffs)
            if (off.used)
            {
                if (off.source == kBassSource) releaseSequencedBass (off.note);
                off.used = false;
            }
        clickLeft = 0;
    }

    if (chokeEditorVoices.exchange (false))
        for (auto& v : voices)
            if (v.active && v.source == kEditorSource && v.program < 0) v.choking = true;   // tempo render swapped in

    double hostBpm = 120.0, hostPpq = 0.0, barStartPpq = -1.0, beatsPerBar = 4.0;
    bool hostPlaying = false, gotBpm = false;
    if (auto* ph = getPlayHead(); ph != nullptr && ! standaloneApp)
        if (const auto info = ph->getPosition())
        {
            if (const auto bpm = info->getBpm())
            {
                hostBpm = *bpm;
                lastHostBpm.store (*bpm, std::memory_order_relaxed);
                gotBpm = true;
            }
            if (const auto ppq = info->getPpqPosition(); ppq && info->getIsPlaying())
            {
                hostPlaying = true;
                hostPpq = *ppq;
            }
            if (const auto bar = info->getPpqPositionOfLastBarStart()) barStartPpq = *bar;
            if (const auto sig = info->getTimeSignature(); sig && sig->numerator > 0 && sig->denominator > 0)
                beatsPerBar = sig->numerator * 4.0 / sig->denominator;
        }
    if (! gotBpm)
    {
        // no tempo from a host (the standalone app): the Tempo field's
        hostBpm = ownTempo.load (std::memory_order_relaxed);
        lastHostBpm.store (hostBpm, std::memory_order_relaxed);
    }
    // What plays: Live's tempo while Live plays, else SliceLab's own (which follows Live's until you set it)
    double playBpm = hostBpm;
    if (gotBpm && ! hostPlaying)
    {
        if (! ownTempoChosen.load (std::memory_order_relaxed)) ownTempo.store (juce::jlimit (20.0, 300.0, hostBpm), std::memory_order_relaxed);
        playBpm = ownTempo.load (std::memory_order_relaxed);
    }
    livePlaying.store (hostPlaying, std::memory_order_relaxed);
    playingBpm.store (playBpm, std::memory_order_relaxed);
    bass.setTempo (playBpm);
    bass.setSongPosition (hostPpq, hostPlaying);
    float* outL = buffer.getWritePointer (0);
    // (the standalone app's buffer can have more channels than outputs: the extra ones are inputs)
    const int numOuts = juce::jlimit (1, buffer.getNumChannels(), getTotalNumOutputChannels());
    float* outR = buffer.getWritePointer (juce::jmin (1, numOuts - 1));
    const bool monoOut = numOuts < 2;
    // stems: each sound also goes to its own pair of channels
    auto* capturing = capture.load (std::memory_order_acquire);
    juce::AudioBuffer<float>* stems = nullptr;
    auto* hook = channelHook.load (std::memory_order_acquire);
    if (hook != nullptr && ! hook->isActive()) hook = nullptr;
    const bool tapOn = stemTapOn.load (std::memory_order_acquire);
    if (tapOn || hook != nullptr)
    {
        if (numSamples <= stemBuf.getNumSamples())
        {
            stems = &stemBuf;
            stemBuf.clear (0, numSamples);
        }
        else if (capturing != nullptr) capturing->overflow = true;
    }
    auto renderAll = [&] (int start, int n)
    {
        renderVoices (buffer, start, n, stems);
        if (stems != nullptr)
        {
            float* bl = stems->getWritePointer (2 * stemBass, start);
            float* br = stems->getWritePointer (2 * stemBass + 1, start);
            bass.render (bl, br, n);
            float* dl = stems->getWritePointer (2 * stemDrums, start);
            float* dr = stems->getWritePointer (2 * stemDrums + 1, start);
            float* hl = stems->getWritePointer (2 * stemHybridDrums, start);
            float* hr = stems->getWritePointer (2 * stemHybridDrums + 1, start);
            float* voiceOut[DrumSynth::numVoices];
            float* hybridVoiceOut[DrumSynth::numVoices];
            for (int v = 0; v < DrumSynth::numVoices; ++v)
            {
                voiceOut[v] = stems->getWritePointer (2 * (stemDrumVoice0 + v), start);
                hybridVoiceOut[v] = stems->getWritePointer (2 * (stemHybridVoice0 + v), start);
            }
            drums.render (dl, dr, n, voiceOut, hl, hr, hybridVoiceOut);
            juce::FloatVectorOperations::add (outL + start, bl, n);
            juce::FloatVectorOperations::add (outL + start, dl, n);
            juce::FloatVectorOperations::add (outL + start, hl, n);
            if (! monoOut)
            {
                juce::FloatVectorOperations::add (outR + start, br, n);
                juce::FloatVectorOperations::add (outR + start, dr, n);
                juce::FloatVectorOperations::add (outR + start, hr, n);
            }
            return;
        }
        if (monoOut)
        {
            float scratch[512];
            for (int done = 0; done < n; done += 512)
            {
                const int m = juce::jmin (512, n - done);
                std::fill (scratch, scratch + m, 0.0f);
                bass.render (outL + start + done, scratch, m);
            }
        }
        else bass.render (outL + start, outR + start, n);
        if (monoOut)
        {
            float scratch[512];
            for (int done = 0; done < n; done += 512)
            {
                const int m = juce::jmin (512, n - done);
                std::fill (scratch, scratch + m, 0.0f);
                drums.render (outL + start + done, scratch, m);
            }
        }
        else drums.render (outL + start, outR + start, n);
    };

    // the sequencer's hits and the note-offs due in this block, in time order, between the MIDI
    struct Timed { int offset; int event; int off; };
    std::array<Timed, 384> timed;
    int numTimed = 0;
    const int numSeq = sequencer.process (numSamples, hostRate, playBpm, hostPlaying, hostPpq,
                                          seqEvents.data(), (int) seqEvents.size());

    // the pattern's filter automation drives the drum filter, unless Auto is off
    {
        const int cv = sequencer.cutoffNow.load (std::memory_order_relaxed);
        const bool on = cv >= 0 && fltAutoParam != nullptr && fltAutoParam->load() > 0.5f;
        drums.setCutoffOverride (on ? cutoffRange.convertFrom0to1 ((float) cv / 255.0f) : -1.0f);
    }

    // pads, drum names and bass notes played from the window (after the sequencer, so Rec knows the beat)
    midiOffset = 0;
    eraseChannel = 0;
    eraseNote = -1;
    handleUiEvents();
    if (const uint32_t hits = drumUiHits.exchange (0); hits != 0)
        for (int v = 0; v < DrumSynth::numVoices; ++v)
            if ((hits >> v) & 1u)
            {
                drums.trigger (v, false);
                recordHit (seq::LaneKind::drum, v, 0);
            }
    if (const int e = bassUiEvent.exchange (0); e != 0)
    {
        if (e > 0) { bass.useSound (nullptr); bass.noteOn (e - 1, 0.8f); recordHit (seq::LaneKind::bass, 0, 0, e - 1, false, 0.8f); noteBassKey (e - 1); }
        else       { bass.noteOff (-e - 1);     recordHit (seq::LaneKind::bass, 0, 0, -e - 1, true); }
    }
    for (int i = 0; i < numSeq && numTimed < (int) timed.size(); ++i)
        timed[(size_t) numTimed++] = { seqEvents[(size_t) i].offset, i, -1 };
    for (int i = 0; i < (int) pendingOffs.size() && numTimed < (int) timed.size(); ++i)
        if (pendingOffs[(size_t) i].used && pendingOffs[(size_t) i].due < sampleClock + numSamples)
            timed[(size_t) numTimed++] = { (int) juce::jlimit ((int64_t) 0, (int64_t) numSamples - 1, pendingOffs[(size_t) i].due - sampleClock), -1, i };
    std::stable_sort (timed.begin(), timed.begin() + numTimed,
                      [] (const Timed& a, const Timed& b) { return a.offset < b.offset || (a.offset == b.offset && a.off >= 0 && b.off < 0); });

    int pos = 0, ti = 0;
    auto fireTimedBefore = [&] (int t)
    {
        for (; ti < numTimed && timed[(size_t) ti].offset < t; ++ti)
        {
            const auto& x = timed[(size_t) ti];
            if (x.offset > pos) { renderAll (pos, x.offset - pos); pos = x.offset; }
            if (x.event >= 0) fireSequencerEvent (seqEvents[(size_t) x.event]);
            else
            {
                auto& o = pendingOffs[(size_t) x.off];
                if (o.source == kBassSource) releaseSequencedBass (o.note);
                else releaseVoices (o.source, o.note, kSeqChannel);
                o.used = false;
            }
        }
    };
    for (const auto meta : midi)
    {
        const int t = juce::jlimit (0, numSamples, meta.samplePosition);
        fireTimedBefore (t);
        if (t > pos) { renderAll (pos, t - pos); pos = t; }
        midiOffset = t;
        handleMidi (meta.getMessage());
    }
    fireTimedBefore (numSamples);
    if (pos < numSamples) renderAll (pos, numSamples - pos);
    if (hook != nullptr && stems != nullptr) runChannelHook (*hook, buffer, numSamples, monoOut);

    // Erase: the pads still held clear their steps as the playhead reaches them
    if (! eraseHeld.load (std::memory_order_relaxed)) numErasePads = 0;
    for (int i = 0; i < numErasePads; ++i) queueErase (erasePads[(size_t) i]);
    sampleClock += numSamples;
    bassNoteShown.store (bass.getCurrentNote(), std::memory_order_relaxed);

    // Master: capped at 0 dB, the bottom of its range is silence; ramped over the block so moves don't click
    const float masterGain = juce::Decibels::decibelsToGain (masterParam->load(), kMasterMinDb);
    buffer.applyGainRamp (0, numSamples, lastMasterGain < 0.0f ? masterGain : lastMasterGain, masterGain);
    if (stems != nullptr && tapOn)
    {
        for (int v = 0; v < DrumSynth::numVoices; ++v)   // drum voices are mono
            for (const int voiceStem : { stemDrumVoice0 + v, stemHybridVoice0 + v })
                stems->copyFrom (2 * voiceStem + 1, 0, *stems, 2 * voiceStem, 0, numSamples);
        stems->applyGainRamp (0, numSamples, lastMasterGain < 0.0f ? masterGain : lastMasterGain, masterGain);
        if (capturing != nullptr)
            captureBlock (*capturing, buffer, numSamples, hostPlaying, hostPpq, barStartPpq, beatsPerBar, hostBpm);
    }

    if (sampler.source == RecSource::resample)
        recordBlock (buffer.getReadPointer (0), buffer.getReadPointer (juce::jmin (1, buffer.getNumChannels() - 1)), numSamples);

    // Rec's metronome click: heard only (not in stems, exports or resampling), at the Master level
    // times Click level (the limiter after this keeps a loud click under the ceiling)
    {
        const float clickLevel = juce::Decibels::decibelsToGain (clickLevelParam->load());
        const seq::Click* cl = nullptr;
        const int nc = sequencer.getClicks (cl);
        int next = 0;
        for (int i = 0; i < numSamples; ++i)
        {
            for (; next < nc && cl[next].offset == i; ++next)
            {
                clickLeft = (int) (0.03 * hostRate);
                clickPhase = 0.0;
                clickInc = juce::MathConstants<double>::twoPi * (cl[next].downbeat ? 1600.0 : 1000.0) / hostRate;
                clickGain = cl[next].downbeat ? 0.5f : 0.35f;
                clickDecay = (float) std::exp (-1.0 / (0.008 * hostRate));
            }
            if (clickLeft <= 0) continue;
            const float v = clickGain * clickLevel * masterGain * (float) std::sin (clickPhase);   // follows Master
            clickPhase += clickInc;
            clickGain *= clickDecay;
            --clickLeft;
            for (int c = 0; c < numOuts; ++c) buffer.addSample (c, i, v);
        }
    }
    lastMasterGain = masterGain;

    // A gentle safety limiter on what's heard (not in stems, exports or resampling): a loud mix never
    // goes past the ceiling. Instant attack, ~150 ms release, stereo-linked; it does nothing below the ceiling.
    // Master Limiter off skips it, to compare with the unlimited output.
    if (limitParam->load() < 0.5f)
    {
        limiterGain = 1.0f;
        limiterGainShown.store (1.0f, std::memory_order_relaxed);
    }
    else
    {
        float lowest = 1.0f;
        constexpr float ceiling = 0.891f;   // -1 dBFS
        const float release = 1.0f - std::exp (-1.0f / (0.15f * (float) hostRate));
        auto* const* out = buffer.getArrayOfWritePointers();
        for (int i = 0; i < numSamples; ++i)
        {
            float peak = 0.0f;
            for (int c = 0; c < numOuts; ++c) peak = juce::jmax (peak, std::abs (out[c][i]));
            const float target = peak > ceiling ? ceiling / peak : 1.0f;
            limiterGain = target < limiterGain ? target : limiterGain + (target - limiterGain) * release;
            lowest = juce::jmin (lowest, limiterGain);
            if (limiterGain < 1.0f)
                for (int c = 0; c < numOuts; ++c) out[c][i] *= limiterGain;
        }
        if (lowest < limiterGainShown.load (std::memory_order_relaxed))   // the lowest since the screen last looked
            limiterGainShown.store (lowest, std::memory_order_relaxed);
    }

    for (size_t i = 0; i < voices.size(); ++i)
    {
        voicePlayheads[i].store (voices[i].active ? (int) (voices[i].pos / voices[i].posScale) : -1, std::memory_order_relaxed);
        voiceSources[i].store (voices[i].program >= 0 ? -2 : voices[i].source, std::memory_order_relaxed);
    }
}

void SliceLabProcessor::handleMidi (const juce::MidiMessage& m)
{
    const int ch = m.getChannel();
    const int note = m.getNoteNumber();
    eraseChannel = ch;
    eraseNote = m.isNoteOnOrOff() ? note : -1;
    if (m.isNoteOff()) releaseErasePad (ch, note);
    const auto takeSource = sequencer.getRecordingSource();
    const bool routedToTake = takeSource && ch == kScreenChannel;

    if (m.isNoteOn() && learningLowKey.load (std::memory_order_relaxed))
    {
        const int previous = rootNote.exchange (note, std::memory_order_relaxed);
        if (previous != note) learnedPreviousRoot.store (previous, std::memory_order_release);
        learningLowKey.store (false, std::memory_order_relaxed);
        ++dataVersion;
        return;
    }

    // Step mode on the Seq page: pads 1-16 (on any channel no track uses) program the selected lane
    if (! routedToTake && seqStepMode.load (std::memory_order_relaxed) && m.isNoteOnOrOff()
        && viewMode.load (std::memory_order_relaxed) == kSeqPage && ch >= 1 && ch <= 16)
    {
        bool trackChannel = false;
        for (const auto& t : tracks) trackChannel = trackChannel || (ch != kScreenChannel && t->midiChannel == ch);
        if (const int pad = note - getRootNote(); ! trackChannel && pad >= 0 && pad < 16)
        {
            if (m.isNoteOn()) seqStepPads.fetch_or (1u << pad);
            return;
        }
    }

    // Bass: its own channel always plays it; on the Bass page, so does every channel no track uses
    // (pads play the notes of the pad bank selected there: note + 16 per bank)
    if (ch >= 1 && ch <= 16 && (m.isNoteOn() || m.isNoteOff() || m.isPitchWheel()))
    {
        bool trackChannel = false;
        for (const auto& t : tracks) trackChannel = trackChannel || (ch != kScreenChannel && t->midiChannel == ch);
        const bool ownChannel = ! routedToTake && ! trackChannel && ch == bassChannel.load (std::memory_order_relaxed);   // a track on it wins
        const bool pageRoute = ! trackChannel && (routedToTake ? takeSource->kind == seq::LaneKind::bass
                                                               : viewMode.load (std::memory_order_relaxed) == kBassPage);

        if (m.isNoteOn() && (ownChannel || pageRoute))
        {
            const int played = ownChannel ? note : juce::jlimit (0, 127, note + 16 * padBank.load (std::memory_order_relaxed));
            if (const int old = bassMap[(size_t) ch][(size_t) note]; old > 0)
            {
                bass.noteOff (old - 1);
                if (bassKeysDown[(size_t) (old - 1)] > 0) --bassKeysDown[(size_t) (old - 1)];
            }
            bassMap[(size_t) ch][(size_t) note] = (uint8_t) (played + 1);
            ++bassKeysDown[(size_t) played];
            bass.useSound (nullptr);   // the pads play the knobs
            bass.noteOn (played, m.getFloatVelocity());
            recordHit (seq::LaneKind::bass, 0, 0, played, false, m.getFloatVelocity());
            noteBassKey (played);
            return;
        }
        if (m.isNoteOff())
        {
            if (const int old = bassMap[(size_t) ch][(size_t) note]; old > 0)
            {
                bassMap[(size_t) ch][(size_t) note] = 0;
                if (bassKeysDown[(size_t) (old - 1)] > 0) --bassKeysDown[(size_t) (old - 1)];
                bass.noteOff (old - 1);
                recordHit (seq::LaneKind::bass, 0, 0, old - 1, true);
                if (ownChannel || pageRoute) return;
            }
        }
        if (m.isPitchWheel() && (ownChannel || pageRoute))
        {
            bass.pitchBend (m.getPitchWheelValue());
            if (ownChannel) return;
        }
    }

    // Drums: their own channel plays the SliceLab drum map; on the Drums page, so does every channel no
    // track uses, with pads 1-11 playing the voices in order (kick .. closed hat)
    if (ch >= 1 && ch <= 16 && (m.isNoteOn() || m.isNoteOff()))
    {
        bool trackChannel = false;
        for (const auto& t : tracks) trackChannel = trackChannel || (ch != kScreenChannel && t->midiChannel == ch);
        const bool ownChannel = ! routedToTake && ! trackChannel && ch == drumChannel.load (std::memory_order_relaxed);
        const bool pageRoute = ! trackChannel && (routedToTake ? takeSource->kind == seq::LaneKind::drum
                                                               : viewMode.load (std::memory_order_relaxed) == kDrumPage);
        if (ownChannel || pageRoute)
        {
            // Step mode on the Drums page: pads 1-16 go to the page, to program steps
            if (! routedToTake && drumStepMode.load (std::memory_order_relaxed)
                && viewMode.load (std::memory_order_relaxed) == kDrumPage)
            {
                if (const int pad = note - getRootNote(); m.isNoteOn() && pad >= 0 && pad < 16)
                    drumStepPads.fetch_or (1u << pad);
                return;
            }
            if (m.isNoteOn())
            {
                const int v = ownChannel ? DrumSynth::voiceForNote (note, drums.usesGmMidiMap()) : note - getRootNote();
                if (v >= 0 && v < DrumSynth::numVoices)
                {
                    drums.trigger (v, m.getVelocity() >= 110);
                    recordHit (seq::LaneKind::drum, v, 0, 0, false, m.getFloatVelocity());
                    // the Drums page's Rec: into the working pattern, on the nearest step
                    if (const int step = sequencer.drumOverdubStepAt (midiOffset); step >= 0)
                        if (const juce::AbstractFifo::ScopedWrite w (overdubFifo, 1); w.blockSize1 > 0)
                            overdubHits[(size_t) w.startIndex1] = { v, step, m.getVelocity() >= 110 };
                }
            }
            return;   // drums ignore note-offs
        }
    }

    const int rootNote = getRootNote();
    if (m.isNoteOn() && sampler.sliceMethod && recState.load (std::memory_order_relaxed) == (int) RecState::recording)
    {
        ++markRequests;   // Sampler, Slice method: keys drop slice marks instead of playing
        return;
    }
    if (m.isNoteOn())
    {
        // Channel 1 plays what's on screen; on other channels every track listening there plays,
        // and channels no track uses play the sample editor.
        if (ch == kScreenChannel)
        {
            const bool trackTake = routedToTake && takeSource->kind == seq::LaneKind::trackPad;
            const int shown = trackTake ? trackIndexForUid (takeSource->trackUid) : currentTrack.load (std::memory_order_relaxed);
            const bool trackShown = (trackTake || viewMode.load (std::memory_order_relaxed) == 1)
                                    && shown >= 0 && shown < (int) tracks.size();
            startVoice (trackShown ? shown : kEditorSource, note - rootNote, note, ch, m.getFloatVelocity());
            if (trackShown) recordHit (seq::LaneKind::trackPad, note - rootNote, tracks[(size_t) shown]->uid, 0, false, m.getFloatVelocity());
            else recordHit (seq::LaneKind::chop, note - rootNote, 0, 0, false, m.getFloatVelocity());
            return;
        }
        bool anyTrack = false;
        for (int t = 0; t < (int) tracks.size(); ++t)
            if (tracks[(size_t) t]->midiChannel == ch)
            {
                anyTrack = true;
                startVoice (t, note - rootNote, note, ch, m.getFloatVelocity());
                recordHit (seq::LaneKind::trackPad, note - rootNote, tracks[(size_t) t]->uid, 0, false, m.getFloatVelocity());
            }
        if (! anyTrack)
        {
            startVoice (kEditorSource, note - rootNote, note, ch, m.getFloatVelocity());
            recordHit (seq::LaneKind::chop, note - rootNote, 0, 0, false, m.getFloatVelocity());
        }
    }
    else if (m.isNoteOff())
    {
        for (auto& v : voices)
            if (v.active && v.channel == ch && v.note == note && ! v.oneShot) v.released = true;
    }
    else if (m.isProgramChange())
    {
        // like notes, program changes on a channel a track uses belong to that track
        for (const auto& t : tracks)
            if (ch != kScreenChannel && t->midiChannel == ch) return;
        pendingProgramChange.store (m.getProgramChangeNumber(), std::memory_order_relaxed);
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
    {
        for (auto& v : voices) if (v.active) v.choking = true;
        bass.allNotesOff();
        for (auto& c : bassMap) c.fill (0);
        bassKeysDown.fill (0);
    }
}

void SliceLabProcessor::recordHit (seq::LaneKind kind, int index, int uid, int note, bool off, float velocity)
{
    if (eraseHeld.load (std::memory_order_relaxed))
    {
        if (! off) holdErasePad (kind, index, uid);   // while erasing, pads erase instead of recording
        return;
    }
    if (! sequencer.recording.load (std::memory_order_relaxed) || ! sequencer.isRunning() || sequencer.playsSong()) return;
    if (const auto source = sequencer.getRecordingSource(); source
        && (source->kind != kind || (kind == seq::LaneKind::trackPad && source->trackUid != uid))) return;
    const double beat = sequencer.beatAt (midiOffset);
    const int quantize = sequencer.quantizeOn.load() ? sequencer.quantizeDivision.load() : 0;
    if (! sequencer.takeAccepts (beat, quantize) && ! (off && kind == seq::LaneKind::bass)) return;
    if (kind != seq::LaneKind::bass && kind != seq::LaneKind::drum && (index < 0 || index >= kMaxSlices)) return;
    const juce::AbstractFifo::ScopedWrite w (recFifo, 1);
    if (w.blockSize1 < 1) return;
    auto& h = recHits[(size_t) w.startIndex1];
    h.kind = kind;
    h.index = index;
    h.trackUid = uid;
    h.note = note;
    h.off = off;
    h.beat = beat - sequencer.takeOrigin();
    h.pattern = sequencer.takePattern();
    h.velocity = velocity;
}

int SliceLabProcessor::deleteLastTake()
{
    const HistoryEdit history (*this);
    const int idx = sequencer.lastTake.load();
    if (idx < 0 || idx >= sequencer.patternCount()) return -1;
    sequencer.stopTake();
    drainRecordedHits();   // hits still on their way go in first, then everything goes
    editSequencer ([idx] (seq::Sequencer& s)
    {
        s.deletePattern (idx);
        s.current = idx;   // stay on it: the next Rec records into the same slot
    });
    return idx;
}

int SliceLabProcessor::startRecordingTake (juce::String& error, std::optional<seq::RecordingSource> source)
{
    if (! source) { error = "Pick a track to record."; return -1; }   // chops are recorded on a track of their own
    if (source->kind == seq::LaneKind::trackPad && trackIndexForUid (source->trackUid) < 0)
    {
        error = "Select a track before recording a pattern.";
        return -1;
    }
    drainRecordedHits();
    auto before = makeStateTree (true);
    int target = -1;
    editSequencer ([&] (seq::Sequencer& s)
    {
        if (source->kind == seq::LaneKind::trackPad && s.trackWorkMode.load() && source->trackUid == s.trackWorkUid.load())
        {
            // the Tracks page: the track's pads overdub its working pattern as it loops, keeping what's
            // there, until Rec again (as on the Drums page; Shift+Rec saves it as a new pattern)
            target = s.trackWorkIndex();
            fitWorkToTake (s, s.trackWork);
            s.startTake (target, source);
            return;
        }
        if (source->kind == seq::LaneKind::bass && s.bassWorkMode.load())
        {
            // the Bass page: what you play overdubs its working pattern as it loops, keeping what's
            // there, until Rec again (as on the Drums page; Shift+Rec saves it as a new pattern)
            target = s.bassWorkIndex();
            fitWorkToTake (s, s.bassWork);
            s.startTake (target, source);
            return;
        }
        // the pattern on screen if it's empty, else the first empty one: each take gets its own pattern
        target = s.emptyPatternSlot (s.current.load());
        if (target < 0) return;
        auto& p = s.claim (target);
        p = seq::Pattern{};
        if (source->kind == seq::LaneKind::drum) p.lanes = seq::Sequencer::defaultLanes();
        p.stepSize = seq::sixteenth;
        p.length = juce::jlimit (1, seq::kMaxSteps, juce::jlimit (1, 16, s.takeBars.load()) * 16);
        if (source && source->kind == seq::LaneKind::drum) p.drumMachine = drums.isHybrid() ? 1 : 0;
        s.startTake (target, source);
    }, false);
    if (target >= 0)
    {
        takeHistoryStart = std::move (before);
        ++takeHistoryId;
    }
    if (target < 0) error = "This set has the most patterns it can hold (" + juce::String (seq::kMaxPatterns) + "). Delete one to record a new take.";
    return target;
}

void SliceLabProcessor::startDrumRecording()
{
    if (viewMode.load() != kDrumPage || sequencer.isDrumOverdub()) return;
    drainDrumRecording();
    overdubHistoryStart = makeStateTree (true);
    sequencer.startDrumOverdub();
}

void SliceLabProcessor::recordNewDrumPattern()
{
    if (viewMode.load() != kDrumPage || sequencer.isDrumOverdub()) return;
    drainDrumRecording();
    auto before = makeStateTree (true);   // Undo goes back to the pattern you were on
    if (! seq::partsOf (sequencer.drumWork).empty()) startNewWorkPattern (false);
    sequencer.startDrumOverdub();
    overdubHistoryStart = std::move (before);
}

void SliceLabProcessor::stopDrumRecording()
{
    sequencer.stopDrumOverdub();
    drainDrumRecording();
}

void SliceLabProcessor::drainDrumRecording()
{
    if (const int n = overdubFifo.getNumReady(); n > 0)
    {
        std::vector<OverdubHit> got;
        {
            const juce::AbstractFifo::ScopedRead r (overdubFifo, n);
            for (int i = 0; i < r.blockSize1; ++i) got.push_back (overdubHits[(size_t) (r.startIndex1 + i)]);
            for (int i = 0; i < r.blockSize2; ++i) got.push_back (overdubHits[(size_t) (r.startIndex2 + i)]);
        }
        editSequencer ([&got] (seq::Sequencer& s)
        {
            auto& pat = s.drumWork;
            auto laneFor = [&pat] (seq::LaneKind kind, int index) -> seq::Lane*
            {
                for (auto& l : pat.lanes)
                    if (l.kind == kind && (kind == seq::LaneKind::accent || l.index == index)) return &l;
                if (pat.lanes.size() >= (size_t) seq::kMaxLanes) return nullptr;
                seq::Lane l;
                l.kind = kind;
                l.index = kind == seq::LaneKind::accent ? 0 : index;
                if (kind == seq::LaneKind::accent) { pat.lanes.insert (pat.lanes.begin(), l); return &pat.lanes.front(); }
                pat.lanes.push_back (l);
                return &pat.lanes.back();
            };
            for (const auto& h : got)
            {
                if (h.step < 0 || h.step >= seq::kMaxSteps) continue;
                if (auto* lane = laneFor (seq::LaneKind::drum, h.voice)) lane->steps[(size_t) h.step].on = true;
                if (h.accent)
                    if (auto* accent = laneFor (seq::LaneKind::accent, 0)) accent->steps[(size_t) h.step].on = true;
            }
        }, false);
    }
    if (! sequencer.isDrumOverdub()) endDrumRecordingHistory();   // the pass ended (Rec, Stop or another page)
}

void SliceLabProcessor::endDrumRecordingHistory()
{
    if (! overdubHistoryStart.isValid()) return;
    auto after = makeStateTree (true);
    if (! overdubHistoryStart.getChildWithName ("SEQUENCER").isEquivalentTo (after.getChildWithName ("SEQUENCER")))
    {
        undoHistory.push_back ({ std::move (overdubHistoryStart), std::move (after), -1 });
        redoHistory.clear();
        trimHistory();
    }
    overdubHistoryStart = juce::ValueTree{};
}

int SliceLabProcessor::captureDrumPattern (juce::String& error)
{
    drainRecordedHits();
    const auto parts = seq::partsOf (sequencer.drumWork);
    if (std::none_of (parts.begin(), parts.end(), [] (const seq::PatternPart& part) { return part.kind == seq::RowKind::drums; }))
    {
        error = "Add drum steps before saving a drum pattern.";
        return -1;
    }
    const int slot = sequencer.emptyPatternSlot();
    if (slot < 0)
    {
        error = "This set has the most patterns it can hold (" + juce::String (seq::kMaxPatterns) + "). Delete one first.";
        return -1;
    }

    // Duplicate: a copy of the pattern you're on, as a new pattern, and that's the one you're on now
    // (the one you copied stays as it was). Nothing starts or stops.
    editSequencer ([slot] (seq::Sequencer& s)
    {
        auto beat = s.drumWork;
        beat.drumMachine = s.drumWorkMachine.load();
        beat.drumDraft = false;
        std::erase_if (beat.lanes, [] (const seq::Lane& lane)
        {
            return lane.kind != seq::LaneKind::drum && lane.kind != seq::LaneKind::accent;
        });
        s.claim (slot) = std::move (beat);
        s.drumWorkFrom = slot;
        if (s.lastTake.load() == slot) s.lastTake = -1;
    });
    return slot;
}

bool SliceLabProcessor::loadDrumWork (int index)
{
    if (index < 0 || index >= sequencer.patternCount()) return false;
    // a pattern of the other machine: switch the Drums page to that machine first (the pattern you
    // were on stays in its own machine's place)
    if (const int machine = seq::drumMachineOf (sequencer.patterns[(size_t) index]); machine != (drums.isHybrid() ? 1 : 0))
        if (auto* hybrid = apvts.getParameter ("drum_hybrid"))
            hybrid->setValueNotifyingHost (machine == 1 ? 1.0f : 0.0f);
    editSequencer ([index] (seq::Sequencer& s)
    {
        const auto& saved = s.patterns[(size_t) index];
        s.selectDrumWork (seq::drumMachineOf (saved));   // into its own machine's working pattern
        auto work = saved;
        std::erase_if (work.lanes, [] (const seq::Lane& lane)
        {
            return lane.kind != seq::LaneKind::drum && lane.kind != seq::LaneKind::accent;
        });
        if (work.lanes.empty()) work.lanes = seq::Sequencer::defaultLanes();
        work.drumDraft = false;
        s.drumWork = std::move (work);
        s.drumWorkFrom = index;
    });
    return true;
}

void SliceLabProcessor::clearDrumWork()
{
    editSequencer ([] (seq::Sequencer& s)
    {
        const int length = s.drumWork.length, stepSize = s.drumWork.stepSize;
        const int swing = s.drumWork.swing, swingDivision = s.drumWork.swingDivision;
        s.drumWork = seq::Pattern{};
        s.drumWork.lanes = seq::Sequencer::defaultLanes();
        s.drumWork.length = length;
        s.drumWork.stepSize = stepSize;
        s.drumWork.swing = swing;
        s.drumWork.swingDivision = swingDivision;
        // it stays the same pattern: Clear empties that pattern (Start new pattern makes a new one)
    });
}

void SliceLabProcessor::setDrumWorkMode (bool on)
{
    if (sequencer.drumWorkMode.load() == on) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    // the working pattern only plays on the Drums page: leaving it (or coming to it) stops pattern playback
    // (the Grid, though, keeps playing: the working pattern plays along with it)
    if (sequencer.toolbarTarget() == 0 && sequencer.isInternalPlay() && sequencer.getTakeState() == seq::TakeState::idle && ! sequencer.playsSong())
        sequencer.setInternalPlay (false);
    syncDrumWorkLocked();
    sequencer.drumWorkMode = on;
    if (on)
    {
        reloadDrumWorkLocked();   // as its pattern is now (the Seq or Grid page may have changed it)
        matchDrumWorkToGridLoop();
    }
    ++seqVersion;
}

int SliceLabProcessor::captureBassPattern (juce::String& error)
{
    drainRecordedHits();
    const auto parts = seq::partsOf (sequencer.bassWork);
    if (std::none_of (parts.begin(), parts.end(), [] (const seq::PatternPart& part) { return part.kind == seq::RowKind::bass; }))
    {
        error = "Add bass notes before saving a bass pattern.";
        return -1;
    }
    const int slot = sequencer.emptyPatternSlot();
    if (slot < 0)
    {
        error = "This set has the most patterns it can hold (" + juce::String (seq::kMaxPatterns) + "). Delete one first.";
        return -1;
    }
    // a bassline that came with its own sound (pulled from another set) keeps one: the knobs as they are now
    std::optional<BassSynth::Sound> sound;
    if (const int from = sequencer.bassWorkFrom.load(); from >= 0 && from < sequencer.patternCount() && sequencer.patterns[(size_t) from].bassSound)
        sound = BassSynth::captureSound (apvts, bassPresetName);
    // a copy, as a new pattern; the working pattern stays as it is (and keeps playing if it was)
    editSequencer ([slot, &sound] (seq::Sequencer& s)
    {
        auto line = s.bassWork;
        std::erase_if (line.lanes, [] (const seq::Lane& lane) { return lane.kind != seq::LaneKind::bass; });
        line.bassSound = sound;
        line.drumDraft = false;
        s.claim (slot) = std::move (line);
        s.bassWorkFrom = slot;
        if (s.lastTake.load() == slot) s.lastTake = -1;
    });
    return slot;
}

bool SliceLabProcessor::loadBassWork (int index)
{
    if (index < 0 || index >= sequencer.patternCount()) return false;
    std::optional<BassSynth::Sound> sound;
    editSequencer ([index, &sound] (seq::Sequencer& s)
    {
        auto work = s.patterns[(size_t) index];
        std::erase_if (work.lanes, [] (const seq::Lane& lane) { return lane.kind != seq::LaneKind::bass; });
        sound = work.bassSound;
        work.bassSound.reset();    // the working pattern plays the knobs as they are
        work.drumDraft = false;
        s.bassWork = std::move (work);
        s.bassWorkFrom = index;
    });
    if (sound)
    {
        BassSynth::applySound (*sound, apvts);   // the knobs go to the sound it came with
        if (sound->preset.isNotEmpty()) bassPresetName = sound->preset;
    }
    return true;
}

void SliceLabProcessor::clearBassWork()
{
    editSequencer ([] (seq::Sequencer& s)
    {
        const auto& w = s.bassWork;
        seq::Pattern fresh;
        fresh.length = w.length;
        fresh.stepSize = w.stepSize;
        fresh.swing = w.swing;
        fresh.swingDivision = w.swingDivision;
        s.bassWork = std::move (fresh);
        // it stays the same pattern: Clear empties that pattern (Start new pattern makes a new one)
    });
}

void SliceLabProcessor::setBassWorkMode (bool on)
{
    if (sequencer.bassWorkMode.load() == on) return;
    if (! on) drainRecordedHits();   // the last notes recorded go into its pattern slot before the page closes
    const juce::SpinLock::ScopedLockType lock (dataLock);
    // as on the Drums page: coming or going stops a pattern playing (not the Grid, nor a take)
    if (sequencer.toolbarTarget() == 0 && sequencer.isInternalPlay() && sequencer.getTakeState() == seq::TakeState::idle && ! sequencer.playsSong())
        sequencer.setInternalPlay (false);
    if (! on && sequencer.getTakeState() != seq::TakeState::idle && sequencer.takePattern() == sequencer.bassWorkIndex())
        sequencer.stopTake();   // a take into the working pattern ends with the page
    sequencer.bassWorkMode = on;
    reloadBassWorkLocked();   // as its pattern slot is now
    ++seqVersion;
}

bool SliceLabProcessor::syncTrackWorkLocked()
{
    const int index = currentTrack.load();
    const int uid = index >= 0 && index < (int) tracks.size() ? tracks[(size_t) index]->uid : 0;
    // not while a take records into the working pattern: it stays the track it began on
    if (sequencer.getTakeState() != seq::TakeState::idle && sequencer.takePattern() == sequencer.trackWorkIndex()) return false;
    if (! sequencer.selectTrackWork (uid)) return false;
    reloadTrackWorkLocked();   // as its pattern slot is now
    return true;
}

namespace
{
    // Which working pattern: track `uid`'s pads (uid > 0), the bass (0), or the drums of a machine
    // (drumsUid (0) Analog, drumsUid (1) Hybrid).
    constexpr int drumsUid (int machine) noexcept { return -1 - machine; }
    constexpr int drumsMachine (int uid) noexcept { return -1 - uid; }

    // the working pattern's own lanes
    bool ownLane (const seq::Lane& lane, int uid) noexcept
    {
        if (uid < 0) return lane.kind == seq::LaneKind::drum || lane.kind == seq::LaneKind::accent;
        return uid > 0 ? lane.kind == seq::LaneKind::trackPad && lane.trackUid == uid : lane.kind == seq::LaneKind::bass;
    }
    bool ownPart (const seq::PatternPart& part, int uid) noexcept
    {
        if (uid < 0) return part.kind == seq::RowKind::drums;
        return uid > 0 ? part.kind == seq::RowKind::track && part.trackUid == uid : part.kind == seq::RowKind::bass;
    }
    // a pattern slot holding another instrument's part (or the other drum machine's): not this
    // working pattern's any more
    bool heldByOther (const seq::Pattern& p, int uid)
    {
        const auto parts = seq::partsOf (p);
        if (uid < 0 && ! parts.empty() && seq::drumMachineOf (p) != drumsMachine (uid)) return true;
        return std::any_of (parts.begin(), parts.end(), [uid] (const seq::PatternPart& part) { return ! ownPart (part, uid); });
    }
    seq::Pattern ownCopy (const seq::Pattern& p, int uid)
    {
        auto copy = p;
        std::erase_if (copy.lanes, [uid] (const seq::Lane& lane) { return ! ownLane (lane, uid); });
        copy.drumDraft = false;
        if (uid >= 0) copy.cutoff.fill (-1);   // the filter automation belongs to the drums
        copy.drumMachine = uid < 0 ? drumsMachine (uid) : 0;
        return copy;
    }

    void mirrorWork (seq::Sequencer& s, const seq::Pattern& work, std::atomic<int>& from, int uid)
    {
        auto copy = ownCopy (work, uid);
        const auto parts = seq::partsOf (copy);
        const bool content = std::any_of (parts.begin(), parts.end(), [uid] (const seq::PatternPart& part) { return ownPart (part, uid); });
        int slot = from.load();
        if (slot >= s.patternCount() || (slot >= 0 && heldByOther (s.patterns[(size_t) slot], uid))) slot = -1;
        if (slot < 0)
        {
            if (! content) { from = -1; return; }   // nothing yet: no slot taken
            slot = s.emptyPatternSlot();
            if (slot < 0) return;                    // the most patterns a set can have: it stays on this page
            if (s.lastTake.load() == slot) s.lastTake = -1;   // Delete take no longer means this pattern
        }
        auto& dest = s.claim (slot);
        if (! content)
        {
            // emptied (Clear, or Undo back to nothing): the slot is an empty pattern again
            seq::Pattern fresh;
            fresh.lanes = seq::Sequencer::defaultLanes();
            fresh.length = copy.length;
            fresh.stepSize = copy.stepSize;
            fresh.swing = copy.swing;
            fresh.swingDivision = copy.swingDivision;
            fresh.drumMachine = copy.drumMachine;
            dest = std::move (fresh);
        }
        else
        {
            if (uid == 0) copy.bassSound = dest.bassSound;   // a bassline's own sound stays with it
            dest = std::move (copy);
        }
        from = slot;
    }

    void reloadWork (seq::Sequencer& s, seq::Pattern& work, std::atomic<int>& from, int uid)
    {
        const int slot = from.load();
        if (slot < 0 || slot >= s.patternCount())
        {
            mirrorWork (s, work, from, uid);   // not in a slot yet (a set saved before this): it takes one
            return;
        }
        const auto& p = s.patterns[(size_t) slot];
        if (heldByOther (p, uid))
        {
            // its slot went to another instrument: a new, empty one
            seq::Pattern fresh;
            fresh.length = work.length;
            fresh.stepSize = work.stepSize;
            fresh.swing = work.swing;
            fresh.swingDivision = work.swingDivision;
            if (uid < 0) fresh.lanes = seq::Sequencer::defaultLanes();
            work = std::move (fresh);
            from = -1;
            return;
        }
        auto copy = ownCopy (p, uid);
        copy.bassSound.reset();
        if (uid < 0 && copy.lanes.empty()) copy.lanes = seq::Sequencer::defaultLanes();
        work = std::move (copy);
    }
}

void SliceLabProcessor::mirrorWorkLocked()
{
    auto& s = sequencer;
    if (s.drumWorkMode.load()) mirrorWork (s, s.drumWork, s.drumWorkFrom, drumsUid (s.drumWorkMachine.load()));
    if (s.trackWorkMode.load() && s.trackWorkUid.load() > 0) mirrorWork (s, s.trackWork, s.trackWorkFrom, s.trackWorkUid.load());
    if (s.bassWorkMode.load()) mirrorWork (s, s.bassWork, s.bassWorkFrom, 0);
}

void SliceLabProcessor::reloadTrackWorkLocked()
{
    auto& s = sequencer;
    if (s.trackWorkMode.load() && s.trackWorkUid.load() > 0) reloadWork (s, s.trackWork, s.trackWorkFrom, s.trackWorkUid.load());
}

void SliceLabProcessor::reloadDrumWorkLocked()
{
    auto& s = sequencer;
    if (s.drumWorkMode.load()) reloadWork (s, s.drumWork, s.drumWorkFrom, drumsUid (s.drumWorkMachine.load()));
}

void SliceLabProcessor::reloadBassWorkLocked()
{
    auto& s = sequencer;
    if (s.bassWorkMode.load()) reloadWork (s, s.bassWork, s.bassWorkFrom, 0);
}

int SliceLabProcessor::recordNewPattern (juce::String& error, seq::RecordingSource source)
{
    if (source.kind == seq::LaneKind::trackPad && trackIndexForUid (source.trackUid) < 0)
    {
        error = "Select a track before recording a pattern.";
        return -1;
    }
    drainRecordedHits();
    syncTrackWork();
    auto before = makeStateTree (true);   // Undo goes back to the pattern you were on
    if (const auto* work = sequencer.workPattern(); work != nullptr && ! seq::partsOf (*work).empty())
        startNewWorkPattern (false);
    const int target = startRecordingTake (error, source);
    if (target >= 0) takeHistoryStart = std::move (before);
    return target;
}

void SliceLabProcessor::startNewWorkPattern (bool recordHistory)
{
    editSequencer ([] (seq::Sequencer& s)
    {
        auto fresh = [] (seq::Pattern& w, std::atomic<int>& from)
        {
            seq::Pattern p;
            p.length = w.length;
            p.stepSize = w.stepSize;
            p.swing = w.swing;
            p.swingDivision = w.swingDivision;
            w = std::move (p);
            from = -1;   // before the mirror: the pattern it was keeps its steps
        };
        if (s.drumWorkMode.load())
        {
            fresh (s.drumWork, s.drumWorkFrom);
            s.drumWork.lanes = seq::Sequencer::defaultLanes();
        }
        else if (s.trackWorkMode.load()) fresh (s.trackWork, s.trackWorkFrom);
        else if (s.bassWorkMode.load()) fresh (s.bassWork, s.bassWorkFrom);
    }, recordHistory);
}

int SliceLabProcessor::pagePatternIndex() const noexcept
{
    const auto& s = sequencer;
    if (s.drumWorkMode.load()) return s.drumWorkFrom.load();
    if (s.bassWorkMode.load()) return s.bassWorkFrom.load();
    if (s.trackWorkMode.load()) return s.trackWorkFrom.load();
    return s.patternIndex (s.current.load());
}

bool SliceLabProcessor::editPagePattern (const std::function<void (seq::Sequencer&, int)>& fn)
{
    drainRecordedHits();
    const int index = pagePatternIndex();
    if (index < 0 || index >= sequencer.patternCount()) return false;
    editSequencer ([this, index, &fn] (seq::Sequencer& s)
    {
        fn (s, index);
        // the page's working copy takes the change (before it's copied back into the pattern)
        reloadDrumWorkLocked();
        reloadBassWorkLocked();
        reloadTrackWorkLocked();
    });
    return true;
}

int SliceLabProcessor::quantizePagePattern()
{
    int moved = -1;
    const int division = sequencer.quantizeDivision.load();
    editPagePattern ([&moved, division] (seq::Sequencer& s, int index) { moved = s.quantizePattern (index, division); });
    return moved;
}

bool SliceLabProcessor::deletePagePattern()
{
    return editPagePattern ([] (seq::Sequencer& s, int index) { s.deletePattern (index); });
}

void SliceLabProcessor::syncTrackWork()
{
    const int index = currentTrack.load();
    const int uid = index >= 0 && index < (int) tracks.size() ? tracks[(size_t) index]->uid : 0;
    if (uid == sequencer.trackWorkUid.load()) return;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        if (! syncTrackWorkLocked()) return;
    }
    ++seqVersion;
}

int SliceLabProcessor::captureTrackPattern (juce::String& error)
{
    drainRecordedHits();
    syncTrackWork();
    const int uid = sequencer.trackWorkUid.load();
    const auto parts = seq::partsOf (sequencer.trackWork);
    if (uid <= 0 || std::none_of (parts.begin(), parts.end(), [uid] (const seq::PatternPart& part)
                                  { return part.kind == seq::RowKind::track && part.trackUid == uid; }))
    {
        error = "Record or add pad steps before saving a track pattern.";
        return -1;
    }
    const int slot = sequencer.emptyPatternSlot();
    if (slot < 0)
    {
        error = "This set has the most patterns it can hold (" + juce::String (seq::kMaxPatterns) + "). Delete one first.";
        return -1;
    }
    editSequencer ([slot, uid] (seq::Sequencer& s)
    {
        auto copy = s.trackWork;
        std::erase_if (copy.lanes, [uid] (const seq::Lane& lane) { return lane.kind != seq::LaneKind::trackPad || lane.trackUid != uid; });
        copy.drumDraft = false;
        copy.cutoff.fill (-1);
        s.claim (slot) = std::move (copy);
        s.trackWorkFrom = slot;
        if (s.lastTake.load() == slot) s.lastTake = -1;
    });
    return slot;
}

bool SliceLabProcessor::loadTrackWork (int index)
{
    if (index < 0 || index >= sequencer.patternCount()) return false;
    bool loaded = false;
    editSequencer ([index, &loaded] (seq::Sequencer& s)
    {
        const int uid = s.trackWorkUid.load();
        if (uid <= 0) return;
        auto work = s.patterns[(size_t) index];
        std::erase_if (work.lanes, [uid] (const seq::Lane& lane) { return lane.kind != seq::LaneKind::trackPad || lane.trackUid != uid; });
        work.drumDraft = false;
        work.cutoff.fill (-1);
        s.trackWork = std::move (work);
        s.trackWorkFrom = index;
        loaded = true;
    });
    return loaded;
}

void SliceLabProcessor::clearTrackWork()
{
    editSequencer ([] (seq::Sequencer& s)
    {
        const auto& w = s.trackWork;
        seq::Pattern fresh;
        fresh.length = w.length;
        fresh.stepSize = w.stepSize;
        fresh.swing = w.swing;
        fresh.swingDivision = w.swingDivision;
        s.trackWork = std::move (fresh);
        // it stays the same pattern: Clear empties that pattern (Start new pattern makes a new one)
    });
}

void SliceLabProcessor::setTrackWorkMode (bool on)
{
    if (sequencer.trackWorkMode.load() == on) return;
    if (! on) drainRecordedHits();   // the last hits recorded go into its pattern slot before the page closes
    const juce::SpinLock::ScopedLockType lock (dataLock);
    if (sequencer.toolbarTarget() == 0 && sequencer.isInternalPlay() && sequencer.getTakeState() == seq::TakeState::idle && ! sequencer.playsSong())
        sequencer.setInternalPlay (false);
    if (! on && sequencer.getTakeState() != seq::TakeState::idle && sequencer.takePattern() == sequencer.trackWorkIndex())
        sequencer.stopTake();   // a take into the working pattern ends with the page
    syncTrackWorkLocked();
    sequencer.trackWorkMode = on;
    reloadTrackWorkLocked();   // as its pattern slot is now
    ++seqVersion;
}

bool SliceLabProcessor::syncDrumWorkLocked()
{
    // Each machine has its own working pattern: picking the other machine brings its beat
    // forward (a fresh one the first time), and the one you leave keeps its steps for later.
    if (! sequencer.selectDrumWork (drums.isHybrid() ? 1 : 0)) return false;
    reloadDrumWorkLocked();   // as its pattern is now
    if (sequencer.drumWorkMode.load()) matchDrumWorkToGridLoop();
    return true;
}

void SliceLabProcessor::syncDrumWorkMachine()
{
    if ((drums.isHybrid() ? 1 : 0) == sequencer.drumWorkMachine.load()) return;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        if (! syncDrumWorkLocked()) return;
    }
    ++seqVersion;
}

void SliceLabProcessor::matchDrumWorkToGridLoop()
{
    // With a Grid loop on, a new (still empty) drum pattern starts as long as the loop. A pattern
    // with steps is a real pattern, maybe on the Grid: its length is yours to change.
    const auto& song = sequencer.song;
    if (! song.loop || ! seq::partsOf (sequencer.drumWork).empty()) return;
    auto& work = sequencer.drumWork;
    const int bars = juce::jmax (1, song.loopEnd - song.loopStart + 1);
    resizeRepeating (work, juce::roundToInt (bars * seq::kBeatsPerBar / seq::stepBeats (work.stepSize)));
}

void SliceLabProcessor::holdErasePad (seq::LaneKind kind, int index, int uid)
{
    ErasePad pad { kind, kind == seq::LaneKind::bass ? 0 : index, uid, eraseChannel, eraseNote, -1 };
    queueErase (pad);
    if (pad.note < 0) return;   // a one-off (a drum name clicked on screen): just the step it landed on
    for (int i = 0; i < numErasePads; ++i)
        if (const auto& p = erasePads[(size_t) i]; p.channel == pad.channel && p.note == pad.note
                                                   && p.kind == pad.kind && p.index == pad.index && p.trackUid == pad.trackUid)
        {
            erasePads[(size_t) i] = pad;
            return;
        }
    if (numErasePads < (int) erasePads.size()) erasePads[(size_t) numErasePads++] = pad;
}

void SliceLabProcessor::releaseErasePad (int channel, int note)
{
    for (int i = numErasePads; --i >= 0;)   // every lane the note held (a channel several tracks listen on)
        if (erasePads[(size_t) i].channel == channel && erasePads[(size_t) i].note == note)
            erasePads[(size_t) i] = erasePads[(size_t) --numErasePads];
}

bool SliceLabProcessor::queueErase (ErasePad& pad)
{
    // only a pattern that is playing: on the Drums page its working pattern, else the pattern on its own
    const int workIndex = sequencer.workIndex();
    const bool work = workIndex >= 0;
    if (! sequencer.isRunning() || (sequencer.playsSong() && ! work)) return false;
    const int step = sequencer.getStep();
    if (step < 0 || step == pad.lastStep) return false;   // once a step
    const juce::AbstractFifo::ScopedWrite w (eraseFifo, 1);
    if (w.blockSize1 < 1) return false;
    pad.lastStep = step;
    eraseRequests[(size_t) w.startIndex1] = { pad.kind, pad.index, pad.trackUid,
                                              work ? workIndex : sequencer.current.load(), step };
    return true;
}

void SliceLabProcessor::setErase (bool held)
{
    if (held == eraseHeld.load()) return;
    if (held)
    {
        drainRecordedHits();
        drainErased();
        endEraseHistory();
        eraseHistoryStart = makeStateTree (true);
        eraseHeld.store (true);
    }
    else
    {
        eraseHeld.store (false);
        drainErased();
        endEraseHistory();
    }
}

void SliceLabProcessor::drainErased()
{
    const int n = eraseFifo.getNumReady();
    if (n <= 0) return;
    std::vector<seq::EraseRequest> got;
    {
        const juce::AbstractFifo::ScopedRead r (eraseFifo, n);
        for (int i = 0; i < r.blockSize1; ++i) got.push_back (eraseRequests[(size_t) (r.startIndex1 + i)]);
        for (int i = 0; i < r.blockSize2; ++i) got.push_back (eraseRequests[(size_t) (r.startIndex2 + i)]);
    }
    editSequencer ([&got] (seq::Sequencer& s) { for (const auto& e : got) s.eraseStep (e); }, false);
}

void SliceLabProcessor::endEraseHistory()
{
    if (! eraseHistoryStart.isValid()) return;
    auto after = makeStateTree (true);
    if (! eraseHistoryStart.getChildWithName ("SEQUENCER").isEquivalentTo (after.getChildWithName ("SEQUENCER")))
    {
        undoHistory.push_back ({ std::move (eraseHistoryStart), std::move (after), -1 });   // -1: no take
        redoHistory.clear();
        trimHistory();
        ++dataVersion;
    }
    eraseHistoryStart = juce::ValueTree{};
}

void SliceLabProcessor::drainRecordedHits()
{
    const int n = recFifo.getNumReady();
    if (n <= 0) return;
    std::vector<seq::RecordedHit> got;
    {
        const juce::AbstractFifo::ScopedRead r (recFifo, n);
        for (int i = 0; i < r.blockSize1; ++i) got.push_back (recHits[(size_t) (r.startIndex1 + i)]);
        for (int i = 0; i < r.blockSize2; ++i) got.push_back (recHits[(size_t) (r.startIndex2 + i)]);
    }
    editSequencer ([&got] (seq::Sequencer& s) { for (const auto& h : got) s.applyRecordedHit (h); }, false);
    if (takeHistoryStart.isValid())
    {
        auto after = makeStateTree (true);
        if (! takeHistoryStart.getChildWithName ("SEQUENCER").isEquivalentTo (after.getChildWithName ("SEQUENCER")))
        {
            undoHistory.push_back ({ std::move (takeHistoryStart), std::move (after), takeHistoryId });
            takeHistoryStart = juce::ValueTree{};
            redoHistory.clear();
            trimHistory();
            ++dataVersion;
        }
    }
    else
    {
        for (auto it = undoHistory.rbegin(); it != undoHistory.rend(); ++it)
            if (it->takeId == takeHistoryId)
            {
                // the whole sequencer as it is now (a working pattern's pass also changes its pattern slot)
                const auto dest = it->after.getChildWithName ("SEQUENCER");
                const int at = it->after.indexOf (dest);
                it->after.removeChild (at, nullptr);
                it->after.addChild (sequencer.toTree ([this] (int uid) { return trackIndexForUid (uid); }), at, nullptr);
                break;
            }
    }
}

void SliceLabProcessor::releaseSequencedBass (int note)
{
    // A key you are holding keeps its note sounding: a sequenced note of the same pitch ending
    // (or the note you are recording, played back) doesn't cut it short.
    if (note >= 0 && note < 128 && bassKeysDown[(size_t) note] > 0) return;
    bass.noteOff (note);
}

void SliceLabProcessor::fireSequencerEvent (const seq::Event& e)
{
    if (e.kind == seq::LaneKind::drum)
    {
        const bool played = e.playedVelocity >= 0.0f;
        // every drum pattern plays the knobs as they are, on its own machine (on the Grid, the
        // Drums row's machine; the Drums page's working pattern, the machine selected there)
        int machine = e.machine;
        if (machine < 0 && e.pattern >= 0 && e.pattern < sequencer.patternCount())
            machine = seq::drumMachineOf (sequencer.patterns[(size_t) e.pattern]);
        drums.trigger (e.index, e.accent || (played && e.playedVelocity >= 110.0f / 127.0f),
                       e.level * (played ? e.playedVelocity : 1.0f), nullptr, machine);
        return;
    }
    if (e.kind == seq::LaneKind::bass)
    {
        // a pending note-off for the same note would cut this one short: drop it
        for (auto& o : pendingOffs)
            if (o.used && o.source == kBassSource && o.note == e.note) o.used = false;
        // a saved pattern with a sound of its own plays it; everything else plays the knobs
        const BassSynth::Sound* sound = nullptr;
        if (e.pattern >= 0 && e.pattern < sequencer.patternCount())
            if (const auto& saved = sequencer.patterns[(size_t) e.pattern].bassSound) sound = &*saved;
        bass.useSound (sound);
        bass.noteOn (e.note, (e.playedVelocity >= 0.0f ? e.playedVelocity : e.accent ? 1.0f : 0.8f) * e.level);
        for (auto& o : pendingOffs)
            if (! o.used)
            {
                o = { sampleClock + e.offset + e.lengthSamples, kBassSource, e.note, true };
                break;
            }
        return;
    }
    int source = kEditorSource;
    if (e.kind == seq::LaneKind::trackPad)
    {
        source = trackIndexForUid (e.trackUid);
        if (source < 0) return;
    }
    else if (e.kind != seq::LaneKind::chop) return;

    const int note = 1000 + e.index;   // outside MIDI's range, so only the sequencer lets these go
    releaseVoices (source, note, kSeqChannel);
    startVoice (source, e.index, note, kSeqChannel, (e.playedVelocity >= 0.0f ? e.playedVelocity : e.accent ? 1.0f : 0.85f) * e.level);
    for (auto& o : pendingOffs)
        if (! o.used)
        {
            o = { sampleClock + e.offset + e.lengthSamples, source, note, true };
            break;
        }
}

int SliceLabProcessor::trackIndexForUid (int uid) const noexcept
{
    for (int i = 0; i < (int) tracks.size(); ++i)
        if (tracks[(size_t) i]->uid == uid) return i;
    return -1;
}

void SliceLabProcessor::setToolbarPlayback (int target, bool play)
{
    const juce::SpinLock::ScopedLockType lock (dataLock);
    if (play && (target == seq::Sequencer::toolbarGrid ? sequencer.song.empty() : trackIndexForUid (target) < 0))
        return;

    releaseToolbarNotes = true;
    if (play) sequencer.playFromToolbar (target);
    else      sequencer.stopFromToolbar (target);
}

void SliceLabProcessor::openPattern (int index, bool recallDrumKit)
{
    const HistoryEdit history (*this);
    juce::ignoreUnused (recallDrumKit);   // drum patterns play the knobs as they are
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        sequencer.current = sequencer.patternIndex (index);
    }
    ++seqVersion;
}

void SliceLabProcessor::auditionPattern (int index)
{
    const int previous = sequencer.current.load();
    const HistoryEdit history (*this);
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        sequencer.auditionAlongside (index, previous);
    }
    ++seqVersion;
}

void SliceLabProcessor::editSequencer (const std::function<void (seq::Sequencer&)>& fn, bool recordHistory)
{
    std::optional<HistoryEdit> history;
    if (recordHistory) history.emplace (*this);
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        syncDrumWorkLocked();
        syncTrackWorkLocked();
        fn (sequencer);
        mirrorWorkLocked();   // Tracks and Bass: what changed goes into the pattern slot
        std::vector<int> uids;
        for (const auto& t : tracks) uids.push_back (t->uid);
        sequencer.syncRows ([this] (int uid) { return trackIndexForUid (uid) >= 0; }, uids);
    }
    ++seqVersion;
}

//==============================================================================
juce::String SliceLabProcessor::getStemName (int stem) const
{
    if (stem == stemSampler)
    {
        const auto name = currentProgram >= 0 && currentProgram < (int) library.size() ? library[(size_t) currentProgram]->name : juce::String();
        return name.isNotEmpty() ? name : juce::String ("Sampler");
    }
    if (stem >= stemTrack0 && stem < stemTrack0 + kMaxTracks)
    {
        const int t = stem - stemTrack0;
        return t < (int) tracks.size() && tracks[(size_t) t]->name.isNotEmpty() ? tracks[(size_t) t]->name
                                                                               : "Track " + juce::String (t + 1);
    }
    if (stem == stemBass) return "Bass";
    if (stem == stemDrums) return "Drums Analog";
    if (stem == stemHybridDrums) return "Drums Hybrid";
    if (stem >= stemDrumVoice0 && stem < stemDrumVoice0 + DrumSynth::numVoices)
        return "Analog " + drums.nameOn (stem - stemDrumVoice0, 0);
    if (stem >= stemHybridVoice0 && stem < numStems)
        return "Hybrid " + drums.nameOn (stem - stemHybridVoice0, 1);
    if (stem == StemCapture::mixIndex) return "Full mix";
    return {};
}

void SliceLabProcessor::setStemTap (bool on, int maxBlock)
{
    if (on)
    {
        ensureStemBuffer (maxBlock);
        stemTapOn.store (true, std::memory_order_release);
        return;
    }
    stemTapOn.store (false, std::memory_order_release);
    if (channelHook.load() != nullptr) return;   // the hook still uses it
    juce::AudioBuffer<float> gone;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);   // waits out a block that's still using it
        std::swap (gone, stemBuf);
    }
}

void SliceLabProcessor::ensureStemBuffer (int maxBlock)
{
    const int size = juce::jmax (maxBlock, 8192);
    if (stemBuf.getNumSamples() >= size && hookDry.getNumSamples() >= size) return;
    juce::AudioBuffer<float> stemsNew (2 * numStems, size), dryNew (2, size);
    stemsNew.clear();
    dryNew.clear();
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);   // not while a block uses them
        std::swap (stemsNew, stemBuf);
        std::swap (dryNew, hookDry);
    }
}

void SliceLabProcessor::setChannelHook (ChannelHook* hook, int maxBlock)
{
    if (hook != nullptr) ensureStemBuffer (maxBlock);
    channelHook.store (hook, std::memory_order_release);
    const juce::SpinLock::ScopedLockType lock (dataLock);   // a block still using the old one finishes first
}

void SliceLabProcessor::runChannelHook (ChannelHook& hook, juce::AudioBuffer<float>& out, int numSamples, bool monoOut)
{
    if (numSamples > hookDry.getNumSamples()) return;
    float* outL = out.getWritePointer (0);
    float* outR = monoOut ? nullptr : out.getWritePointer (1);
    auto run = [&] (int stem, ChannelHook::Channel channel)
    {
        float* l = stemBuf.getWritePointer (2 * stem);
        float* r = stemBuf.getWritePointer (2 * stem + 1);
        float* dryL = hookDry.getWritePointer (0);
        float* dryR = hookDry.getWritePointer (1);
        juce::FloatVectorOperations::copy (dryL, l, numSamples);
        juce::FloatVectorOperations::copy (dryR, r, numSamples);
        if (! hook.process (channel, l, r, numSamples)) return;
        // the mix already has the dry sound: swap it for the processed one
        for (int i = 0; i < numSamples; ++i)
        {
            const float dl = l[i] - dryL[i], dr = r[i] - dryR[i];
            if (outR != nullptr) { outL[i] += dl; outR[i] += dr; }
            else outL[i] += 0.5f * (dl + dr);
        }
    };
    using Kind = ChannelHook::Kind;
    run (stemSampler, { Kind::chops, 0 });
    for (int t = 0; t < juce::jmin ((int) tracks.size(), kMaxTracks); ++t)
        run (stemTrack0 + t, { Kind::track, tracks[(size_t) t]->uid });
    run (stemBass, { Kind::bass, 0 });
    run (stemDrums, { Kind::drums, 0 });
    run (stemHybridDrums, { Kind::hybridDrums, 0 });
}

void SliceLabProcessor::setStemCapture (StemCapture* c)
{
    capture.store (c, std::memory_order_release);
    if (c == nullptr)
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);   // the audio thread is done with the old one
    }
}

void SliceLabProcessor::captureBlock (StemCapture& c, const juce::AudioBuffer<float>& mix, int numSamples, bool hostPlaying,
                                      double hostPpq, double barStartPpq, double beatsPerBar, double bpm)
{
    auto writeAll = [&c] (auto&& channelsFor, int n)
    {
        for (int k = 0; k <= numStems; ++k)
            if (auto* w = c.writers[(size_t) k].get())
            {
                const float* ch[2];
                channelsFor (k, ch);
                if (! w->write (ch, n)) c.overflow = true;
            }
    };

    int state = c.state.load (std::memory_order_relaxed);
    if (state == StemCapture::armed && hostPlaying)
    {
        // pad with silence back to the bar line, so every file starts on a bar
        int bar = 1;
        if (bpm > 0.0 && beatsPerBar > 0.0)
        {
            const double barPpq = barStartPpq >= 0.0 && barStartPpq <= hostPpq + 1.0e-6 ? barStartPpq
                                                                                       : std::floor (hostPpq / beatsPerBar) * beatsPerBar;
            bar = (int) std::floor (barPpq / beatsPerBar + 1.0e-6) + 1;
            c.padSamples = (int) std::lround ((hostPpq - barPpq) * 60.0 / bpm * hostRate);
        }
        c.startBar = bar;
        static const float zeros[1024] {};
        for (int left = c.padSamples; left > 0; left -= 1024)
            writeAll ([] (int, const float** ch) { ch[0] = ch[1] = zeros; }, juce::jmin (1024, left));
        c.state = state = StemCapture::recording;
    }
    if (state != StemCapture::recording) return;
    if (! hostPlaying)
    {
        c.state = StemCapture::finished;
        return;
    }
    const auto& st = stemBuf;
    writeAll ([&] (int k, const float** ch)
    {
        if (k == StemCapture::mixIndex)
        {
            ch[0] = mix.getReadPointer (0);
            ch[1] = mix.getReadPointer (juce::jmin (1, mix.getNumChannels() - 1));
        }
        else
        {
            ch[0] = st.getReadPointer (2 * k);
            ch[1] = st.getReadPointer (2 * k + 1);
        }
    }, numSamples);
    for (int k = 0; k <= numStems; ++k)
        if (c.writers[(size_t) k] != nullptr)
        {
            float pk = 0.0f;
            if (k == StemCapture::mixIndex)
                for (int ch = 0; ch < mix.getNumChannels(); ++ch) pk = juce::jmax (pk, mix.getMagnitude (ch, 0, numSamples));
            else
                pk = juce::jmax (st.getMagnitude (2 * k, 0, numSamples), st.getMagnitude (2 * k + 1, 0, numSamples));
            c.peak[(size_t) k] = juce::jmax (c.peak[(size_t) k], pk);
        }
    c.samples.fetch_add (numSamples, std::memory_order_relaxed);
}

std::unique_ptr<SliceLabProcessor> SliceLabProcessor::createRenderCopy()
{
    waitForRender (10000);   // the tempo / pitch render must not swap in while it's copied
    auto c = std::make_unique<SliceLabProcessor>();
    c->stopTimer();
    c->apvts.replaceState (apvts.copyState());
    c->data = data;
    c->tune = tune;
    if (rendered != nullptr) c->rendered = std::make_unique<juce::AudioBuffer<float>> (*rendered);
    c->renderedRatio = renderedRatio;
    c->library[0]->name = library[(size_t) currentProgram]->name;
    for (const auto& t : tracks) c->tracks.push_back (std::make_unique<slicelab::Track> (*t));
    c->nextTrackUid = nextTrackUid;
    c->rootNote = getRootNote();
    c->bassChannel = bassChannel.load();
    c->drumChannel = drumChannel.load();
    c->bassPresetName = bassPresetName;
    c->sequencer.patterns = sequencer.patterns;   // only the message thread writes them
    c->sequencer.song = sequencer.song;           // track uids are the same in the copy
    c->sequencer.songMode = sequencer.songMode.load();
    c->sequencer.current = sequencer.current.load();
    c->sequencer.probability = sequencer.probability.load();
    c->sequencer.flam = sequencer.flam.load();
    c->viewMode = 0;
    return c;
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

void SliceLabProcessor::uiTypingPad (int trackUid, int pad, bool down)
{
    const juce::AbstractFifo::ScopedWrite w (uiFifo, 1);
    if (w.blockSize1 > 0) uiEvents[(size_t) w.startIndex1] = { kEditorSource, pad, 0.9f, down, trackUid, true };
}

void SliceLabProcessor::handleUiEvents()
{
    const int n = uiFifo.getNumReady();
    const juce::AbstractFifo::ScopedRead r (uiFifo, n);
    auto handle = [this] (const UiEvent& e)
    {
        const bool forTrack = e.typing && e.trackUid > 0;
        const int source = forTrack ? trackIndexForUid (e.trackUid) : e.source;
        if (forTrack && source < 0) return;
        // Keep typing-key note-offs separate from mouse-held pads and independent of Low Key.
        const int channel = e.typing ? kSeqChannel + 1 : 0;
        const int note = e.typing ? e.index : getRootNote() + e.index;
        eraseChannel = channel;
        eraseNote = note;
        if (e.on)
        {
            startVoice (source, e.index, note, channel, e.velocity);
            if (source == kEditorSource) recordHit (seq::LaneKind::chop, e.index, 0, 0, false, e.velocity);
            else if (source >= 0 && source < (int) tracks.size())
                recordHit (seq::LaneKind::trackPad, e.index, tracks[(size_t) source]->uid, 0, false, e.velocity);
        }
        else
        {
            releaseVoices (source, note, channel);
            releaseErasePad (channel, note);
        }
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

const juce::AudioBuffer<float>* SliceLabProcessor::voiceAudio (const Voice& v) const noexcept
{
    if (v.source == kEditorSource && v.program >= 0)
    {
        // a note from a program that's no longer on screen, ringing out
        if (v.program >= (int) library.size()) return nullptr;
        const auto& slot = *library[(size_t) v.program];
        return slot.rendered != nullptr ? slot.rendered.get() : &slot.data.audio;
    }
    return sourceAudio (v.source);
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

    // Pads cut: a new hit stops the last sound (of the track, or of the Edit page's program), or that pad's last hit.
    {
        const auto cut = source != kEditorSource ? tracks[(size_t) source]->padsCut
                                                 : (Track::PadsCut) juce::jlimit (0, 2, chopSettings.padsCut);
        if (cut != Track::PadsCut::off)
            for (auto& v : voices)
                if (v.active && v.source == source && v.program < 0 && (cut == Track::PadsCut::anyPad || v.slice == idx))
                    v.choking = true;
    }

    // Mute groups: a new hit cuts off every other voice in the same group (e.g. open/closed hat).
    if (s.muteGroup > 0)
        for (auto& v : voices)
            if (v.active && v.source == source && v.program < 0 && v.muteGroup == s.muteGroup) v.choking = true;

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
    v.playDir = v.dir = v.reverse ? -1 : 1;

    const float velGain = 1.0f - s.velToLevel + s.velToLevel * velocity;
    const float g = juce::Decibels::decibelsToGain (s.gainDb) * velGain;
    const float angle = (s.pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
    v.gainL = g * std::cos (angle) * juce::MathConstants<float>::sqrt2;
    v.gainR = g * std::sin (angle) * juce::MathConstants<float>::sqrt2;

    const double msToSamples = hostRate * 0.001;
    v.env = s.attackMs > 0.0f ? 0.0f : 1.0f;
    v.envStage = s.attackMs > 0.0f ? 0 : 1;
    v.attackStep = s.attackMs > 0.0f ? (float) (1.0 / (s.attackMs * msToSamples)) : 1.0f;
    v.holdLeft = (int) (s.holdMs * msToSamples);
    v.sustainLevel = juce::jlimit (0.0f, 1.0f, s.sustain);
    v.decayStep = (float) ((1.0 - v.sustainLevel) / (juce::jmax (1.0f, s.envDecayMs) * msToSamples));
    v.releaseStep = (float) (1.0 / (juce::jmax (1.0f, s.decayMs) * msToSamples));
    v.tailSamples = (float) ((v.oneShot ? s.decayMs : 2.0f) * msToSamples);

    // filter coefficients (topology-preserving SVF)
    v.filterType = (int) s.filter;
    if (v.filterType != 0)
    {
        const double fc = juce::jlimit (20.0, hostRate * 0.45, (double) s.cutoffHz);
        const double gg = std::tan (juce::MathConstants<double>::pi * fc / hostRate);
        v.fK = juce::jmap (juce::jlimit (0.0f, 1.0f, s.resonance), 1.414f, 0.06f);
        v.fA1 = (float) (1.0 / (1.0 + gg * (gg + v.fK)));
        v.fA2 = (float) (gg * v.fA1);
        v.fA3 = (float) (gg * v.fA2);
    }

    // loop: only for Note on slices, so it stops when the key is let go
    if (s.loops() && ! v.oneShot)
    {
        const double off = juce::jlimit (0.0, (double) s.length(), (double) s.loopOffset) * scale;
        v.loopStart = v.start + off;   // the loop runs between the loop point and the slice end
        v.loopEnd   = (double) v.end;
        if (v.loopEnd - v.loopStart >= 32.0)
        {
            v.loopOn = true;
            v.loopMode = (int) s.loopMode;
            v.equalPower = s.xfadeEqualPower;
            const double span = v.loopEnd - v.loopStart;
            v.xfade = juce::jmin (span * 0.5, s.xfadeMs * 0.001 * src->sampleRate * scale);
            v.tailSamples = 0.0f;
        }
    }
    v.age = ++voiceCounter;

    triggerCounts[(size_t) ((source + 1) * kMaxSlices + idx)].fetch_add (1, std::memory_order_relaxed);
}

void SliceLabProcessor::renderVoices (juce::AudioBuffer<float>& out, int startSample, int numSamples, juce::AudioBuffer<float>* stems)
{
    float* outL = out.getWritePointer (0, startSample);
    float* outR = out.getNumChannels() > 1 ? out.getWritePointer (1, startSample) : nullptr;
    const float chokeStep = (float) (1.0 / (0.005 * hostRate));

    for (auto& v : voices)
    {
        if (! v.active) continue;

        float* stemL = nullptr;
        float* stemR = nullptr;
        if (stems != nullptr)
        {
            const int st = v.source == kEditorSource ? stemSampler : stemTrack0 + juce::jlimit (0, kMaxTracks - 1, v.source);
            stemL = stems->getWritePointer (2 * st, startSample);
            stemR = stems->getWritePointer (2 * st + 1, startSample);
        }

        const auto* src = voiceAudio (v);
        const int srcLen = src != nullptr ? src->getNumSamples() : 0;
        const int srcCh = src != nullptr ? src->getNumChannels() : 0;
        if (srcLen == 0 || srcCh == 0) { v.active = false; continue; }
        const float* srcL = src->getReadPointer (0);
        const float* srcR = src->getReadPointer (juce::jmin (1, srcCh - 1));

        const int lo = juce::jlimit (0, srcLen, v.start);
        const int hi = juce::jlimit (0, srcLen, v.end);

        for (int i = 0; i < numSamples; ++i)
        {
            if (v.loopOn)
            {
                const double span = v.loopEnd - v.loopStart;
                const bool bounceAtEnd   = v.loopMode == (int) LoopMode::alternating || (v.loopMode == (int) LoopMode::reverse && v.playDir > 0);
                const bool bounceAtStart = v.loopMode == (int) LoopMode::alternating || (v.loopMode == (int) LoopMode::reverse && v.playDir < 0);
                if (v.dir > 0 && v.pos >= v.loopEnd)
                {
                    if (bounceAtEnd) { v.pos = juce::jmax (v.loopStart, 2.0 * v.loopEnd - v.pos - 1.0); v.dir = -1; }
                    else v.pos -= span;
                }
                else if (v.dir < 0 && v.pos < v.loopStart)
                {
                    if (bounceAtStart) { v.pos = juce::jmin (v.loopEnd - 1.0, 2.0 * v.loopStart - v.pos); v.dir = 1; }
                    else v.pos += span;
                }
            }

            if (v.pos < lo || v.pos >= hi) { v.active = false; break; }

            // envelope: attack, hold, decay to sustain; release when the key goes up
            if (! v.released)
            {
                switch (v.envStage)
                {
                    case 0: v.env += v.attackStep; if (v.env >= 1.0f) { v.env = 1.0f; v.envStage = 1; } break;
                    case 1: if (--v.holdLeft <= 0) v.envStage = 2; break;
                    case 2: v.env -= v.decayStep; if (v.env <= v.sustainLevel) { v.env = v.sustainLevel; v.envStage = 3; } break;
                    default: break;
                }
            }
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
            float l = readHermite (srcL, srcLen, v.pos);
            float r = srcCh > 1 ? readHermite (srcR, srcLen, v.pos) : l;

            // crossfade across the loop seam: blend in the audio from the other side of the loop
            if (v.loopOn && v.xfade > 1.0)
            {
                const double span = v.loopEnd - v.loopStart;
                double t = -1.0, other = 0.0;
                const bool wrapsAtEnd = v.dir > 0 && ! (v.loopMode == (int) LoopMode::alternating || (v.loopMode == (int) LoopMode::reverse && v.playDir > 0));
                const bool wrapsAtStart = v.dir < 0 && ! (v.loopMode == (int) LoopMode::alternating || (v.loopMode == (int) LoopMode::reverse && v.playDir < 0));
                if (wrapsAtEnd && v.pos >= v.loopEnd - v.xfade)        { t = (v.pos - (v.loopEnd - v.xfade)) / v.xfade; other = v.pos - span; }
                else if (wrapsAtStart && v.pos < v.loopStart + v.xfade) { t = (v.loopStart + v.xfade - v.pos) / v.xfade; other = v.pos + span; }
                if (t >= 0.0 && other >= 0.0 && other < srcLen - 1)
                {
                    const float tf = (float) juce::jlimit (0.0, 1.0, t);
                    const float a = v.equalPower ? std::cos (tf * juce::MathConstants<float>::halfPi) : 1.0f - tf;
                    const float b = v.equalPower ? std::sin (tf * juce::MathConstants<float>::halfPi) : tf;
                    const float ol = readHermite (srcL, srcLen, other);
                    const float orr = srcCh > 1 ? readHermite (srcR, srcLen, other) : ol;
                    l = a * l + b * ol;
                    r = a * r + b * orr;
                }
            }

            if (v.filterType != 0)
            {
                float* io[2] = { &l, &r };
                for (int c = 0; c < 2; ++c)
                {
                    const float v0 = *io[c];
                    const float v3 = v0 - v.ic2[c];
                    const float v1 = v.fA1 * v.ic1[c] + v.fA2 * v3;
                    const float v2 = v.ic2[c] + v.fA2 * v.ic1[c] + v.fA3 * v3;
                    v.ic1[c] = 2.0f * v1 - v.ic1[c];
                    v.ic2[c] = 2.0f * v2 - v.ic2[c];
                    *io[c] = v.filterType == 1 ? v2 : v.filterType == 2 ? v0 - v.fK * v1 - v2 : v1;
                }
            }

            if (outR != nullptr)
            {
                outL[i] += l * v.gainL * g;
                outR[i] += r * v.gainR * g;
            }
            else
            {
                outL[i] += 0.5f * (l * v.gainL + r * v.gainR) * g;
            }
            if (stemL != nullptr)
            {
                stemL[i] += l * v.gainL * g;
                stemR[i] += r * v.gainR * g;
            }

            v.pos += v.dir > 0 ? v.inc : -v.inc;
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
    if (! audioChanged && data.historyAudio.isVoid()) data.historyAudio = newData.historyAudio;
    if (audioChanged || isRenderPending()) requestRender (true);

    selectedSlice = juce::jlimit (0, juce::jmax (0, (int) data.slices.size() - 1), selectedSlice);
    ++audioRevision;
    ++dataVersion;
    // newData (the old state) is freed here, outside the lock
}

namespace
{
    juce::ValueTree comparableHistory (const juce::ValueTree& tree)
    {
        auto copy = tree.createCopy();
        copy.removeProperty ("currentTrack", nullptr);
        copy.getChildWithName ("LIBRARY").removeProperty ("current", nullptr);
        auto sequence = copy.getChildWithName ("SEQUENCER");
        sequence.removeProperty ("current", nullptr);
        sequence.getChildWithName ("SONG").removeProperty ("songMode", nullptr);
        return copy;
    }
}

bool SliceLabProcessor::readTreeAudio (const juce::var& value, SampleData& sample)
{
    if (const auto* asset = dynamic_cast<const HistoryAudio*> (value.getObject()))
    {
        sample.audio = asset->buffer;
        sample.historyAudio = value;
        return true;
    }
    if (const auto* block = value.getBinaryData()) return decodeAudio (*block, sample);
    return false;
}

void SliceLabProcessor::addLearnedRootToHistory()
{
    if (historyDepth != 0 || restoringHistory) return;
    const int oldRoot = learnedPreviousRoot.exchange (-1);
    if (oldRoot < 0) return;
    auto after = makeStateTree (true);
    auto before = after.createCopy();
    before.setProperty ("rootNote", oldRoot, nullptr);
    undoHistory.push_back ({ std::move (before), std::move (after) });
    redoHistory.clear();
    trimHistory();
    ++dataVersion;
}

void SliceLabProcessor::beginHistoryEdit()
{
    if (historyDepth == 0 && ! restoringHistory)
    {
        addLearnedRootToHistory();
        historyStart = makeStateTree (true);
    }
    ++historyDepth;
}

void SliceLabProcessor::endHistoryEdit()
{
    if (historyDepth <= 0 || --historyDepth != 0 || restoringHistory || ! historyStart.isValid()) return;
    auto after = makeStateTree (true);
    if (! comparableHistory (historyStart).isEquivalentTo (comparableHistory (after)))
    {
        undoHistory.push_back ({ historyStart, std::move (after) });
        redoHistory.clear();
        trimHistory();
        ++dataVersion;
    }
    historyStart = juce::ValueTree{};
}

void SliceLabProcessor::finishHistoryEdit()
{
    if (historyDepth > 0)
    {
        historyDepth = 1;
        endHistoryEdit();
    }
}

void SliceLabProcessor::trimHistory()
{
    while (undoHistory.size() > kUndoLimit) undoHistory.pop_front();

    // Share untouched audio between entries and discard older edits if their audio grows too large.
    constexpr size_t budget = 768u * 1024u * 1024u;
    std::unordered_set<const HistoryAudio*> assets;
    size_t bytes = 0;
    auto account = [&] (auto&& self, const juce::ValueTree& tree) -> void
    {
        const auto value = tree.getProperty ("audio");
        if (const auto* audio = dynamic_cast<const HistoryAudio*> (value.getObject()); audio != nullptr && assets.insert (audio).second)
            bytes += (size_t) audio->buffer.getNumChannels() * (size_t) audio->buffer.getNumSamples() * sizeof (float);
        for (const auto& child : tree) self (self, child);
    };
    size_t keep = 0;
    for (auto it = undoHistory.rbegin(); it != undoHistory.rend(); ++it)
    {
        account (account, it->before);
        account (account, it->after);
        if (keep > 0 && bytes > budget) break;
        ++keep;
    }
    while (undoHistory.size() > keep) undoHistory.pop_front();
}

void SliceLabProcessor::applyHistoryState (const juce::ValueTree& target, const juce::ValueTree& counterpart)
{
    const juce::ScopedValueSetter<bool> restoring (restoringHistory, true);
    auto current = makeStateTree (true);
    auto result = current.createCopy();
    const auto type = apvts.state.getType();

    // Apply just the parameter values touched by this action. Leave ongoing host automation alone.
    auto params = result.getChildWithName (type);
    const auto otherParams = counterpart.getChildWithName (type);
    for (const auto& value : target.getChildWithName (type))
    {
        const auto id = value.getProperty ("id");
        const auto old = otherParams.getChildWithProperty ("id", id);
        auto dst = params.getChildWithProperty ("id", id);
        if (dst.isValid() && (! old.isValid() || value.getProperty ("value") != old.getProperty ("value")))
            dst.setProperty ("value", value.getProperty ("value"), nullptr);
    }

    for (const auto& child : target)
    {
        if (child.hasType (type)) continue;
        const auto other = counterpart.getChildWithName (child.getType());
        if (child.isEquivalentTo (other)) continue;
        const auto existing = result.getChildWithName (child.getType());
        result.removeChild (existing, nullptr);
        result.appendChild (child.createCopy(), nullptr);
    }
    for (const auto& prop : { "rootNote", "currentTrack" })
        if (target.getProperty (prop) != counterpart.getProperty (prop))
            result.setProperty (prop, target.getProperty (prop), nullptr);

    auto withoutParams = [type] (juce::ValueTree tree)
    {
        tree = tree.createCopy();
        tree.removeChild (tree.getChildWithName (type), nullptr);
        return tree;
    };
    if (withoutParams (current).isEquivalentTo (withoutParams (result)))
    {
        for (const auto& value : params)
        {
            const auto id = value.getProperty ("id");
            const auto previous = current.getChildWithName (type).getChildWithProperty ("id", id);
            if (value.getProperty ("value") == previous.getProperty ("value")) continue;
            if (auto* parameter = apvts.getParameter (id.toString()))
                parameter->setValueNotifyingHost (parameter->convertTo0to1 ((float) value.getProperty ("value")));
        }
        ++dataVersion;
        return;
    }

    auto captured = result.getChildWithName ("CAPTURED_TAKE");
    if (! captured.isEquivalentTo (current.getChildWithName ("CAPTURED_TAKE")))
    {
        const auto audio = captured.getProperty ("audio");
        const juce::SpinLock::ScopedLockType lock (recBufferLock);
        recState.store ((int) RecState::idle);
        capturedTakeAudio = audio;
        startRequested = false;
        stopRequested = false;
        markRequests = 0;
        int marks = 0;
        if (const auto* asset = dynamic_cast<const HistoryAudio*> (audio.getObject()))
        {
            recBuffer = asset->buffer;
            recRate = captured.getProperty ("rate", 44100.0);
            recLength = recBuffer.getNumSamples();
            for (const auto& marker : captured)
                if (marks < (int) recMarks.size())
                    recMarks[(size_t) marks++] = (int) marker.getProperty ("position", 0);
            numMarks = marks;
            recState.store ((int) RecState::done);
        }
        else
        {
            recLength = 0;
            numMarks = 0;
        }
    }
    restoreStateTree (result, true);
}

void SliceLabProcessor::undo()
{
    if (historyDepth != 0) return;
    drainRecordedHits();
    drainErased();
    endEraseHistory();
    // Undo while recording drums: what was recorded so far is one step, and recording carries on
    drainDrumRecording();
    const bool overdubbing = overdubHistoryStart.isValid();
    endDrumRecordingHistory();
    const struct RestartOverdub { SliceLabProcessor& p; bool on; ~RestartOverdub() { if (on && p.sequencer.isDrumOverdub()) p.overdubHistoryStart = p.makeStateTree (true); } } restartOverdub { *this, overdubbing };
    const struct RestartErase { SliceLabProcessor& p; ~RestartErase() { if (p.isErasing()) p.eraseHistoryStart = p.makeStateTree (true); } } restart { *this };
    addLearnedRootToHistory();
    if (undoHistory.empty()) return;
    auto entry = std::move (undoHistory.back());
    undoHistory.pop_back();
    const auto current = makeStateTree (true);
    applyHistoryState (entry.before, entry.after);
    redoHistory.push_back ({ makeStateTree (true), current });
}

void SliceLabProcessor::redo()
{
    if (historyDepth != 0) return;
    drainErased();
    endEraseHistory();
    const struct RestartErase { SliceLabProcessor& p; ~RestartErase() { if (p.isErasing()) p.eraseHistoryStart = p.makeStateTree (true); } } restart { *this };
    if (redoHistory.empty()) return;
    auto entry = std::move (redoHistory.back());
    redoHistory.pop_back();
    auto current = makeStateTree (true);
    applyHistoryState (entry.after, entry.before);
    undoHistory.push_back ({ std::move (current), makeStateTree (true) });
    trimHistory();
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
    const HistoryEdit history (*this);
    SampleData copy = data;
    copy.historyAudio = juce::var{};
    edit (copy);


    publish (std::move (copy), killVoices);
}

void SliceLabProcessor::setSliceParams (int index, const std::function<void (Slice&)>& fn)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) data.slices.size()) return;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        fn (data.slices[(size_t) index]);
    }
    ++dataVersion;
}

void SliceLabProcessor::setSelectedSlice (int i)
{
    selectedSlice = juce::jlimit (0, juce::jmax (0, (int) data.slices.size() - 1), i);
    ++dataVersion;
}

void SliceLabProcessor::chop (const ChopSettings& settings)
{
    const HistoryEdit history (*this);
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
    const HistoryEdit history (*this);
    SampleData d;
    if (! readSampleFile (file, d, error)) return false;
    installSample (std::move (d), file.getFileNameWithoutExtension());
    return true;
}

bool SliceLabProcessor::readSampleFile (const juce::File& file, SampleData& d, juce::String& error)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));
    if (reader == nullptr) { error = "Couldn't read " + file.getFileName(); return false; }

    if (reader->lengthInSamples > (juce::int64) (reader->sampleRate * kMaxLoadSeconds))
    { error = "File is longer than 20 minutes"; return false; }

    const int len = (int) reader->lengthInSamples;
    const int nCh = (int) juce::jmin (2u, reader->numChannels);
    if (len <= 0 || nCh <= 0) { error = "The file contains no audio"; return false; }
    d.audio.setSize (nCh, len);
    if (! reader->read (&d.audio, 0, len, 0, true, nCh > 1))
    {
        error = "Couldn't decode " + file.getFileName();
        return false;
    }
    d.sampleRate = reader->sampleRate;
    d.name = file.getFileName();
    // A new sample arrives already chopped the way the Chop tab is set (16 Regions by default),
    // so its slices show on the waveform straight away. Manual starts as one slice.
    auto b = computeChopBoundaries (d.audio, d.sampleRate, chopSettings);
    if ((int) b.size() > kMaxSlices - 1) b.resize ((size_t) kMaxSlices - 1);
    d.slices = slicesFromBoundaries (b, len);
    return true;
}

bool SliceLabProcessor::importCrateSample (const juce::File& folder, juce::String& error)
{
    const HistoryEdit history (*this);
    const auto manifest = folder.getChildFile ("sample.json");
    juce::var metadata;
    if (! manifest.existsAsFile() || manifest.getSize() > 16384
        || juce::JSON::parse (manifest.loadFileAsString(), metadata).failed()
        || ! metadata.isObject() || (int) metadata.getProperty ("version", 0) != 1)
    {
        error = "The transfer from Crate-Digger has invalid metadata";
        return false;
    }

    const auto title = metadata.getProperty ("title", {}).toString().trim().substring (0, 300);
    if (title.isEmpty())
    {
        error = "The Crate-Digger transfer is missing a sample name";
        return false;
    }
    SampleData sample;
    if (! readSampleFile (folder.getChildFile ("sample.wav"), sample, error)) return false;
    if (data.hasAudio() && addEmptyProgram() < 0)
    {
        error = "The program library is full. Make room before receiving the sample.";
        return false;
    }

    sample.name = title + ".wav";
    sample.sourceCredit = metadata.getProperty ("credit", {}).toString().substring (0, 3500);
    const auto key = parseNameHints (metadata.getProperty ("key", {}).toString() + ".wav").key;
    const double bpm = (double) metadata.getProperty ("bpm", 0.0);
    installSample (std::move (sample), title, bpm >= 20.0 && bpm <= 400.0 ? bpm : 0.0, key);
    return true;
}

void SliceLabProcessor::installSample (SampleData&& d, const juce::String& programName, double sourceBpm, KeyId sourceKey)
{
    if (d.slices.empty()) d.slices = slicesFromBoundaries ({}, d.numSamples());
    selectedSlice = 0;
    const auto name = d.name;
    {
        // key and tempo of the new sample; its pitch and tempo start where they are
        const auto hints = parseNameHints (name);
        tune = {};
        tune.preserveKey = true;
        tune.originalBpm = sourceBpm > 0.0 ? sourceBpm : hints.bpm > 0.0 ? hints.bpm : detectTempo (d.audio, d.sampleRate);
        tune.originalKey = sourceKey >= 0 ? sourceKey : hints.key >= 0 ? hints.key : detectKey (d.audio, d.sampleRate);
        tune.targetBpm = tune.originalBpm;
    }
    library[(size_t) currentProgram]->name = programName;
    publish (std::move (d), true);
}

int SliceLabProcessor::addProgramFromAudio (SampleData d, const juce::String& name)
{
    const HistoryEdit history (*this);
    if (! d.hasAudio()) return -1;
    if (data.hasAudio() && addEmptyProgram() < 0) return -1;
    if (d.name.isEmpty()) d.name = name + ".wav";
    installSample (std::move (d), name);
    return currentProgram;
}

bool SliceLabProcessor::trimToSlice (int index)
{
    const HistoryEdit history (*this);
    if (! data.hasAudio() || index < 0 || index >= (int) data.slices.size()) return false;
    const auto s = data.slices[(size_t) index];
    if (s.length() < 16 || (s.start == 0 && s.end >= data.numSamples())) return false;
    applyEdit ([s] (SampleData& d) { ops::crop (d, s.start, s.end); }, true);
    selectedSlice = 0;   // the trimmed slice now starts the sample
    ++dataVersion;
    return true;
}

int SliceLabProcessor::extractToNewProgram (int a, int b)
{
    const HistoryEdit history (*this);
    a = juce::jlimit (0, data.numSamples(), a);
    b = juce::jlimit (0, data.numSamples(), b);
    if (b - a < 16) return -1;
    SampleData d;
    d.sampleRate = data.sampleRate;
    d.audio.setSize (data.audio.getNumChannels(), b - a);
    for (int c = 0; c < data.audio.getNumChannels(); ++c) d.audio.copyFrom (c, 0, data.audio, c, a, b - a);
    // keep the chops that fall inside
    for (const auto& s : data.slices)
    {
        const int s0 = juce::jmax (a, s.start), s1 = juce::jmin (b, s.end);
        if (s1 - s0 < 16) continue;
        Slice n = s;
        n.start = s0 - a;
        n.end = s1 - a;
        d.slices.push_back (n);
    }
    sanitiseSlices (d.slices, d.numSamples());
    const auto base = library[(size_t) currentProgram]->name;
    return addProgramFromAudio (std::move (d), base + " extract");
}

int SliceLabProcessor::monoToNewProgram (int source)
{
    const HistoryEdit history (*this);
    if (! data.hasAudio() || data.audio.getNumChannels() < 2) return -1;
    const int n = data.numSamples();
    SampleData d;
    d.sampleRate = data.sampleRate;
    d.audio.setSize (1, n);
    if (source == 0 || source == 1)
        d.audio.copyFrom (0, 0, data.audio, source, 0, n);
    else
    {
        d.audio.clear();
        d.audio.addFrom (0, 0, data.audio, 0, 0, n, 0.5f);
        d.audio.addFrom (0, 0, data.audio, 1, 0, n, 0.5f);
    }
    d.slices = data.slices;
    const auto base = library[(size_t) currentProgram]->name;
    return addProgramFromAudio (std::move (d), base + (source == 0 ? " (L)" : source == 1 ? " (R)" : " (mono)"));
}

int SliceLabProcessor::slicesToPrograms()
{
    const HistoryEdit history (*this);
    if (! data.hasAudio()) return 0;
    const SampleData src = data;   // copy: adding programs switches what's on screen
    const auto base = library[(size_t) currentProgram]->name;
    const int startProgram = currentProgram;
    int made = 0, first = -1;
    for (int i = 0; i < (int) src.slices.size(); ++i)
    {
        const auto& s = src.slices[(size_t) i];
        if (s.length() < 16) continue;
        if ((int) library.size() >= kMaxLibraryPrograms) break;
        SampleData d;
        d.sampleRate = src.sampleRate;
        d.audio.setSize (src.audio.getNumChannels(), s.length());
        for (int c = 0; c < src.audio.getNumChannels(); ++c) d.audio.copyFrom (c, 0, src.audio, c, s.start, s.length());
        Slice whole = s;
        whole.start = 0;
        whole.end = s.length();
        whole.loopOffset = juce::jmin (whole.loopOffset, whole.end);
        d.slices.push_back (whole);
        // always a new program (never overwrite the source, even if it were empty)
        if (addEmptyProgram() < 0) break;
        d.name = base + " " + juce::String (i + 1) + ".wav";
        installSample (std::move (d), base + " " + juce::String (i + 1));
        if (first < 0) first = currentProgram;
        ++made;
    }
    if (first >= 0) selectProgram (first);
    else selectProgram (startProgram);
    return made;
}

//==============================================================================
bool SliceLabProcessor::hasSidechainInput() const
{
    for (int b = 0; b < getBusCount (true); ++b)
        if (auto* bus = getBus (true, b); bus != nullptr && bus->isEnabled() && bus->getNumberOfChannels() > 0) return true;
    return false;
}

void SliceLabProcessor::armRecording()
{
    const int st = recState.load();
    if (st == (int) RecState::armed || st == (int) RecState::recording) return;
    const HistoryEdit history (*this);
    capturedTakeAudio = juce::var{};
    const juce::SpinLock::ScopedLockType lock (recBufferLock);
    recState.store ((int) RecState::idle);   // the audio thread leaves the buffer alone while idle
    recRate = hostRate;
    const int cap = (int) (juce::jlimit (5, 300, sampler.maxSeconds) * recRate);
    if (recBuffer.getNumSamples() != cap || recBuffer.getNumChannels() != 2) recBuffer.setSize (2, cap, false, false, false);
    recLength.store (0);
    numMarks.store (0);
    markRequests.store (0);
    stopRequested.store (false);
    startRequested.store (false);
    recState.store ((int) RecState::armed);
}

void SliceLabProcessor::startRecording()
{
    if (recState.load() != (int) RecState::armed) armRecording();
    startRequested.store (true);
}

void SliceLabProcessor::stopRecording()
{
    const int st = recState.load();
    if (st == (int) RecState::recording) stopRequested.store (true);
    else if (st == (int) RecState::armed) recState.store ((int) RecState::idle);   // nothing recorded yet
}

void SliceLabProcessor::discardRecording()
{
    const HistoryEdit history (*this);
    capturedTakeAudio = juce::var{};
    const juce::SpinLock::ScopedLockType lock (recBufferLock);
    recState.store ((int) RecState::idle);
    recLength.store (0);
    numMarks.store (0);
}

std::vector<int> SliceLabProcessor::getRecMarks() const
{
    std::vector<int> marks;
    const int n = juce::jmin ((int) recMarks.size(), numMarks.load());
    for (int i = 0; i < n; ++i) marks.push_back (recMarks[(size_t) i].load());
    return marks;
}

int SliceLabProcessor::keepRecording (const juce::String& name)
{
    const HistoryEdit history (*this);
    if (recState.load() != (int) RecState::done) return -1;
    const int len = recLength.load();
    if (len < 16) { discardRecording(); return -1; }

    SampleData d;
    d.sampleRate = recRate;
    const int nCh = recordsMono() ? 1 : 2;
    d.audio.setSize (nCh, len);
    for (int c = 0; c < nCh; ++c) d.audio.copyFrom (c, 0, recBuffer, c, 0, len);
    d.slices = slicesFromBoundaries (getRecMarks(), len);
    const int idx = addProgramFromAudio (std::move (d), name);
    if (idx >= 0)
    {
        if (getRecMarks().size() > 0) chopSettings.mode = ChopMode::manual;   // keep the marks you dropped
        ++recordingCount;
        capturedTakeAudio = juce::var{};
        recState.store ((int) RecState::idle);
        recLength.store (0);
        numMarks.store (0);
        ++dataVersion;
    }
    return idx;
}

void SliceLabProcessor::recordBlock (const float* l, const float* r, int n)
{
    float peak = 0.0f;
    for (int i = 0; i < n; ++i) peak = juce::jmax (peak, std::abs (l[i]), std::abs (r[i]));
    if (peak > inputPeak.load (std::memory_order_relaxed)) inputPeak.store (peak, std::memory_order_relaxed);

    const juce::SpinLock::ScopedTryLockType lock (recBufferLock);
    if (! lock.isLocked()) return;
    int st = recState.load (std::memory_order_acquire);
    int from = 0;
    if (st == (int) RecState::armed)
    {
        if (startRequested.exchange (false)) from = 0;
        else
        {
            const float thr = juce::Decibels::decibelsToGain (sampler.thresholdDb);
            from = -1;
            for (int i = 0; i < n; ++i)
                if (std::abs (l[i]) >= thr || std::abs (r[i]) >= thr) { from = i; break; }
            if (from < 0) return;
        }
        recState.store ((int) RecState::recording, std::memory_order_release);
        st = (int) RecState::recording;
    }
    if (st != (int) RecState::recording) return;

    int len = recLength.load (std::memory_order_relaxed);
    for (int m = markRequests.exchange (0); m > 0; --m)
    {
        const int k = numMarks.load (std::memory_order_relaxed);
        if (k < (int) recMarks.size() && len > 0 && (k == 0 || recMarks[(size_t) k - 1].load() < len))
        {
            recMarks[(size_t) k].store (len);
            numMarks.store (k + 1, std::memory_order_release);
        }
    }

    const int cap = recBuffer.getNumSamples();
    const int count = juce::jmin (n - from, cap - len);
    if (count > 0)
    {
        float* dl = recBuffer.getWritePointer (0, len);
        float* dr = recBuffer.getWritePointer (1, len);
        for (int i = 0; i < count; ++i)
        {
            const float a = l[from + i], b = r[from + i];
            if (recordsMono()) dl[i] = dr[i] = 0.5f * (a + b);
            else { dl[i] = a; dr[i] = b; }
        }
        len += count;
        recLength.store (len, std::memory_order_release);
    }
    if (len >= cap || stopRequested.exchange (false))
        recState.store ((int) RecState::done, std::memory_order_release);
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
    const HistoryEdit history (*this);
    bpm = bpm <= 0.0 ? 0.0 : juce::jlimit (20.0, 400.0, bpm);
    // keep the same speed change (as a ratio) relative to the new original
    const double ratio = tune.originalBpm > 0.0 && tune.targetBpm > 0.0 ? tune.targetBpm / tune.originalBpm : 1.0;
    tune.originalBpm = bpm;
    tune.targetBpm = bpm > 0.0 ? juce::jlimit (getMinTargetBpm(), getMaxTargetBpm(), bpm * ratio) : 0.0;
    requestRender (false);
}

void SliceLabProcessor::setOriginalKey (KeyId key)
{
    const HistoryEdit history (*this);
    tune.originalKey = key >= 0 && key < 24 ? key : -1;
    ++dataVersion;
}

void SliceLabProcessor::setTargetBpm (double bpm)
{
    const HistoryEdit history (*this);
    if (tune.originalBpm <= 0.0) return;
    tune.targetBpm = juce::jlimit (getMinTargetBpm(), getMaxTargetBpm(), bpm);
    requestRender (false);
}

void SliceLabProcessor::setSemitones (int st)
{
    const HistoryEdit history (*this);
    tune.semitones = juce::jlimit (-kMaxSemitones, kMaxSemitones, st);
    requestRender (false);
}

void SliceLabProcessor::setPreserveKey (bool on)
{
    const HistoryEdit history (*this);
    if (tune.preserveKey == on) return;
    tune.preserveKey = on;
    requestRender (false);
}

void SliceLabProcessor::resetTune()
{
    const HistoryEdit history (*this);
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
    const HistoryEdit history (*this);
    rootNote.store (juce::jlimit (0, 127, note));
    ++dataVersion;
}

int SliceLabProcessor::nextFreeChannel() const
{
    for (int ch = kFirstTrackChannel; ch <= 16; ++ch)
    {
        bool used = false;
        for (const auto& t : tracks) used |= t->midiChannel == ch;
        if (! used) return ch;
    }
    return kFirstTrackChannel;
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
    const HistoryEdit history (*this);
    if ((int) tracks.size() >= kMaxTracks) { error = "You can have up to 16 tracks, one per MIDI channel"; return -1; }
    auto t = trackOfProgramOnScreen (error);
    if (t == nullptr) return -1;
    t->midiChannel = nextFreeChannel();
    addTrack (std::move (t));
    return currentTrack;
}

std::unique_ptr<Track> SliceLabProcessor::trackOfProgramOnScreen (juce::String& error) const
{
    if (! data.hasAudio()) { error = "Load and chop a sample first"; return nullptr; }
    if (data.slices.empty()) { error = "Chop the sample first"; return nullptr; }

    auto t = std::make_unique<Track>();
    t->sample = data;                                   // the track keeps its own copy of the audio
    if (isTuneActive())
    {
        // the track gets what you hear: the tempo / pitch is baked into its audio
        t->sample.historyAudio = juce::var{};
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
    t->padsCut = (Track::PadsCut) juce::jlimit (0, 2, chopSettings.padsCut);   // plays as it did on the Edit page
    t->assignChopsInOrder();
    return t;
}

void SliceLabProcessor::deleteTrack (int index)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) tracks.size()) return;
    std::unique_ptr<Track> removed;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        removed = std::move (tracks[(size_t) index]);
        if (sequencer.toolbarTarget() == removed->uid) sequencer.stopFromToolbar (removed->uid);
        if (const auto source = sequencer.getRecordingSource(); source && source->trackUid == removed->uid)
            sequencer.stopTake();
        tracks.erase (tracks.begin() + index);
        killAllVoices = true;   // track indices have shifted
    }
    currentTrack = juce::jlimit (0, juce::jmax (0, (int) tracks.size() - 1), currentTrack.load());
    selectedTrackPad = 0;   // the track now shown starts on its first pad
    ++dataVersion;
    editSequencer ([] (seq::Sequencer&) {});   // drops the track's row from the song
    // `removed` (and its audio) is freed here, outside the lock
}

void SliceLabProcessor::renameTrack (int index, const juce::String& name)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) tracks.size() || name.trim().isEmpty()) return;
    tracks[(size_t) index]->name = name.trim();   // the audio thread never reads names
    ++dataVersion;
}

void SliceLabProcessor::setTrackChannel (int index, int channel)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) index]->midiChannel = juce::jlimit (kFirstTrackChannel, 16, channel);
    ++dataVersion;
}

void SliceLabProcessor::setTrackPadsCut (int index, Track::PadsCut cut)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) index]->padsCut = cut;
    ++dataVersion;
}

void SliceLabProcessor::setEditorPadsCut (Track::PadsCut cut)
{
    const HistoryEdit history (*this);
    const juce::SpinLock::ScopedLockType lock (dataLock);
    chopSettings.padsCut = (int) cut;
    ++dataVersion;
}

void SliceLabProcessor::assignChopToPad (int track, int pad, int chop)
{
    const HistoryEdit history (*this);
    if (track < 0 || track >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) track]->assignChop (pad, chop);
    ++dataVersion;
}

void SliceLabProcessor::resetTrackPads (int track)
{
    const HistoryEdit history (*this);
    if (track < 0 || track >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) track]->assignChopsInOrder();
    ++dataVersion;
}

void SliceLabProcessor::setTrackPadParams (int track, int pad, const std::function<void (Slice&)>& fn)
{
    const HistoryEdit history (*this);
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

juce::ValueTree SliceLabProcessor::trackToTree (const Track& t, bool history) const
{
    juce::ValueTree tree ("TRACK");
    tree.setProperty ("name", t.name, nullptr);
    tree.setProperty ("channel", t.midiChannel, nullptr);
    tree.setProperty ("padsCut", (int) t.padsCut, nullptr);
    tree.setProperty ("sampleName", t.sample.name, nullptr);
    if (t.sample.sourceCredit.isNotEmpty()) tree.setProperty ("sourceCredit", t.sample.sourceCredit, nullptr);
    tree.setProperty ("sampleRate", t.sample.sampleRate, nullptr);

    if (history)
    {
        tree.setProperty ("audio", audioForHistory (t.sample), nullptr);
        tree.setProperty ("uid", t.uid, nullptr);
    }
    else
    {
        juce::MemoryBlock audioBlock;
        if (encodeAudio (t.sample, audioBlock)) tree.setProperty ("audio", juce::var (audioBlock), nullptr);
    }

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
    // older sets have no setting: they get the default, Any pad
    t->padsCut = (Track::PadsCut) juce::jlimit (0, 2, (int) tree.getProperty ("padsCut", (int) Track::PadsCut::anyPad));
    t->sample.name = tree.getProperty ("sampleName").toString();
    t->sample.sourceCredit = tree.getProperty ("sourceCredit").toString();
    t->sample.sampleRate = tree.getProperty ("sampleRate", 44100.0);

    readTreeAudio (tree.getProperty ("audio"), t->sample);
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
    const HistoryEdit history (*this);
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
// Pull from project
//==============================================================================
namespace
{
    // pullSource's numbers for the pages' working patterns (slots are 0..15)
    constexpr int kPullDrumWork = 100, kPullDrumWorkOther = 101, kPullBassWork = 102, kPullTrackWork = 103,
                  kPullTrackParked = 200;

    /** Same audio, chops and pads: a pulled track that sounds like one already here. */
    bool sameSound (const Track& a, const Track& b)
    {
        const auto& x = a.sample;
        const auto& y = b.sample;
        if (x.numSamples() != y.numSamples() || x.audio.getNumChannels() != y.audio.getNumChannels()
            || ! juce::exactlyEqual (x.sampleRate, y.sampleRate) || x.slices.size() != y.slices.size() || a.padChop != b.padChop)
            return false;
        for (int ch = 0; ch < x.audio.getNumChannels(); ++ch)
            if (std::memcmp (x.audio.getReadPointer (ch), y.audio.getReadPointer (ch), sizeof (float) * (size_t) x.numSamples()) != 0)
                return false;
        for (size_t i = 0; i < x.slices.size(); ++i)
            if (x.slices[i].start != y.slices[i].start || x.slices[i].end != y.slices[i].end) return false;
        for (size_t i = 0; i < a.pads.size() && i < b.pads.size(); ++i)
            if (a.padChop[i] >= 0 && ! sliceToTree (a.pads[i]).isEquivalentTo (sliceToTree (b.pads[i]))) return false;
        return true;
    }
}

const seq::Pattern* SliceLabProcessor::pullSource (int pattern, juce::String* name, int* machine) const
{
    const auto& sq = sequencer;
    const seq::Pattern* p = nullptr;
    juce::String n;
    int m = -1;
    if (pattern >= 0 && pattern < sq.patternCount()) { p = &sq.patterns[(size_t) pattern]; n = "Pattern " + juce::String (pattern + 1); }
    else if (pattern == kPullDrumWork)      { p = &sq.drumWork;      n = "Drums page"; m = sq.drumWorkMachine.load(); }
    else if (pattern == kPullDrumWorkOther) { p = &sq.drumWorkOther; n = "Drums page"; m = 1 - sq.drumWorkMachine.load(); }
    else if (pattern == kPullBassWork)      { p = &sq.bassWork;      n = "Bass page"; }
    else if (pattern == kPullTrackWork)     { p = &sq.trackWork;     n = "Tracks page"; }
    else if (const int i = pattern - kPullTrackParked; i >= 0 && i < (int) sq.trackWorkParked.size())
    {
        p = &sq.trackWorkParked[(size_t) i].pattern;
        n = "Tracks page";
    }
    if (p == nullptr) return nullptr;
    if (name != nullptr) *name = n;
    if (machine != nullptr) *machine = m >= 0 ? m : seq::drumMachineOf (*p);
    return p;
}

std::vector<SliceLabProcessor::PullablePart> SliceLabProcessor::pullableParts() const
{
    std::vector<int> sources;
    for (int i = 0; i < sequencer.patternCount(); ++i) sources.push_back (i);
    for (int w : { kPullDrumWork, kPullDrumWorkOther, kPullBassWork, kPullTrackWork }) sources.push_back (w);
    for (int i = 0; i < (int) sequencer.trackWorkParked.size(); ++i) sources.push_back (kPullTrackParked + i);

    const auto programName = currentProgram >= 0 && currentProgram < (int) library.size()
                                 ? library[(size_t) currentProgram]->name : juce::String();
    std::vector<PullablePart> parts;
    for (const int source : sources)
    {
        juce::String from;
        int machine = 0;
        const auto* p = pullSource (source, &from, &machine);
        if (p == nullptr) continue;
        for (const auto& part : seq::partsOf (*p))
        {
            PullablePart pp;
            pp.pattern = source;
            pp.kind = part.kind;
            pp.from = from;
            pp.hits = part.hits;
            const double beats = part.steps * seq::stepBeats (p->stepSize);
            pp.bars = juce::jmax (1, (int) std::ceil (beats / seq::kBeatsPerBar - 1.0e-9));
            switch (part.kind)
            {
                case seq::RowKind::drums:
                    pp.machine = machine;
                    pp.instrument = machine == 1 ? "Drums (Hybrid)" : "Drums (Analog)";
                    break;
                case seq::RowKind::bass:
                    pp.instrument = "Bass";
                    break;
                case seq::RowKind::chops:
                    if (! data.hasAudio() || data.slices.empty()) continue;   // nothing to play them with
                    pp.instrument = "Chops: " + (programName.isNotEmpty() ? programName : juce::String ("Program"));
                    break;
                case seq::RowKind::track:
                {
                    const int t = trackIndexForUid (part.trackUid);
                    if (t < 0) continue;
                    pp.trackUid = part.trackUid;
                    const auto& name = tracks[(size_t) t]->name;
                    pp.instrument = "Track: " + (name.isNotEmpty() ? name : "Track " + juce::String (t + 1));
                    break;
                }
            }
            parts.push_back (pp);
        }
    }
    return parts;
}

int SliceLabProcessor::pullPart (const SliceLabProcessor& source, const PullablePart& part, juce::String& error)
{
    int machine = 0;
    const auto* from = source.pullSource (part.pattern, nullptr, &machine);
    if (from == nullptr) { error = "That pattern isn't there any more"; return -1; }

    // just this instrument's lanes
    seq::Pattern p = *from;
    const seq::Instrument wanted { part.kind, part.kind == seq::RowKind::track ? part.trackUid : 0 };
    std::erase_if (p.lanes, [wanted] (const seq::Lane& l) { return seq::instrumentOf (l.kind, l.trackUid) != wanted; });
    p.drumDraft = false;
    if (part.kind == seq::RowKind::drums)
    {
        p.drumMachine = machine;   // on the same machine as there; it plays this set's knobs
    }
    else
    {
        p.cutoff.fill (-1);
        p.drumMachine = 0;
    }
    if (part.kind == seq::RowKind::bass)
    {
        if (! p.bassSound) p.bassSound = BassSynth::captureSound (source.apvts, source.bassPresetName);   // the sound it played there
    }
    else p.bassSound.reset();
    if (seq::partsOf (p).empty()) { error = "That part has no steps"; return -1; }

    const int slot = sequencer.emptyPatternSlot();
    if (slot < 0) { error = "This set has the most patterns it can hold (" + juce::String (seq::kMaxPatterns) + "). Delete one first."; return -1; }

    // a track or chops part brings the sound it plays
    std::unique_ptr<Track> sound;
    if (part.kind == seq::RowKind::track)
    {
        const int t = source.trackIndexForUid (part.trackUid);
        if (t < 0) { error = "That track isn't there any more"; return -1; }
        sound = std::make_unique<Track> (*source.tracks[(size_t) t]);
        sound->sample.historyAudio = juce::var{};
    }
    else if (part.kind == seq::RowKind::chops)
    {
        sound = source.trackOfProgramOnScreen (error);
        if (sound == nullptr) return -1;
    }

    const HistoryEdit history (*this);
    int uid = 0;
    if (sound != nullptr)
    {
        for (const auto& t : tracks)
            if (sameSound (*t, *sound)) { uid = t->uid; break; }
        if (uid == 0)
        {
            if ((int) tracks.size() >= kMaxTracks) { error = "You can have up to 16 tracks, one per MIDI channel"; return -1; }
            sound->midiChannel = nextFreeChannel();
            const int shown = currentTrack.load(), pad = selectedTrackPad;
            addTrack (std::move (sound));
            uid = tracks.back()->uid;
            if (tracks.size() > 1) { currentTrack = shown; selectedTrackPad = pad; }   // the Tracks page stays as it was
        }
        for (auto& l : p.lanes)   // chops become the new track's pads: chop n is pad n
        {
            l.kind = seq::LaneKind::trackPad;
            l.trackUid = uid;
        }
    }

    const auto rowKind = uid != 0 ? seq::RowKind::track : part.kind;
    editSequencer ([&p, slot] (seq::Sequencer& s) { s.claim (slot) = std::move (p); }, false);
    // the row is there now: the block goes after the last one on it
    editSequencer ([slot, rowKind, uid] (seq::Sequencer& s)
    {
        const auto& pat = s.patterns[(size_t) slot];
        for (auto& row : s.song.rows)
        {
            const bool mine = rowKind == seq::RowKind::drums ? row.kind == seq::RowKind::drums && row.machine == seq::drumMachineOf (pat)
                                                             : row.sameAs (rowKind, uid);
            if (! mine) continue;
            int start = 0;
            for (const auto& b : row.blocks) start = juce::jmax (start, b.end());
            const int bars = seq::patternBars (pat);
            if (start + bars <= seq::kMaxSongBars) row.blocks.push_back ({ slot, start, bars });
            break;
        }
    }, false);
    return slot;
}

int SliceLabProcessor::trackOfSampleOnScreen (juce::String& error)
{
    auto sound = trackOfProgramOnScreen (error);
    if (sound == nullptr) return -1;
    for (int t = 0; t < (int) tracks.size(); ++t)
        if (sameSound (*tracks[(size_t) t], *sound)) return t;
    const HistoryEdit history (*this);
    if ((int) tracks.size() >= kMaxTracks) { error = "You can have up to 16 tracks, one per MIDI channel"; return -1; }
    sound->midiChannel = nextFreeChannel();
    addTrack (std::move (sound));
    return currentTrack;
}

void SliceLabProcessor::chopsToTrack()
{
    bool any = false;
    for (const auto& p : sequencer.patterns)
        for (const auto& l : p.lanes) any = any || l.kind == seq::LaneKind::chop;
    if (! any || (int) tracks.size() >= kMaxTracks) return;
    juce::String error;
    auto sound = trackOfProgramOnScreen (error);
    if (sound == nullptr) return;
    sound->midiChannel = nextFreeChannel();
    const int shown = currentTrack.load(), pad = selectedTrackPad;
    addTrack (std::move (sound));
    const int uid = tracks.back()->uid;
    if (tracks.size() > 1) { currentTrack = shown; selectedTrackPad = pad; }   // the Tracks page stays as it was
    editSequencer ([uid] (seq::Sequencer& s)
    {
        for (auto& p : s.patterns)
            for (auto& l : p.lanes)
                if (l.kind == seq::LaneKind::chop) { l.kind = seq::LaneKind::trackPad; l.trackUid = uid; }   // chop n is pad n
        for (auto& row : s.song.rows)
            if (row.kind == seq::RowKind::chops) { row.kind = seq::RowKind::track; row.trackUid = uid; }   // same place, same blocks
    }, false);
    syncTrackWork();
}

//==============================================================================
// Sample library
//==============================================================================
SliceLabProcessor::ProgramInfo SliceLabProcessor::getProgramInfo (int index) const
{
    ProgramInfo info;
    if (index < 0 || index >= (int) library.size()) return info;
    const auto& slot = *library[(size_t) index];
    const bool live = index == currentProgram;
    const auto& d = live ? data : slot.data;
    const auto& t = live ? tune : slot.tune;
    info.name = slot.name;
    info.key = t.originalKey;
    info.bpm = t.originalBpm;
    info.hasAudio = d.hasAudio();
    info.chops = d.hasAudio() ? (int) d.slices.size() : 0;
    info.seconds = d.hasAudio() ? d.numSamples() / d.sampleRate : 0.0;
    return info;
}

void SliceLabProcessor::timerCallback()
{
    addLearnedRootToHistory();
    applyPendingProgramChange();
    syncDrumWorkMachine();
    syncTrackWork();
    drainRecordedHits();
    drainErased();
    if (stemRecording != nullptr && stemRecording->getState() == StemCapture::finished)
    {
        stemRecordingResult = std::make_unique<stems::Result> (stemRecording->finish());
        stemRecording.reset();
        ++stemRecordingResults;
    }
}

void SliceLabProcessor::applyPendingProgramChange()
{
    const int p = pendingProgramChange.exchange (-1, std::memory_order_relaxed);
    if (p >= 0 && p < (int) library.size()) selectProgram (p);
}

void SliceLabProcessor::selectProgram (int index)
{
    if (index < 0 || index >= (int) library.size() || index == currentProgram) return;
    switchProgram (index);
}

void SliceLabProcessor::switchProgram (int index)
{
    auto& out = *library[(size_t) currentProgram];
    auto& in = *library[(size_t) index];
    const bool wasRendering = isRenderPending();
    const int gen = ++renderGen;   // a render still running for the old program is dropped

    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        // notes from the program we leave keep playing from its stored copy; notes from the one
        // we come back to play from the live fields again
        for (auto& v : voices)
        {
            if (! v.active || v.source != kEditorSource) continue;
            if (v.program < 0) v.program = currentProgram;
            else if (v.program == index) v.program = -1;
        }
        out.data = std::move (data);
        data = std::move (in.data);
        in.data = SampleData{};
        out.rendered = std::move (rendered);
        rendered = std::move (in.rendered);
        out.renderedRatio = renderedRatio;
        renderedRatio = rendered != nullptr ? in.renderedRatio : 1.0;
        renderDone = gen;
        currentProgram = index;
    }

    out.tune = tune;
    tune = in.tune;
    out.chop = chopSettings;
    chopSettings = in.chop;
    out.selectedSlice = selectedSlice;
    selectedSlice = juce::jlimit (0, juce::jmax (0, (int) data.slices.size() - 1), in.selectedSlice);
    out.renderStale = wasRendering;
    out.encoded.reset();             // it may have been edited since it was last saved

    if (in.renderStale || (isTuneActive() && rendered == nullptr))
    {
        in.renderStale = false;
        requestRender (false);
    }
    ++programSwitches;
    ++audioRevision;
    ++dataVersion;
}

int SliceLabProcessor::addEmptyProgram()
{
    const HistoryEdit history (*this);
    if ((int) library.size() >= kMaxLibraryPrograms) return -1;
    auto slot = std::make_unique<ProgramSlot>();
    slot->name = "Program " + juce::String (library.size() + 1);
    slot->chop = chopSettings;   // new programs start with the chop settings you're using
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        library.push_back (std::move (slot));
    }
    switchProgram ((int) library.size() - 1);
    return currentProgram;
}

int SliceLabProcessor::addProgramsFromFiles (const juce::Array<juce::File>& files, juce::StringArray& errors)
{
    const HistoryEdit history (*this);
    int loaded = 0, firstAdded = -1;
    for (const auto& f : files)
    {
        const bool useCurrent = ! data.hasAudio() && loaded == 0;
        const int before = currentProgram;
        if (! useCurrent && addEmptyProgram() < 0)
        {
            errors.add ("The library is full (" + juce::String (kMaxLibraryPrograms) + " programs)");
            break;
        }
        juce::String error;
        if (loadFile (f, error))
        {
            if (firstAdded < 0) firstAdded = currentProgram;
            ++loaded;
        }
        else
        {
            errors.add (error.isNotEmpty() ? error : "Couldn't load " + f.getFileName());
            if (! useCurrent)
            {
                deleteProgram (currentProgram);
                if (before < (int) library.size()) selectProgram (before);
            }
        }
    }
    if (firstAdded >= 0) selectProgram (firstAdded);
    return loaded;
}

int SliceLabProcessor::duplicateProgram (int index)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) library.size() || (int) library.size() >= kMaxLibraryPrograms) return -1;
    const auto& src = *library[(size_t) index];
    const bool live = index == currentProgram;
    auto copy = std::make_unique<ProgramSlot>();
    copy->name = src.name + " copy";
    copy->data = live ? data : src.data;
    copy->tune = live ? tune : src.tune;
    copy->chop = live ? chopSettings : src.chop;
    copy->selectedSlice = live ? selectedSlice : src.selectedSlice;
    const bool pending = live ? isRenderPending() : src.renderStale;
    const auto* r = live ? rendered.get() : src.rendered.get();
    if (r != nullptr && ! pending)
    {
        copy->rendered = std::make_unique<juce::AudioBuffer<float>> (*r);
        copy->renderedRatio = live ? renderedRatio : src.renderedRatio;
    }
    else
    {
        copy->renderStale = pending;
    }

    const int at = index + 1;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        for (auto& v : voices)
            if (v.active && v.program >= at) ++v.program;
        library.insert (library.begin() + at, std::move (copy));
        if (currentProgram >= at) ++currentProgram;
    }
    switchProgram (at);
    return at;
}

void SliceLabProcessor::clearCurrentProgram()
{
    library[(size_t) currentProgram]->name = "Program " + juce::String (currentProgram + 1);
    tune = {};
    selectedSlice = 0;
    ++programSwitches;
    publish (SampleData{}, true);
    requestRender (true);
}

void SliceLabProcessor::deleteProgram (int index)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) library.size()) return;
    if (library.size() == 1) { clearCurrentProgram(); return; }
    if (index == currentProgram) switchProgram (index > 0 ? index - 1 : index + 1);

    std::unique_ptr<ProgramSlot> dead;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        for (auto& v : voices)
        {
            if (! v.active || v.source != kEditorSource) continue;
            if (v.program == index) v.active = false;
            else if (v.program > index) --v.program;
        }
        dead = std::move (library[(size_t) index]);
        library.erase (library.begin() + index);
        if (currentProgram > index) --currentProgram;
    }
    ++dataVersion;
    // `dead` is freed here, outside the lock
}

void SliceLabProcessor::renameProgram (int index, const juce::String& name)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) library.size()) return;
    const auto n = name.trim();
    if (n.isNotEmpty()) library[(size_t) index]->name = n.substring (0, 64);
    ++dataVersion;
}

juce::ValueTree SliceLabProcessor::tuneToTree (const Tune& t)
{
    juce::ValueTree tree ("TUNE");
    tree.setProperty ("originalBpm", t.originalBpm, nullptr);
    tree.setProperty ("originalKey", t.originalKey, nullptr);
    tree.setProperty ("targetBpm", t.targetBpm, nullptr);
    tree.setProperty ("semitones", t.semitones, nullptr);
    tree.setProperty ("preserveKey", t.preserveKey, nullptr);
    return tree;
}

SliceLabProcessor::Tune SliceLabProcessor::tuneFromTree (const juce::ValueTree& tt)
{
    Tune t;
    if (! tt.isValid()) return t;
    t.originalBpm = tt.getProperty ("originalBpm", 0.0);
    t.originalKey = juce::jlimit (-1, 23, (int) tt.getProperty ("originalKey", -1));
    t.targetBpm = tt.getProperty ("targetBpm", t.originalBpm);
    t.semitones = juce::jlimit (-kMaxSemitones, kMaxSemitones, (int) tt.getProperty ("semitones", 0));
    t.preserveKey = tt.getProperty ("preserveKey", true);
    return t;
}

juce::ValueTree SliceLabProcessor::chopToTree (const ChopSettings& c)
{
    juce::ValueTree tree ("CHOP");
    tree.setProperty ("mode", (int) c.mode, nullptr);
    tree.setProperty ("sensitivity", c.sensitivity, nullptr);
    tree.setProperty ("minSliceMs", c.minSliceMs, nullptr);
    tree.setProperty ("regions", c.regions, nullptr);
    tree.setProperty ("bpm", c.bpm, nullptr);
    tree.setProperty ("beatsPerSlice", c.beatsPerSlice, nullptr);
    tree.setProperty ("snap", c.snapToZero, nullptr);
    tree.setProperty ("padsCut", c.padsCut, nullptr);
    return tree;
}

ChopSettings SliceLabProcessor::chopFromTree (const juce::ValueTree& c)
{
    ChopSettings s;
    if (! c.isValid()) return s;
    s.mode          = (ChopMode) (int) c.getProperty ("mode", (int) ChopMode::regions);
    s.sensitivity   = c.getProperty ("sensitivity", 50.0f);
    s.minSliceMs    = c.getProperty ("minSliceMs", 60.0f);
    s.regions       = c.getProperty ("regions", 16);
    s.bpm           = c.getProperty ("bpm", 90.0);
    s.beatsPerSlice = c.getProperty ("beatsPerSlice", 1.0);
    s.snapToZero    = c.getProperty ("snap", true);
    s.padsCut       = juce::jlimit (0, 2, (int) c.getProperty ("padsCut", 2));
    return s;
}

juce::ValueTree SliceLabProcessor::programToTree (const juce::String& name, const SampleData& d, const Tune& t,
                                                  const ChopSettings& c, int selected, juce::MemoryBlock* audioCache, bool history) const
{
    juce::ValueTree tree ("PROGRAM");
    tree.setProperty ("name", name, nullptr);
    tree.setProperty ("sampleName", d.name, nullptr);
    if (d.sourceCredit.isNotEmpty()) tree.setProperty ("sourceCredit", d.sourceCredit, nullptr);
    tree.setProperty ("sampleRate", d.sampleRate, nullptr);
    tree.setProperty ("selected", selected, nullptr);
    tree.appendChild (tuneToTree (t), nullptr);
    tree.appendChild (chopToTree (c), nullptr);
    juce::ValueTree slicesTree ("SLICES");
    for (const auto& s : d.slices) slicesTree.appendChild (sliceToTree (s), nullptr);
    tree.appendChild (slicesTree, nullptr);

    if (history)
        tree.setProperty ("audio", audioForHistory (d), nullptr);
    else if (d.hasAudio())
    {
        juce::MemoryBlock local;
        auto& block = audioCache != nullptr ? *audioCache : local;
        if (block.getSize() > 0 || encodeAudio (d, block))
            tree.setProperty ("audio", juce::var (block), nullptr);
    }
    return tree;
}

std::unique_ptr<SliceLabProcessor::ProgramSlot> SliceLabProcessor::programFromTree (const juce::ValueTree& tree)
{
    if (! tree.hasType ("PROGRAM")) return nullptr;
    auto slot = std::make_unique<ProgramSlot>();
    slot->name = tree.getProperty ("name", "Program").toString();
    slot->data.name = tree.getProperty ("sampleName").toString();
    slot->data.sourceCredit = tree.getProperty ("sourceCredit").toString();
    slot->data.sampleRate = tree.getProperty ("sampleRate", 44100.0);
    const auto audio = tree.getProperty ("audio");
    if (readTreeAudio (audio, slot->data))
        if (const auto* block = audio.getBinaryData()) slot->encoded = *block;
    for (const auto& st : tree.getChildWithName ("SLICES"))
        slot->data.slices.push_back (sliceFromTree (st));
    sanitiseSlices (slot->data.slices, slot->data.numSamples());
    slot->tune = tuneFromTree (tree.getChildWithName ("TUNE"));
    slot->chop = chopFromTree (tree.getChildWithName ("CHOP"));
    slot->selectedSlice = tree.getProperty ("selected", 0);
    // a tempo / pitch change is rendered again when the program is first shown
    slot->renderStale = slot->data.hasAudio()
                        && (slot->tune.semitones != 0
                            || (slot->tune.originalBpm > 0.0 && std::abs (slot->tune.targetBpm - slot->tune.originalBpm) > 1.0e-6));
    return slot;
}

bool SliceLabProcessor::saveLibraryToFile (const juce::File& file, juce::String& error)
{
    juce::ValueTree root ("SLICELAB_LIBRARY");
    root.setProperty ("version", 1, nullptr);
    for (int i = 0; i < (int) library.size(); ++i)
    {
        auto& slot = *library[(size_t) i];
        if (i == currentProgram)
            root.appendChild (programToTree (slot.name, data, tune, chopSettings, selectedSlice, nullptr), nullptr);
        else
            root.appendChild (programToTree (slot.name, slot.data, slot.tune, slot.chop, slot.selectedSlice, &slot.encoded), nullptr);
    }

    juce::TemporaryFile temp (file);
    {
        juce::FileOutputStream out (temp.getFile());
        if (out.failedToOpen()) { error = "Couldn't write " + file.getFileName(); return false; }
        root.writeToStream (out);
    }
    if (! temp.overwriteTargetFileWithTemporary()) { error = "Couldn't write " + file.getFileName(); return false; }
    return true;
}

int SliceLabProcessor::loadLibraryFromFile (const juce::File& file, juce::String& error)
{
    const HistoryEdit history (*this);
    juce::FileInputStream in (file);
    if (in.failedToOpen()) { error = "Couldn't open " + file.getFileName(); return 0; }
    const auto root = juce::ValueTree::readFromStream (in);
    if (! root.hasType ("SLICELAB_LIBRARY")) { error = file.getFileName() + " isn't a SliceLab library"; return 0; }

    std::vector<std::unique_ptr<ProgramSlot>> loaded;
    for (const auto& pt : root)
        if (auto slot = programFromTree (pt)) loaded.push_back (std::move (slot));
    if (loaded.empty()) { error = file.getFileName() + " has no programs"; return 0; }

    // an empty program on screen is replaced by the first one loaded
    const bool replaceEmpty = ! data.hasAudio();
    const int room = kMaxLibraryPrograms - (int) library.size() + (replaceEmpty ? 1 : 0);
    if ((int) loaded.size() > room)
    {
        error = "Only " + juce::String (juce::jmax (0, room)) + " of " + juce::String (loaded.size())
                + " programs fit (the library holds " + juce::String (kMaxLibraryPrograms) + ")";
        loaded.resize ((size_t) juce::jmax (0, room));
    }
    if (loaded.empty()) return 0;

    const int count = (int) loaded.size();
    const int first = (int) library.size();
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        for (auto& sl : loaded) library.push_back (std::move (sl));
    }
    const int emptyIndex = currentProgram;
    switchProgram (first);
    if (replaceEmpty) deleteProgram (emptyIndex);
    return count;
}

//==============================================================================
void SliceLabProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::MemoryOutputStream mos (destData, false);
    makeStateTree (false).writeToStream (mos);
}

juce::ValueTree SliceLabProcessor::makeStateTree (bool history)
{
    juce::ValueTree root ("SLICELAB");
    root.setProperty ("version", 2, nullptr);
    root.appendChild (apvts.copyState(), nullptr);

    if (! history)
    {
        // The program on screen keeps the original set format.
        root.setProperty ("name", data.name, nullptr);
        if (data.sourceCredit.isNotEmpty()) root.setProperty ("sourceCredit", data.sourceCredit, nullptr);
        root.setProperty ("sampleRate", data.sampleRate, nullptr);
        root.setProperty ("selected", selectedSlice, nullptr);
        root.setProperty ("padBank", padBank.load(), nullptr);
        root.appendChild (tuneToTree (tune), nullptr);
        root.setProperty ("viewMode", viewMode.load(), nullptr);
    }
    root.setProperty ("rootNote", getRootNote(), nullptr);
    {
        juce::ValueTree bt ("BASS");
        bt.setProperty ("channel", bassChannel.load(), nullptr);
        bt.setProperty ("preset", bassPresetName, nullptr);
        root.appendChild (bt, nullptr);
    }
    {
        juce::ValueTree dt ("DRUMS");
        dt.setProperty ("channel", drumChannel.load(), nullptr);
        root.appendChild (dt, nullptr);
    }
    auto seqState = sequencer.toTree ([this] (int uid) { return trackIndexForUid (uid); });
    root.appendChild (seqState, nullptr);
    {
        juce::ValueTree sm ("SAMPLER");
        sm.setProperty ("source", (int) sampler.source, nullptr);
        sm.setProperty ("mono", sampler.mono, nullptr);
        sm.setProperty ("threshold", sampler.thresholdDb, nullptr);
        sm.setProperty ("maxSeconds", sampler.maxSeconds, nullptr);
        sm.setProperty ("slice", sampler.sliceMethod, nullptr);
        sm.setProperty ("inFirst", sampler.inputFirst, nullptr);
        sm.setProperty ("inPair", sampler.inputPair, nullptr);
        sm.setProperty ("tempo", ownTempo.load(), nullptr);
        sm.setProperty ("tempoChosen", ownTempoChosen.load(), nullptr);
        root.appendChild (sm, nullptr);
    }
    root.setProperty ("currentTrack", currentTrack.load(), nullptr);
    if (! history) root.setProperty ("selectedTrackPad", selectedTrackPad, nullptr);

    juce::ValueTree tracksTree ("TRACKS");
    for (const auto& t : tracks) tracksTree.appendChild (trackToTree (*t, history), nullptr);
    root.appendChild (tracksTree, nullptr);
    if (! history)
    {
        root.appendChild (chopToTree (chopSettings), nullptr);

        juce::ValueTree slicesTree ("SLICES");
        for (const auto& s : data.slices) slicesTree.appendChild (sliceToTree (s), nullptr);
        root.appendChild (slicesTree, nullptr);

        if (data.hasAudio())
        {
            juce::MemoryBlock audioBlock;
            if (encodeAudio (data, audioBlock))
                root.setProperty ("audio", juce::var (audioBlock), nullptr);
        }
    }

    // the whole library; the program on screen is a placeholder (its contents are above)
    juce::ValueTree lib ("LIBRARY");
    lib.setProperty ("current", currentProgram, nullptr);
    for (int i = 0; i < (int) library.size(); ++i)
    {
        auto& slot = *library[(size_t) i];
        if (history)
        {
            const bool active = i == currentProgram;
            lib.appendChild (programToTree (slot.name, active ? data : slot.data, active ? tune : slot.tune,
                                           active ? chopSettings : slot.chop, 0, nullptr, true), nullptr);
        }
        else if (i == currentProgram)
        {
            juce::ValueTree placeholder ("PROGRAM");
            placeholder.setProperty ("name", slot.name, nullptr);
            placeholder.setProperty ("live", true, nullptr);
            lib.appendChild (placeholder, nullptr);
        }
        else
        {
            lib.appendChild (programToTree (slot.name, slot.data, slot.tune, slot.chop, slot.selectedSlice, &slot.encoded), nullptr);
        }
    }
    root.appendChild (lib, nullptr);
    if (! history) root.appendChild (exportPrefs.createCopy(), nullptr);
    if (auto* hook = channelHook.load(); hook != nullptr && ! history)
        hook->writeState (root);
    else
    {
        juce::ValueTree recordingTree ("CAPTURED_TAKE");
        const int length = recLength.load();
        if (getRecState() == RecState::done && length > 0)
        {
            if (capturedTakeAudio.isVoid())
            {
                juce::AudioBuffer<float> captured (2, length);
                for (int channel = 0; channel < 2; ++channel)
                    captured.copyFrom (channel, 0, recBuffer, channel, 0, length);
                capturedTakeAudio = juce::var (new HistoryAudio (captured));
            }
            recordingTree.setProperty ("audio", capturedTakeAudio, nullptr);
            recordingTree.setProperty ("rate", recRate, nullptr);
            for (const int mark : getRecMarks())
            {
                juce::ValueTree item ("MARK");
                item.setProperty ("position", mark, nullptr);
                recordingTree.appendChild (item, nullptr);
            }
        }
        root.appendChild (recordingTree, nullptr);
    }
    return root;
}

void SliceLabProcessor::setStateInformation (const void* bytes, int sizeInBytes)
{
    const auto root = juce::ValueTree::readFromData (bytes, (size_t) sizeInBytes);
    if (! root.hasType ("SLICELAB")) return;
    historyStart = juce::ValueTree{};
    takeHistoryStart = juce::ValueTree{};
    learnedPreviousRoot = -1;
    undoHistory.clear();
    redoHistory.clear();
    restoreStateTree (root, false);
}

void SliceLabProcessor::restoreStateTree (const juce::ValueTree& root, bool history)
{
    const auto params = root.getChildWithName (apvts.state.getType());
    if (params.isValid() && ! params.isEquivalentTo (apvts.copyState())) apvts.replaceState (params.createCopy());

    const auto libraryTree = root.getChildWithName ("LIBRARY");
    const int programIndex = (int) libraryTree.getProperty ("current", 0);
    const auto sampleTree = history ? libraryTree.getChild (programIndex) : root;

    chopSettings = chopFromTree (sampleTree.getChildWithName ("CHOP"));
    if (! history) padBank = juce::jlimit (0, 7, (int) root.getProperty ("padBank", 0));
    rootNote.store (juce::jlimit (0, 127, (int) root.getProperty ("rootNote", 36)));
    tune = tuneFromTree (sampleTree.getChildWithName ("TUNE"));

    SampleData d;
    d.name = sampleTree.getProperty (history ? "sampleName" : "name").toString();
    d.sourceCredit = sampleTree.getProperty ("sourceCredit").toString();
    d.sampleRate = sampleTree.getProperty ("sampleRate", 44100.0);
    readTreeAudio (sampleTree.getProperty ("audio"), d);

    for (const auto& st : sampleTree.getChildWithName ("SLICES"))
        d.slices.push_back (sliceFromTree (st));
    sanitiseSlices (d.slices, d.numSamples());
    if (! history || currentProgram != programIndex)
        selectedSlice = sampleTree.getProperty ("selected", 0);

    std::vector<std::unique_ptr<Track>> loaded;
    for (const auto& tt : root.getChildWithName ("TRACKS"))
        if (auto t = trackFromTree (tt))
        {
            t->uid = history ? (int) tt.getProperty ("uid", 0) : nextTrackUid++;
            loaded.push_back (std::move (t));
        }

    // channel 1 now plays what's on screen: tracks saved on it move to the first free channel
    for (auto& t : loaded)
        if (t->midiChannel < kFirstTrackChannel)
        {
            int free = kFirstTrackChannel;
            for (int ch = kFirstTrackChannel; ch <= 16; ++ch)
            {
                bool used = false;
                for (const auto& o : loaded) used |= o->midiChannel == ch;
                if (! used) { free = ch; break; }
            }
            t->midiChannel = free;
        }

    // library (sets saved before it existed have just the one program)
    std::vector<std::unique_ptr<ProgramSlot>> lib;
    int current = 0;
    if (const auto lt = root.getChildWithName ("LIBRARY"); lt.isValid())
    {
        for (const auto& pt : lt)
        {
            if (lib.size() >= (size_t) kMaxLibraryPrograms) break;
            if (history ? lib.size() == (size_t) programIndex : (bool) pt.getProperty ("live", false))
            {
                current = (int) lib.size();
                auto slot = std::make_unique<ProgramSlot>();
                slot->name = pt.getProperty ("name", "Program").toString();
                lib.push_back (std::move (slot));
            }
            else if (auto slot = programFromTree (pt))
            {
                lib.push_back (std::move (slot));
            }
        }
    }
    if (lib.empty() || current >= (int) lib.size())
    {
        lib.clear();
        auto slot = std::make_unique<ProgramSlot>();
        slot->name = d.name.isNotEmpty() ? juce::File::createFileWithoutCheckingPath ("/" + d.name).getFileNameWithoutExtension()
                                         : juce::String ("Program 1");
        lib.push_back (std::move (slot));
        current = 0;
    }

    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        for (auto& v : voices) v.active = false;   // nothing may play from the old library
        std::swap (tracks, loaded);
        std::swap (library, lib);
        currentProgram = current;
    }
    ++programSwitches;
    loaded.clear();
    lib.clear();
    if (! history)
    {
        viewMode = juce::jlimit (0, kLastPage, (int) root.getProperty ("viewMode", 0));
        if (viewMode.load() == kPatternsPage) viewMode = kSeqPage;   // there's no Patterns page any more
    }
    drumChannel = juce::jlimit (0, 16, (int) root.getChildWithName ("DRUMS").getProperty ("channel", 10));
    if (const auto ex = root.getChildWithName ("EXPORT"); ex.isValid()) exportPrefs = ex.createCopy();
    const auto currentSequence = sequencer.toTree ([this] (int uid) { return trackIndexForUid (uid); });
    if (! history || ! currentSequence.isEquivalentTo (root.getChildWithName ("SEQUENCER")))
        editSequencer ([this, &root, history] (seq::Sequencer& sq)
    {
        sq.fromTree (root.getChildWithName ("SEQUENCER"), [this] (int index)
        {
            return index >= 0 && index < (int) tracks.size() ? tracks[(size_t) index]->uid : 0;
        });
        if (! history) sq.splitLegacyPatterns();
    }, false);
    syncDrumWorkMachine();   // the loaded set's machine's working pattern in front
    if (auto bt = root.getChildWithName ("BASS"); bt.isValid())
    {
        bassChannel = juce::jlimit (0, 16, (int) bt.getProperty ("channel", 16));
        bassPresetName = bt.getProperty ("preset", "Init Bass").toString();
    }
    if (auto sm = root.getChildWithName ("SAMPLER"); sm.isValid())
    {
        sampler.source = (int) sm.getProperty ("source", 0) == 1 ? RecSource::resample : RecSource::sidechain;
        sampler.mono = sm.getProperty ("mono", false);
        sampler.thresholdDb = juce::jlimit (-60.0f, 0.0f, (float) sm.getProperty ("threshold", -30.0f));
        sampler.maxSeconds = juce::jlimit (5, 300, (int) sm.getProperty ("maxSeconds", 60));
        sampler.sliceMethod = sm.getProperty ("slice", true);
        sampler.inputFirst = juce::jlimit (0, kMaxStandaloneInputs - 1, (int) sm.getProperty ("inFirst", 0));
        sampler.inputPair = sm.getProperty ("inPair", true);
        setOwnTempo ((double) sm.getProperty ("tempo", 120.0));
        ownTempoChosen = standaloneApp || (bool) sm.getProperty ("tempoChosen", false);
    }
    currentTrack = juce::jlimit (0, juce::jmax (0, (int) tracks.size() - 1), (int) root.getProperty ("currentTrack", 0));
    syncTrackWork();   // the selected track's working pattern in front
    if (! history) selectedTrackPad = 0; // a set opens with the first pad selected

    publish (std::move (d), true);
    if (history) requestRender (true);
    if (! history) chopsToTrack();
    if (auto* hook = channelHook.load(); hook != nullptr && ! history)
        hook->readState (root);
}
