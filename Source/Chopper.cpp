#include "Chopper.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>

namespace slicelab
{

static std::vector<float> monoSum (const juce::AudioBuffer<float>& audio)
{
    const int n = audio.getNumSamples(), nCh = audio.getNumChannels();
    std::vector<float> mono ((size_t) n, 0.0f);
    if (nCh == 0) return mono;
    const float scale = 1.0f / (float) nCh;
    for (int c = 0; c < nCh; ++c)
    {
        const float* d = audio.getReadPointer (c);
        for (int i = 0; i < n; ++i) mono[(size_t) i] += d[i] * scale;
    }
    return mono;
}

/** Moves a rough onset position to where the energy actually starts rising. */
static int refineOnset (const std::vector<float>& mono, int rough, int searchBefore, int searchAfter)
{
    constexpr int block = 32;
    const int n = (int) mono.size();
    const int from = juce::jmax (block, rough - searchBefore);
    const int to   = juce::jmin (n - block, rough + searchAfter);

    int best = rough;
    float bestRise = 0.0f;
    float prevEnergy = -1.0f;

    for (int pos = from; pos < to; pos += block)
    {
        float e = 0.0f;
        for (int i = 0; i < block; ++i) e += mono[(size_t) (pos + i)] * mono[(size_t) (pos + i)];
        if (prevEnergy >= 0.0f)
        {
            const float rise = e - prevEnergy;
            if (rise > bestRise) { bestRise = rise; best = pos; }
        }
        prevEnergy = e;
    }

    // small pre-roll so the attack isn't clipped
    return juce::jmax (0, best - block);
}

std::vector<int> detectTransients (const juce::AudioBuffer<float>& audio, double sampleRate,
                                   float sensitivity, float minSliceMs)
{
    constexpr int fftOrder = 10, fftSize = 1 << fftOrder, hop = 256;
    const auto mono = monoSum (audio);
    const int n = (int) mono.size();
    if (n < fftSize * 2) return {};

    juce::dsp::FFT fft (fftOrder);
    juce::dsp::WindowingFunction<float> window ((size_t) fftSize, juce::dsp::WindowingFunction<float>::hann, false);

    const int numFrames = (n - fftSize) / hop + 1;
    std::vector<float> flux ((size_t) numFrames, 0.0f);
    std::vector<float> prevMag (fftSize / 2 + 1, 0.0f);
    std::vector<float> frame ((size_t) fftSize * 2);

    for (int f = 0; f < numFrames; ++f)
    {
        std::fill (frame.begin(), frame.end(), 0.0f);
        std::copy_n (mono.begin() + f * hop, fftSize, frame.begin());
        window.multiplyWithWindowingTable (frame.data(), (size_t) fftSize);
        fft.performFrequencyOnlyForwardTransform (frame.data(), true);

        float sum = 0.0f;
        for (int k = 1; k <= fftSize / 2; ++k)
        {
            const float mag = std::log1p (100.0f * frame[(size_t) k]);
            const float diff = mag - prevMag[(size_t) k];
            if (diff > 0.0f) sum += diff;
            prevMag[(size_t) k] = mag;
        }
        flux[(size_t) f] = f == 0 ? 0.0f : sum;
    }

    const float maxFlux = *std::max_element (flux.begin(), flux.end());
    if (maxFlux <= 0.0f) return {};
    for (auto& v : flux) v /= maxFlux;

    // Sensitivity 0..100 -> fixed offset above the local mean (higher sensitivity = lower offset)
    const float s = juce::jlimit (0.0f, 100.0f, sensitivity) / 100.0f;
    const float delta = juce::jmap (s, 0.6f, 0.03f);
    const int meanRadius = 12, peakRadius = 3;
    const int minGapSamples = juce::jmax (hop, (int) (minSliceMs * 0.001 * sampleRate));

    std::vector<int> onsets;
    int lastOnset = -minGapSamples;

    for (int f = 1; f < numFrames - 1; ++f)
    {
        const float v = flux[(size_t) f];

        bool isPeak = true;
        for (int k = juce::jmax (0, f - peakRadius); k <= juce::jmin (numFrames - 1, f + peakRadius); ++k)
            if (flux[(size_t) k] > v) { isPeak = false; break; }
        if (! isPeak) continue;

        float mean = 0.0f; int cnt = 0;
        for (int k = juce::jmax (0, f - meanRadius); k <= juce::jmin (numFrames - 1, f + meanRadius); ++k)
        { mean += flux[(size_t) k]; ++cnt; }
        mean /= (float) cnt;

        if (v < mean * 1.2f + delta) continue;

        // The onset entered the analysis window somewhere in the last hop; refine with energy blocks.
        const int rough = f * hop + fftSize - hop;
        const int pos = refineOnset (mono, rough, fftSize, hop);

        if (pos - lastOnset < minGapSamples) continue;
        if (pos < minGapSamples / 2) continue; // too close to the start: start boundary already exists

        onsets.push_back (pos);
        lastOnset = pos;
    }
    return onsets;
}

double estimateLoopBpm (int numSamples, double sampleRate, double minBpm, double maxBpm)
{
    if (numSamples <= 0 || sampleRate <= 0) return 120.0;
    const double seconds = numSamples / sampleRate;
    // Try 1, 2, 4, 8 ... bars of 4/4 and pick the first tempo in range closest to 100
    double best = 120.0, bestScore = 1e9;
    for (int bars = 1; bars <= 64; bars *= 2)
    {
        const double bpm = bars * 4.0 * 60.0 / seconds;
        if (bpm < minBpm || bpm > maxBpm) continue;
        const double score = std::abs (bpm - 100.0);
        if (score < bestScore) { bestScore = score; best = bpm; }
    }
    return best;
}

std::vector<int> computeChopBoundaries (const juce::AudioBuffer<float>& audio, double sampleRate,
                                        const ChopSettings& st)
{
    const int n = audio.getNumSamples();
    std::vector<int> b;
    if (n == 0) return b;

    switch (st.mode)
    {
        case ChopMode::threshold:
            b = detectTransients (audio, sampleRate, st.sensitivity, st.minSliceMs);
            break;

        case ChopMode::regions:
        {
            const int count = juce::jlimit (1, 128, st.regions);
            for (int i = 1; i < count; ++i)
                b.push_back ((int) std::llround ((double) n * i / count));
            break;
        }

        case ChopMode::bpm:
        {
            const double samplesPerSlice = (60.0 / juce::jmax (1.0, st.bpm)) * st.beatsPerSlice * sampleRate;
            if (samplesPerSlice < 16) break;
            for (int i = 1; i < 128; ++i)
            {
                const double p = samplesPerSlice * i;
                if (p >= n - 16) break;
                b.push_back ((int) std::llround (p));
            }
            break;
        }

        case ChopMode::manual:
            break;
    }

    // Snap to zero crossings so slices don't start with a click. Transients use a tight radius
    // so the attack stays put; grid modes may move a bit further.
    if (st.snapToZero)
        for (auto& p : b)
            p = nearestZeroCrossing (audio, p, st.mode == ChopMode::threshold ? 256 : 512);

    std::sort (b.begin(), b.end());
    b.erase (std::unique (b.begin(), b.end()), b.end());
    return b;
}

} // namespace slicelab
