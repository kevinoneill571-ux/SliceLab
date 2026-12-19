#include "PluginProcessor.h"
#include "StemExport.h"
#include "SampleOps.h"
#include "ProcessorDetail.h"
#include <cstring>
#include <cmath>
#include <unordered_set>

using namespace slicelab;
using namespace slicelab::processor_detail;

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

}

//==============================================================================
namespace
{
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
    bass2.attach (apvts);
    bassOctaveParam = apvts.getRawParameterValue ("bass_octave");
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
    bass2.prepare (sampleRate);
    bass2Running = false;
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
    auto& counted = audioPub.counters;   // 2.2b: this callback's account of itself (publishAudioState)
    ++counted.callbacks;
    captureTriedNow = captureMissedNow = false;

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

    const auto generation = inputGeneration.load();
    if (generation != deferredGeneration)
    {
        counted.deferredReleasesDiscarded += counted.deferredReleasesWaiting;
        counted.deferredReleasesWaiting = 0;
        if (deferredPanic) ++counted.deferredPanicsDiscarded;
        deferredOffs = {};
        hasDeferredOffs = deferredPanic = false;
        deferredGeneration = generation;
    }
    const juce::SpinLock::ScopedTryLockType lock (dataLock);
    if (! lock.isLocked())
    {
        // Keep releases only. Do not allocate, wait or replay late note-ons.
        // (2.2b: and count what happened. Nothing the data lock protects is read here.)
        ++counted.dataLockMisses;
        counted.missedSamples += (uint64_t) numSamples;
        counted.missRunSamples += (uint64_t) numSamples;
        if (counted.missRun < std::numeric_limits<uint32_t>::max()) ++counted.missRun;
        counted.longestMissRun = juce::jmax (counted.longestMissRun, counted.missRun);
        for (const auto event : midi)
        {
            if (event.numBytes != 3) continue;
            const auto m = event.getMessage();
            if (m.isNoteOff() && juce::isPositiveAndBelow (m.getNoteNumber(), 128))
            {
                auto& waiting = deferredOffs[(size_t) (m.getChannel() - 1)][(size_t) m.getNoteNumber()];
                if (! waiting) { ++counted.deferredReleasesKept; ++counted.deferredReleasesWaiting; }
                waiting = true;
                hasDeferredOffs = true;
            }
            else if (m.isAllNotesOff() || m.isAllSoundOff())
            {
                if (! deferredPanic) ++counted.deferredPanicsKept;
                deferredPanic = true;
            }
            else if (m.isNoteOn()) ++counted.lostNoteOns;
        }
        publishAudioState (false, numSamples, false, 0.0, generation);
        return;
    }
    ++counted.ran;
    audioPub.sequencer.missedBefore = counted.missRun;
    audioPub.sequencer.missedSamplesBefore = counted.missRunSamples;
    counted.missRun = 0;
    counted.missRunSamples = 0;

    if (releaseToolbarNotes.exchange (false))
    {
        // Release only sequenced notes. Live MIDI and pads played by hand keep their own gates.
        for (auto& voice : voices)
            if (voice.active && voice.channel == kSeqChannel) voice.choking = true;
        for (auto& off : pendingOffs)
            if (off.used)
            {
                if (off.source == kBassSource || off.source == kBass2Source) releaseSequencedBass (off.note, off.source == kBass2Source ? 1 : 0);
                off.used = false;
            }
        clickLeft = 0;
    }

    if (chokeEditorVoices.exchange (false))
        for (auto& v : voices)
            if (v.active && v.source == kEditorSource && v.program < 0) v.choking = true;   // tempo render swapped in

    double hostBpm = 120.0, hostPpq = 0.0, barStartPpq = -1.0, beatsPerBar = 4.0;
    bool hostPlaying = false, gotBpm = false;
    // a host's play head (a DAW, or an offline render's clock), not the standalone app's own:
    // the app plays by its own clock unless told otherwise (usePlayHeadAsClock)
    if (auto* ph = getPlayHead(); ph != nullptr && (! standaloneApp || playHeadIsClock))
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
    for (auto* b : { &bass, &bass2 })
    {
        b->setTempo (playBpm);
        b->setSongPosition (hostPpq, hostPlaying);
    }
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
            if (bass2Running) bass2.render (bl, br, n);   // the same Bass stem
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
                if (bass2Running) bass2.render (outL + start + done, scratch, m);
            }
        }
        else
        {
            bass.render (outL + start, outR + start, n);
            if (bass2Running) bass2.render (outL + start, outR + start, n);
        }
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
    if (hasDeferredOffs)
    {
        for (size_t ch = 0; ch < deferredOffs.size(); ++ch)
            for (size_t key = 0; key < deferredOffs[ch].size(); ++key)
                if (std::exchange (deferredOffs[ch][key], false))
                {
                    handleMidi (juce::MidiMessage::noteOff ((int) ch + 1, (int) key));
                    ++counted.deferredReleasesApplied;
                }
        hasDeferredOffs = false;
        counted.deferredReleasesWaiting = 0;
    }
    if (std::exchange (deferredPanic, false))
    {
        handleMidi (juce::MidiMessage::allNotesOff (1));
        ++counted.deferredPanicsApplied;
    }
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
                if (o.source == kBassSource || o.source == kBass2Source) releaseSequencedBass (o.note, o.source == kBass2Source ? 1 : 0);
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
    bass2NoteShown.store (bass2Running ? bass2.getCurrentNote() : -1, std::memory_order_relaxed);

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
    publishAudioState (true, numSamples, hostPlaying, playBpm, generation);
}

// Audio thread, once on each way out of processBlock (2.2b). With `ran` false the data lock is
// not held: only this thread's own counters and the sampler's atomics are read, and the
// sequencer part stays as the last callback that ran left it. No lock, no allocation, no wait:
// a few loads, and one copy and one atomic exchange in the mailbox.
void SliceLabProcessor::publishAudioState (bool ran, int numSamples, bool hostPlaying, double bpm, unsigned generation) noexcept
{
    auto& a = audioPub;
    a.ran = ran;
    a.blockSamples = numSamples;
    if (ran)
    {
        a.sequencerAsOf = a.counters.callbacks;
        auto& s = a.sequencer;
        s.blockStartBeat = sequencer.beatAt (0);
        s.bpm = bpm;
        s.projectGeneration = (uint32_t) generation;
        s.step = sequencer.getStep();
        s.takeState = (int32_t) sequencer.getTakeState();
        s.takePattern = sequencer.takePattern();
        const auto source = sequencer.getRecordingSource();
        s.takeSourceKind = source ? (int32_t) source->kind : -1;
        s.takeSourceUid = source ? source->trackUid : 0;
        s.running = sequencer.isRunning();
        s.hostDriven = sequencer.isHostDriven();
        s.hostPlaying = hostPlaying;
        s.playsSong = sequencer.playsSong();
        s.recordFlag = sequencer.recording.load (std::memory_order_relaxed);
        s.drumOverdub = sequencer.isDrumOverdub();
    }
    a.captureState = recState.load (std::memory_order_relaxed);
    a.captureLength = recLength.load (std::memory_order_relaxed);
    a.captureTried = captureTriedNow;
    a.captureLockMissed = captureMissedNow;
    a.counters.queueDrops = droppedRecordedInput.load (std::memory_order_relaxed);
    audioStateBox.publish (a);
}

// Message thread: the mailbox's one reader. True if a newer state arrived.
bool SliceLabProcessor::refreshAudioSeen() noexcept
{
    return audioStateBox.read (audioSeen);
}

slicelab::TransportSnapshot SliceLabProcessor::transportSnapshot() noexcept
{
    slicelab::TransportSnapshot snapshot;
    refreshAudioSeen();
    snapshot.audio = audioSeen;
    // new to the caller: newer than the last snapshot handed out (the timer's own reads don't use it up)
    snapshot.fresh = audioSeen.callback() != audioSeenAtSnapshot;
    audioSeenAtSnapshot = audioSeen.callback();
    snapshot.published = audioSeen.callback() != 0;
    snapshot.ticksUnchanged = audioTicksUnchanged;
    return snapshot;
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
                    {
                        if (const juce::AbstractFifo::ScopedWrite w (overdubFifo, 1); w.blockSize1 > 0)
                            overdubHits[(size_t) w.startIndex1] = { v, step, m.getVelocity() >= 110, sequencer.drumWorkMachine.load() };
                        else droppedRecordedInput.fetch_add (1, std::memory_order_relaxed);
                    }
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
        bass2.allNotesOff();
        for (auto& c : bassMap) c.fill (0);
        bassKeysDown.fill (0);
    }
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
    c->usePlayHeadAsClock (true);   // the render drives it, in the standalone app as in a DAW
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
    pushUndo ({ std::move (before), std::move (after) });
    trimHistory();
    ++dataVersion;
}

void SliceLabProcessor::beginHistoryEdit (std::optional<juce::String> parameter)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (historyDepth == 0 && ! restoringHistory)
    {
        addLearnedRootToHistory();
        gestureParameter = std::move (parameter);
        historyStart = makeStateTree (true);
    }
    ++historyDepth;
}

void SliceLabProcessor::excludeAutomation (const juce::ValueTree& after)
{
    if (! gestureParameter) return;
    const auto type = apvts.state.getType();
    const auto before = historyStart.getChildWithName (type);
    auto baseline = after.getChildWithName (type).createCopy();
    if (gestureParameter->isNotEmpty())
    {
        auto owned = baseline.getChildWithProperty ("id", *gestureParameter);
        const auto old = before.getChildWithProperty ("id", *gestureParameter);
        if (owned.isValid() && old.isValid()) owned.setProperty ("value", old.getProperty ("value"), nullptr);
    }
    const int at = historyStart.indexOf (before);
    historyStart.removeChild (at, nullptr);
    historyStart.addChild (baseline, at, nullptr);
}

void SliceLabProcessor::endHistoryEdit()
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (historyDepth <= 0 || --historyDepth != 0 || restoringHistory || ! historyStart.isValid()) return;
    auto after = makeStateTree (true);
    excludeAutomation (after);
    if (! comparableHistory (historyStart).isEquivalentTo (comparableHistory (after)))
    {
        pushUndo ({ historyStart, std::move (after) });
        trimHistory();
        ++dataVersion;
    }
    historyStart = juce::ValueTree{};
}

void SliceLabProcessor::closeOpenEdit()
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (historyDepth == 0 || restoringHistory || ! historyStart.isValid()) return;
    auto now = makeStateTree (true);
    excludeAutomation (now);
    if (! comparableHistory (historyStart).isEquivalentTo (comparableHistory (now)))
    {
        pushUndo ({ historyStart, now });
        trimHistory();
        ++dataVersion;
    }
    // ValueTree copies share their children. Rebasing the next part of the drag must never
    // mutate the committed step or an open recording pass based on that step.
    historyStart = now.createCopy();
}

juce::ValueTree SliceLabProcessor::recordedBefore (const juce::ValueTree& start, const juce::ValueTree& after)
{
    auto before = after.createCopy();
    const auto patterns = before.getChildWithName ("SEQUENCER");
    const int at = before.indexOf (patterns);
    before.removeChild (patterns, nullptr);
    before.addChild (start.getChildWithName ("SEQUENCER").createCopy(), at, nullptr);
    return before;
}

void SliceLabProcessor::splitOpenHistoryEdit()
{
    if (historyDepth == 0 || restoringHistory || ! historyStart.isValid()) return;
    // A drag that hasn't touched the patterns (the tempo, a knob) stays one undo step: the recorded
    // notes are only moved under it (rebaseOpenHistoryEdit). One that has (a pattern's swing) can't
    // be pulled apart from them, so what it did so far closes as its own step first.
    const auto now = sequencer.toTree ([this] (int uid) { return trackIndexForUid (uid); });
    if (! historyStart.getChildWithName ("SEQUENCER").isEquivalentTo (now)) closeOpenEdit();
}

void SliceLabProcessor::rebaseOpenHistoryEdit()
{
    // what was just recorded isn't part of the edit being dragged: the drag's "before" takes it in
    if (historyDepth == 0 || restoringHistory || ! historyStart.isValid()) return;
    const auto old = historyStart.getChildWithName ("SEQUENCER");
    const int at = historyStart.indexOf (old);
    historyStart.removeChild (old, nullptr);
    historyStart.addChild (sequencer.toTree ([this] (int uid) { return trackIndexForUid (uid); }), at, nullptr);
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
    // a part this action added (a host's settings that are only written when there are some, as
    // SliceBox's effects): going back to before it, it goes
    for (const auto& child : counterpart)
        if (! child.hasType (type) && ! target.getChildWithName (child.getType()).isValid())
            result.removeChild (result.getChildWithName (child.getType()), nullptr);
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
        ++takeSerial;   // invalidate any pending Keep/Discard prompt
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
    result.getChildWithName ("SEQUENCER").getChildWithName ("SONG")
          .setProperty ("songMode", sequencer.songMode.load(), nullptr);
    restoreStateTree (result, true);
}

bool SliceLabProcessor::canApplyCapture (const HistoryEntry& entry) const
{
    const auto before = entry.before.getChildWithName ("CAPTURED_TAKE");
    const auto after = entry.after.getChildWithName ("CAPTURED_TAKE");
    if (before.isEquivalentTo (after)) return true;
    // Never replace an input buffer that has been armed or filled since this step.
    return getRecState() == RecState::idle
        || (getRecState() == RecState::done && ! capturedTakeAudio.isVoid()
            && (before.getProperty ("audio") == capturedTakeAudio || after.getProperty ("audio") == capturedTakeAudio));
}

void SliceLabProcessor::undo()
{
    const std::lock_guard<std::recursive_mutex> queues (recordingQueues);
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
    // a take with no hits yet: its first step starts from after the Undo
    const struct RestartTake { SliceLabProcessor& p; ~RestartTake() { if (p.takeHistoryStart.isValid()) p.takeHistoryStart = p.makeStateTree (true); } } restartTake { *this };
    addLearnedRootToHistory();
    if (undoHistory.empty() || ! canApplyCapture (undoHistory.back())) return;
    workFit = {};   // the set goes back to a step of its history: that has its own pattern lengths
    auto entry = std::move (undoHistory.back());
    undoHistory.pop_back();
    const auto current = makeStateTree (true);
    applyHistoryState (entry.before, entry.after);
    editMark = entry.beforeMark;
    redoHistory.push_back ({ makeStateTree (true), current, 0, entry.beforeMark, entry.afterMark });
}

void SliceLabProcessor::pushUndo (HistoryEntry entry)
{
    const bool edit = entry.takeId == 0;
    const bool overdubOpen = overdubHistoryStart.isValid(), eraseOpen = eraseHistoryStart.isValid();
    if (edit)
    {
        // The pass temporarily grew a pattern. A control edit (including Click) must
        // undo to the original length if no notes follow it, even after other edits.
        if (workFit.active)
        {
            const auto& original = workFit.workIndex == sequencer.drumWorkIndex() ? overdubHistoryStart : takeHistoryStart;
            auto previous = entry.before.getChildWithName ("SEQUENCER").createCopy();
            const auto next = entry.after.getChildWithName ("SEQUENCER");
            previous.copyPropertiesFrom (next, nullptr);
            if (editMark != workFit.mark || ! original.isValid() || ! previous.isEquivalentTo (next))
                workFit = {};   // the pattern itself was edited
            else
            {
                auto withoutGrowth = [&original] (const juce::ValueTree& state)
                {
                    auto result = recordedBefore (original, state);
                    result.getChildWithName ("SEQUENCER").copyPropertiesFrom (state.getChildWithName ("SEQUENCER"), nullptr);
                    return result;
                };
                entry.before = withoutGrowth (entry.before);
                entry.after = withoutGrowth (entry.after);
                entry.beforeMark = workFit.markBefore;
            }
        }
        // what Drums or Erase passes going on have recorded so far: a step of its own, up to where
        // this edit started (so Undo takes back the edit without the hits, and the hits after it
        // without the edit)
        auto closePass = [this, &entry] (juce::ValueTree& start, uint64_t& startMark)
        {
            if (! start.isValid() || startMark == 0) return;
            undoHistory.push_back ({ recordedBefore (start, entry.before), entry.before, -1, startMark, editMark });
            startMark = 0;
        };
        closePass (overdubHistoryStart, overdubStartMark);
        closePass (eraseHistoryStart, eraseStartMark);
    }
    if (entry.beforeMark == 0) entry.beforeMark = editMark;   // (a recording pass gives the mark it started at)
    editMark = entry.afterMark = entry.afterMark != 0 ? entry.afterMark : ++lastEditMark;
    undoHistory.push_back (std::move (entry));
    redoHistory.clear();
    if (edit)
    {
        // passes going on (and a take with no hits yet) start again from after the edit
        const auto& after = undoHistory.back().after;
        if (workFit.active)
        {
            // Preserve the pre-growth patterns for the first recorded hit. The longer
            // version needs its own mark if it is saved before the empty pass ends.
            workFit.markBefore = editMark;
            editMark = workFit.mark = ++lastEditMark;
        }
        if (overdubOpen) overdubHistoryStart = after;
        if (eraseOpen) eraseHistoryStart = after;
        if (takeHistoryStart.isValid()) takeHistoryStart = after;
    }
}

void SliceLabProcessor::restartRecordingSteps()
{
    if (! overdubHistoryStart.isValid() && ! eraseHistoryStart.isValid() && ! takeHistoryStart.isValid()) return;
    const auto now = makeStateTree (true);
    if (overdubHistoryStart.isValid()) { overdubHistoryStart = now; overdubStartMark = 0; }
    if (eraseHistoryStart.isValid()) { eraseHistoryStart = now; eraseStartMark = 0; }
    if (takeHistoryStart.isValid()) takeHistoryStart = now;
}

void SliceLabProcessor::redo()
{
    const std::lock_guard<std::recursive_mutex> queues (recordingQueues);
    if (historyDepth != 0) return;
    // hits still on their way go in first: anything recorded since the Undo means there's nothing
    // to redo (it would go over them)
    drainRecordedHits();
    drainErased();
    drainDrumRecording();
    endEraseHistory();
    const struct RestartErase { SliceLabProcessor& p; ~RestartErase() { if (p.isErasing()) p.eraseHistoryStart = p.makeStateTree (true); } } restart { *this };
    if (redoHistory.empty() || ! canApplyCapture (redoHistory.back())) return;
    workFit = {};
    auto entry = std::move (redoHistory.back());
    redoHistory.pop_back();
    auto current = makeStateTree (true);
    applyHistoryState (entry.after, entry.before);
    editMark = entry.afterMark;
    undoHistory.push_back ({ std::move (current), makeStateTree (true), 0, entry.beforeMark, entry.afterMark });
    trimHistory();
    restartRecordingSteps();   // passes going on start again from after the Redo
}

void SliceLabProcessor::setSlicesLive (const std::vector<Slice>& slices)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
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
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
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
    ++takeSerial;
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
    if (! disarmIfNotStarted() && getRecState() == RecState::recording) stopRequested.store (true);
}

bool SliceLabProcessor::disarmIfNotStarted()
{
    // recordBlock starts a take under this lock (a try-lock: the audio thread never waits for it)
    const juce::SpinLock::ScopedLockType lock (recBufferLock);
    const int st = recState.load();
    if (st == (int) RecState::armed)
    {
        recState.store ((int) RecState::idle);
        startRequested.store (false);
        return true;
    }
    return st == (int) RecState::idle;
}

void SliceLabProcessor::endTakeNow()
{
    // recordBlock writes the take under this lock, so with it held nothing is half written: the take
    // ends here, at what has been recorded (the audio thread skips at most the block it would have
    // written while this is held)
    const juce::SpinLock::ScopedLockType lock (recBufferLock);
    if (recState.load() == (int) RecState::recording)
    {
        stopRequested.store (false);
        recState.store ((int) RecState::done, std::memory_order_release);
    }
    else if (recState.load() == (int) RecState::armed)
    {
        recState.store ((int) RecState::idle);
        startRequested.store (false);
    }
}

void SliceLabProcessor::abandonRecording()
{
    const std::lock_guard<std::recursive_mutex> queues (recordingQueues);
    workFit = {};
    // Pattern recording: stopped, and the hits on their way dropped (they were played into the set
    // that is going). The audio thread only adds to these FIFOs; reading them all empties them.
    stopPatternInput();
    {
        const juce::SpinLock::ScopedLockType inputLock (dataLock);
        ++inputGeneration;
        const juce::AbstractFifo::ScopedRead discard (uiFifo, uiFifo.getNumReady());
        bassUiEvent = 0;
        drumUiHits = drumStepPads = seqStepPads = 0;
        for (auto& channel : bassMap) channel.fill (0);
        bassKeysDown.fill (0);
        bass.allNotesOff();
        bass2.allNotesOff();
        for (auto& off : pendingOffs) off.used = false;
    }
    auto empty = [] (juce::AbstractFifo& fifo) { const juce::AbstractFifo::ScopedRead r (fifo, fifo.getNumReady()); };
    empty (overdubFifo);
    empty (recFifo);
    empty (eraseFifo);
    overdubHistoryStart = eraseHistoryStart = takeHistoryStart = juce::ValueTree{};
    overdubStartMark = eraseStartMark = 0;
    // The audio input's take: a host asks Keep or Discard before it swaps the set; if it didn't,
    // the take mustn't turn up in the new set (Keep there would put it in the wrong project).
    capturedTakeAudio = juce::var{};
    const juce::SpinLock::ScopedLockType lock (recBufferLock);
    recState.store ((int) RecState::idle);
    recLength.store (0);
    numMarks.store (0);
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

    captureTriedNow = true;
    const juce::SpinLock::ScopedTryLockType lock (recBufferLock);
    if (! lock.isLocked())
    {
        // 2.2b: counted, and told apart from a miss that cost nothing (the sampler idle or done)
        captureMissedNow = true;
        ++audioPub.counters.captureLockMisses;
        if (const int now = recState.load (std::memory_order_relaxed); now == (int) RecState::armed || now == (int) RecState::recording)
            ++audioPub.counters.captureLockMissesActive;
        return;
    }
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

//==============================================================================
namespace
{
    // The consumer lock prevents reuse of these slots. The producer can append beyond the prefix.
    template <typename T, size_t N>
    void peekQueue (const juce::AbstractFifo& fifo, const std::array<T, N>& items, int count, std::vector<T>& out)
    {
        int start1, size1, start2, size2;
        fifo.prepareToRead (count, start1, size1, start2, size2);
        out.reserve ((size_t) count);
        out.insert (out.end(), items.data() + start1, items.data() + start1 + size1);
        out.insert (out.end(), items.data() + start2, items.data() + start2 + size2);
    }
}

void SliceLabProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::ValueTree tree;
    RecordingBatch batch;
    {
        const std::lock_guard<std::recursive_mutex> queues (recordingQueues);
        if (loadingState.isValid())
        {
            juce::MemoryOutputStream out (destData, false);
            loadingState.writeToStream (out);
            return;
        }
        int hits, erases, drumHits;
        {
            // processBlock owns dataLock until all writes for the block have published.
            // Never hold it for allocations, serialisation, history or a channel callback.
            const juce::SpinLock::ScopedLockType lock (dataLock);
            hits = recFifo.getNumReady();
            erases = eraseFifo.getNumReady();
            drumHits = overdubFifo.getNumReady();
            batch.endBeat = sequencer.recordedThrough();
        }
        if (juce::MessageManager::existsAndIsCurrentThread())
        {
            drainRecordedHits (hits);
            drainErased (erases);
            drainDrumRecording (drumHits);
            settleWorkFit();
        }
        else
        {
            peekQueue (recFifo, recHits, hits, batch.hits);
            peekQueue (eraseFifo, eraseRequests, erases, batch.erases);
            peekQueue (overdubFifo, overdubHits, drumHits, batch.drums);
            // The private copy uses index + 1 as its temporary UID. No runtime UID goes to disk.
            for (auto& h : batch.hits)   if (h.kind == seq::LaneKind::trackPad) h.trackUid = trackIndexForUid (h.trackUid) + 1;
            for (auto& e : batch.erases) if (e.kind == seq::LaneKind::trackPad) e.trackUid = trackIndexForUid (e.trackUid) + 1;
        }
        batch.held = sequencer.heldNote();
        tree = makeStateTree (false);
    }
    projectRecording (tree, batch);
    juce::MemoryOutputStream mos (destData, false);
    tree.writeToStream (mos);
}

void SliceLabProcessor::projectRecording (juce::ValueTree& tree, const RecordingBatch& batch)
{
    if (batch.hits.empty() && batch.erases.empty() && batch.drums.empty() && batch.held.note < 0) return;
    const auto original = tree.getChildWithName ("SEQUENCER");
    if (! original.isValid()) return;

    seq::Sequencer copy;
    const int count = tree.getChildWithName ("TRACKS").getNumChildren();
    const auto uid = [count] (int i) { return juce::isPositiveAndBelow (i, count) ? i + 1 : 0; };
    copy.fromTree (original, uid);
    const int selected = uid (tree.getProperty ("currentTrack", 0));
    copy.selectTrackWork (selected);
    // toTree stores the foreground machine first.
    copy.selectDrumWork (juce::jlimit (0, 1, (int) original.getChildWithName ("DRUM_WORK").getProperty ("machine", 0)));
    copy.setHeldNote (batch.held);

    applyHits (copy, batch.hits);
    // A still-down key gets its gate up to this block, without releasing the key in the live take.
    if (const auto held = copy.heldNote(); held.note >= 0 && batch.endBeat > held.beat
        && (held.pattern == copy.bassWorkIndex() || juce::isPositiveAndBelow (held.pattern, copy.patternCount())))
    {
        copy.applyRecordedHit ({ seq::LaneKind::bass, 0, 0, held.note, true, batch.endBeat, held.pattern });
        if (held.pattern == copy.bassWorkIndex()) mirrorRecordedWork (copy, held.pattern);
    }
    applyErases (copy, batch.erases);
    applyOverdubHits (copy, batch.drums);
    const int at = tree.indexOf (original);
    tree.removeChild (at, nullptr);
    tree.addChild (copy.toTree ([] (int id) { return id - 1; }), at, nullptr);
}

void SliceLabProcessor::applyPendingRecording (juce::ValueTree& root)
{
    // Compatibility with 1.1M states only. Working track UIDs were session-local in those files.
    const auto pending = root.getChildWithName ("PENDING_RECORDING");
    if (! pending.isValid()) return;
    RecordingBatch batch;
    const int selected = (int) root.getProperty ("currentTrack", 0);
    const int count = root.getChildWithName ("TRACKS").getNumChildren();
    const auto seqState = root.getChildWithName ("SEQUENCER");
    const int machine = juce::jlimit (0, 1, (int) seqState.getChildWithName ("DRUM_WORK").getProperty ("machine", 0));
    for (const auto& t : pending)
    {
        const int step = t.getProperty ("step", 0), pattern = t.getProperty ("pattern", 0);
        const int note = t.getProperty ("note", 0), index = t.getProperty ("index", 0);
        const int k = t.getProperty ("kind", 1);
        const double beat = t.getProperty ("beat", 0.0);
        const float velocity = (float) (double) t.getProperty ("velocity", 1.0);
        if (! juce::isPositiveAndBelow (step, seq::kMaxSteps) || ! juce::isPositiveAndBelow (note, 128)
            || ! juce::isPositiveAndBelow (k, seq::kNumLaneKinds) || ! juce::isPositiveAndBelow (index, kMaxSlices)
            || ! std::isfinite (beat) || std::abs (beat) > 1.0e8 || ! std::isfinite (velocity)) continue;
        const auto kind = (seq::LaneKind) k;
        int track = 0;
        if (kind == seq::LaneKind::trackPad)
        {
            if (! juce::isPositiveAndBelow (selected, count)) continue;
            track = selected + 1;
        }
        if (t.hasType ("HELD"))
            batch.held = { note, pattern, step, (size_t) (int) t.getProperty ("hit", 0), beat };
        else if (t.hasType ("HIT") && batch.hits.size() < 511)
            batch.hits.push_back ({ kind, index, track, note, t.getProperty ("off", false), beat, pattern, juce::jlimit (0.0f, 1.0f, velocity) });
        else if (t.hasType ("ERASE") && batch.erases.size() < 511)
            batch.erases.push_back ({ kind, index, track, pattern, step, machine });
        else if (t.hasType ("DRUM") && batch.drums.size() < 255)
        {
            const int voice = t.getProperty ("voice", -1);
            if (juce::isPositiveAndBelow (voice, DrumSynth::numVoices))
                batch.drums.push_back ({ voice, step, t.getProperty ("accent", false), machine });
        }
    }
    root.removeChild (pending, nullptr);
    projectRecording (root, batch);
}

void SliceLabProcessor::removeViewState (juce::ValueTree& root)
{
    // (keep in step with makeStateTree and Sequencer::toTree)
    for (const auto* name : { "viewMode", "selected", "padBank", "currentTrack", "selectedTrackPad" })
        root.removeProperty (name, nullptr);
    auto sequencerTree = root.getChildWithName ("SEQUENCER");
    sequencerTree.removeProperty ("current", nullptr);
    sequencerTree.getChildWithName ("SONG").removeProperty ("songMode", nullptr);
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
    // the host's own settings (SliceBox's channel effects): saved with the set, and part of Undo
    if (auto* hook = channelHook.load(); hook != nullptr)
        hook->writeState (root);
    // a recording waiting for Keep or Discard: undo history only (a saved set never had it)
    if (history)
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
    auto root = juce::ValueTree::readFromData (bytes, (size_t) sizeInBytes);
    if (! root.hasType ("SLICELAB")) return;
    applyPendingRecording (root);
    const std::lock_guard<std::mutex> loading (loadLock);
    std::unique_lock<std::recursive_mutex> queues (recordingQueues);
    abandonRecording();   // a new set: what was being recorded belongs to the one before
    historyDepth = 0;
    historyStart = juce::ValueTree{};
    takeHistoryStart = juce::ValueTree{};
    learnedPreviousRoot = -1;
    undoHistory.clear();
    redoHistory.clear();
    editMark = ++lastEditMark;   // a new set: nothing to compare with what was there
    restoreStateTree (root, false);
    // A hook may ask another thread for a snapshot while replacing its own channel data.
    // That save sees the complete incoming tree and never walks half-restored effects.
    if (auto* hook = channelHook.load(); hook != nullptr)
    {
        loadingState = root;
        queues.unlock();
        hook->readState (root);
        queues.lock();
        loadingState = {};
    }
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

    // channel 1 now plays what's on screen: tracks saved on it move to the first free channel (not
    // the set's Drums or Bass channel), or to none when every one is taken
    const int loadedDrums = (int) root.getChildWithName ("DRUMS").getProperty ("channel", 10);
    const int loadedBass = (int) root.getChildWithName ("BASS").getProperty ("channel", 16);
    for (auto& t : loaded)
        if (t->midiChannel == 1)
        {
            int free = 0;
            for (int ch = kFirstTrackChannel; ch <= 16 && free == 0; ++ch)
            {
                bool used = ch == loadedDrums || ch == loadedBass;
                for (const auto& o : loaded) used |= o->midiChannel == ch;
                if (! used) free = ch;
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
        if (! sq.bassNotesAsHeard)
        {
            // a set from before bass notes were saved as heard: they played moved by the Octave dial
            // (a bassline with a sound of its own, by that sound's), so they take that move now
            const int dial = bassDialShift();
            const int octaveAt = BassSynth::soundIds().indexOf ("bass_octave");
            for (auto& p : sq.patterns)
            {
                int shift = dial;
                if (p.bassSound && octaveAt >= 0 && octaveAt < (int) p.bassSound->values.size()
                    && ! std::isnan (p.bassSound->values[(size_t) octaveAt]))
                    shift = 12 * juce::roundToInt (p.bassSound->values[(size_t) octaveAt]);
                seq::shiftBassNotes (p, shift);
            }
            seq::shiftBassNotes (sq.bassWork, dial);
            sq.bassNotesAsHeard = true;
        }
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
    // (on an undo or redo too: the hook leaves settings that didn't change as they are)
    if (history)
    {
        if (auto* hook = channelHook.load(); hook != nullptr) hook->readState (root);
    }
}
