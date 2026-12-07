#include "SampleModel.h"
#include <algorithm>
#include <cmath>

namespace slicelab
{

void sanitiseSlices (std::vector<Slice>& slices, int numSamples, int minLength)
{
    for (auto& s : slices)
    {
        s.start = juce::jlimit (0, numSamples, s.start);
        s.end   = juce::jlimit (0, numSamples, s.end);
        if (s.end < s.start) std::swap (s.start, s.end);
    }

    slices.erase (std::remove_if (slices.begin(), slices.end(),
                                  [minLength] (const Slice& s) { return s.length() < minLength; }),
                  slices.end());

    std::stable_sort (slices.begin(), slices.end(),
                      [] (const Slice& x, const Slice& y) { return x.start < y.start; });
}

std::vector<Slice> slicesFromBoundaries (std::vector<int> boundaries, int numSamples,
                                         const std::vector<Slice>& previous)
{
    boundaries.push_back (0);
    boundaries.push_back (numSamples);
    for (auto& b : boundaries) b = juce::jlimit (0, numSamples, b);
    std::sort (boundaries.begin(), boundaries.end());
    boundaries.erase (std::unique (boundaries.begin(), boundaries.end()), boundaries.end());

    std::vector<Slice> result;
    for (size_t i = 0; i + 1 < boundaries.size(); ++i)
    {
        Slice s;
        if (i < previous.size()) s.copyPlaybackSettingsFrom (previous[i]);
        s.start = boundaries[i];
        s.end   = boundaries[i + 1];
        if (s.length() > 0) result.push_back (s);
    }
    return result;
}

static int remapPosition (int p, int a, int b, int newLength)
{
    if (p <= a) return p;
    if (p >= b) return p - (b - a) + newLength;
    if (b == a) return a;
    return a + (int) std::llround ((double) (p - a) * newLength / (double) (b - a));
}

void remapSlicesForRangeEdit (std::vector<Slice>& slices, int a, int b, int newLength, int newTotalLength)
{
    for (auto& s : slices)
    {
        s.start = remapPosition (s.start, a, b, newLength);
        // An end that sat exactly on b should follow the replaced range's end.
        s.end   = (s.end == b) ? a + newLength : remapPosition (s.end, a, b, newLength);
    }
    sanitiseSlices (slices, newTotalLength);
}

int nearestZeroCrossing (const juce::AudioBuffer<float>& audio, int position, int searchRadius)
{
    const int n = audio.getNumSamples();
    const int nCh = audio.getNumChannels();
    if (n < 2 || nCh == 0) return position;

    auto mono = [&] (int i)
    {
        float v = 0.0f;
        for (int c = 0; c < nCh; ++c) v += audio.getSample (c, i);
        return v;
    };

    position = juce::jlimit (0, n - 1, position);
    for (int d = 0; d <= searchRadius; ++d)
    {
        for (int sign : { -1, 1 })
        {
            const int i = position + sign * d;
            if (i <= 0 || i >= n) continue;
            const float prev = mono (i - 1), cur = mono (i);
            if ((prev <= 0.0f && cur > 0.0f) || (prev >= 0.0f && cur < 0.0f) || cur == 0.0f)
                return i;
            if (d == 0) break;
        }
    }
    return position;
}

juce::ValueTree sliceToTree (const Slice& s)
{
    juce::ValueTree t ("SLICE");
    t.setProperty ("start", s.start, nullptr);
    t.setProperty ("end", s.end, nullptr);
    t.setProperty ("tune", s.tuneSemis, nullptr);
    t.setProperty ("fine", s.fineCents, nullptr);
    t.setProperty ("gain", s.gainDb, nullptr);
    t.setProperty ("pan", s.pan, nullptr);
    t.setProperty ("attack", s.attackMs, nullptr);
    t.setProperty ("decay", s.decayMs, nullptr);
    t.setProperty ("reverse", s.reverse, nullptr);
    t.setProperty ("mode", (int) s.mode, nullptr);
    t.setProperty ("muteGroup", s.muteGroup, nullptr);
    return t;
}

Slice sliceFromTree (const juce::ValueTree& t)
{
    Slice s;
    s.start     = t.getProperty ("start", 0);
    s.end       = t.getProperty ("end", 0);
    s.tuneSemis = t.getProperty ("tune", 0.0f);
    s.fineCents = t.getProperty ("fine", 0.0f);
    s.gainDb    = t.getProperty ("gain", 0.0f);
    s.pan       = t.getProperty ("pan", 0.0f);
    s.attackMs  = t.getProperty ("attack", 0.0f);
    s.decayMs   = t.getProperty ("decay", 30.0f);
    s.reverse   = t.getProperty ("reverse", false);
    s.mode      = (int) t.getProperty ("mode", 0) == 1 ? TriggerMode::noteOn : TriggerMode::oneShot;
    s.muteGroup = t.getProperty ("muteGroup", 0);
    return s;
}

} // namespace slicelab
