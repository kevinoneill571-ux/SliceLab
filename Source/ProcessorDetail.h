// Private to the processor's source files (PluginProcessor.cpp, ProcessorLibrary.cpp ...): helpers
// more than one of them needs. Not part of SliceLab's interface.
#pragma once
#include "PluginProcessor.h"

namespace slicelab::processor_detail
{
    struct HistoryAudio final : juce::ReferenceCountedObject
    {
        explicit HistoryAudio (const juce::AudioBuffer<float>& source) : buffer (source) {}
        const juce::AudioBuffer<float> buffer;
    };

    inline juce::var audioForHistory (const SampleData& sample)
    {
        if (! sample.hasAudio()) return {};
        if (sample.historyAudio.isVoid()) sample.historyAudio = juce::var (new HistoryAudio (sample.audio));
        return sample.historyAudio;
    }

    inline bool encodeAudio (const SampleData& d, juce::MemoryBlock& out)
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
