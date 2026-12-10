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

std::vector<Slice> movedSliceBoundary (const SampleData& sample, std::vector<Slice> slices, int index,
                                       bool isStart, int position, bool linkSlices, bool snapZero)
{
    if (index < 0 || index >= (int) slices.size()) return slices;
    constexpr int minSliceLength = 64;
    const int length = sample.numSamples();
    if (snapZero && position > 0 && position < length)
        position = nearestZeroCrossing (sample.audio, position, 256);
    auto& slice = slices[(size_t) index];
    const int minimum = juce::jmin (minSliceLength, slice.length());

    if (isStart)
    {
        int lower = 0, upper = slice.end - minimum;
        auto* previous = index > 0 ? &slices[(size_t) index - 1] : nullptr;
        const bool linked = previous != nullptr && linkSlices && previous->end == slice.start;
        if (previous != nullptr)
        {
            const int gap = linked ? juce::jmin (minSliceLength, previous->length()) : 1;
            lower = juce::jmin (slice.start, previous->start + gap);
        }
        if (index + 1 < (int) slices.size())
            upper = juce::jmin (upper, juce::jmax (slice.start, slices[(size_t) index + 1].start - 1));
        slice.start = juce::jlimit (lower, upper, position);
        if (linked) previous->end = slice.start;
    }
    else
    {
        const bool linked = linkSlices && index + 1 < (int) slices.size()
                            && slices[(size_t) index + 1].start == slice.end;
        const int upper = linked ? slices[(size_t) index + 1].end - juce::jmin (minSliceLength, slices[(size_t) index + 1].length())
                                 : length;
        slice.end = juce::jlimit (slice.start + minimum, upper, position);
        if (linked) slices[(size_t) index + 1].start = slice.end;
    }

    return slices;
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
    // newer settings are only written when they differ from the defaults (older versions ignore them anyway)
    const Slice def;
    auto put = [&t] (const char* id, const juce::var& v, bool isDefault) { if (! isDefault) t.setProperty (id, v, nullptr); };
    put ("hold", s.holdMs, juce::exactlyEqual (s.holdMs, def.holdMs));
    put ("envDecay", s.envDecayMs, juce::exactlyEqual (s.envDecayMs, def.envDecayMs));
    put ("sustain", s.sustain, juce::exactlyEqual (s.sustain, def.sustain));
    put ("velLevel", s.velToLevel, juce::exactlyEqual (s.velToLevel, def.velToLevel));
    put ("filter", (int) s.filter, juce::exactlyEqual (s.filter, def.filter));
    put ("cutoff", s.cutoffHz, juce::exactlyEqual (s.cutoffHz, def.cutoffHz));
    put ("reso", s.resonance, juce::exactlyEqual (s.resonance, def.resonance));
    put ("loopMode", (int) s.loopMode, juce::exactlyEqual (s.loopMode, def.loopMode));
    put ("loopOffset", s.loopOffset, juce::exactlyEqual (s.loopOffset, def.loopOffset));
    put ("xfade", s.xfadeMs, juce::exactlyEqual (s.xfadeMs, def.xfadeMs));
    put ("xfadeEqPow", s.xfadeEqualPower, juce::exactlyEqual (s.xfadeEqualPower, def.xfadeEqualPower));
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
    s.holdMs     = t.getProperty ("hold", s.holdMs);
    s.envDecayMs = t.getProperty ("envDecay", s.envDecayMs);
    s.sustain    = juce::jlimit (0.0f, 1.0f, (float) t.getProperty ("sustain", s.sustain));
    s.velToLevel = juce::jlimit (0.0f, 1.0f, (float) t.getProperty ("velLevel", s.velToLevel));
    s.filter     = (FilterType) juce::jlimit (0, 3, (int) t.getProperty ("filter", 0));
    s.cutoffHz   = juce::jlimit (20.0f, 20000.0f, (float) t.getProperty ("cutoff", s.cutoffHz));
    s.resonance  = juce::jlimit (0.0f, 1.0f, (float) t.getProperty ("reso", s.resonance));
    s.loopMode   = (LoopMode) juce::jlimit (0, 3, (int) t.getProperty ("loopMode", 0));
    s.loopOffset = juce::jmax (0, (int) t.getProperty ("loopOffset", 0));
    s.xfadeMs    = juce::jlimit (0.0f, 500.0f, (float) t.getProperty ("xfade", s.xfadeMs));
    s.xfadeEqualPower = t.getProperty ("xfadeEqPow", true);
    return s;
}

} // namespace slicelab
