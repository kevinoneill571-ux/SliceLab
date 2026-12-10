#include "SampleOps.h"
#include <algorithm>
#include <cmath>

namespace slicelab::ops
{

namespace
{
    bool clampRange (const SampleData& d, int& a, int& b)
    {
        const int n = d.numSamples();
        a = juce::jlimit (0, n, a);
        b = juce::jlimit (0, n, b);
        if (b < a) std::swap (a, b);
        return b > a;
    }

    juce::AudioBuffer<float> copyRange (const juce::AudioBuffer<float>& src, int a, int b)
    {
        juce::AudioBuffer<float> out (src.getNumChannels(), b - a);
        for (int c = 0; c < src.getNumChannels(); ++c)
            out.copyFrom (c, 0, src, c, a, b - a);
        return out;
    }

    /** Replaces [a, b) with `part` and remaps the slices accordingly. */
    void replaceRange (SampleData& d, int a, int b, const juce::AudioBuffer<float>& part)
    {
        const int n = d.numSamples();
        const int nCh = d.audio.getNumChannels();
        const int partLen = part.getNumSamples();
        const int newLen = n - (b - a) + partLen;
        if (newLen <= 0) return; // never leave the sampler with an empty buffer

        juce::AudioBuffer<float> out (nCh, newLen);
        for (int c = 0; c < nCh; ++c)
        {
            if (a > 0)       out.copyFrom (c, 0, d.audio, c, 0, a);
            if (partLen > 0) out.copyFrom (c, a, part, juce::jmin (c, part.getNumChannels() - 1), 0, partLen);
            if (n - b > 0)   out.copyFrom (c, a + partLen, d.audio, c, b, n - b);
        }

        remapSlicesForRangeEdit (d.slices, a, b, partLen, newLen);
        d.audio = std::move (out);
    }
}

//==============================================================================
void normalise (SampleData& d, int a, int b, float targetDb)
{
    if (! clampRange (d, a, b)) return;
    float peak = 0.0f;
    for (int c = 0; c < d.audio.getNumChannels(); ++c)
        peak = juce::jmax (peak, d.audio.getMagnitude (c, a, b - a));
    if (peak < 1.0e-6f) return;
    d.audio.applyGain (a, b - a, juce::Decibels::decibelsToGain (targetDb) / peak);
}

void gain (SampleData& d, int a, int b, float db)
{
    if (! clampRange (d, a, b)) return;
    d.audio.applyGain (a, b - a, juce::Decibels::decibelsToGain (db));
}

void reverse (SampleData& d, int a, int b)
{
    if (! clampRange (d, a, b)) return;
    for (int c = 0; c < d.audio.getNumChannels(); ++c)
    {
        float* p = d.audio.getWritePointer (c);
        std::reverse (p + a, p + b);
    }
    // Slices that live entirely inside the reversed range are mirrored with it.
    for (auto& s : d.slices)
        if (s.start >= a && s.end <= b)
        {
            const int ns = a + b - s.end, ne = a + b - s.start;
            s.start = ns; s.end = ne;
        }
    sanitiseSlices (d.slices, d.numSamples());
}

void silence (SampleData& d, int a, int b)
{
    if (! clampRange (d, a, b)) return;
    d.audio.clear (a, b - a);
}

float fadeShape (FadeCurve c, float x)
{
    x = juce::jlimit (0.0f, 1.0f, x);
    switch (c)
    {
        case FadeCurve::linear: return x;
        case FadeCurve::log:    return std::log10 (1.0f + 9.0f * x);
        case FadeCurve::exp:    return (std::pow (10.0f, x) - 1.0f) / 9.0f;
        case FadeCurve::sqrt:   return std::sqrt (x);
        case FadeCurve::square: return x * x;
        case FadeCurve::sine:   break;
    }
    return std::sin (juce::MathConstants<float>::halfPi * x);
}

void fadeIn (SampleData& d, int a, int b, FadeCurve curve)
{
    if (! clampRange (d, a, b)) return;
    const int len = b - a;
    for (int c = 0; c < d.audio.getNumChannels(); ++c)
    {
        float* p = d.audio.getWritePointer (c);
        for (int i = 0; i < len; ++i)
            p[a + i] *= fadeShape (curve, (float) i / (float) len);
    }
}

void fadeOut (SampleData& d, int a, int b, FadeCurve curve)
{
    if (! clampRange (d, a, b)) return;
    const int len = b - a;
    for (int c = 0; c < d.audio.getNumChannels(); ++c)
    {
        float* p = d.audio.getWritePointer (c);
        for (int i = 0; i < len; ++i)
            p[a + i] *= fadeShape (curve, 1.0f - (float) (i + 1) / (float) len);
    }
}

void bitReduce (SampleData& d, int a, int b, int bits)
{
    if (! clampRange (d, a, b)) return;
    const float q = std::pow (2.0f, (float) (juce::jlimit (1, 16, bits) - 1));
    for (int c = 0; c < d.audio.getNumChannels(); ++c)
    {
        float* p = d.audio.getWritePointer (c);
        for (int i = a; i < b; ++i)
            p[i] = juce::jlimit (-1.0f, 1.0f, std::round (p[i] * q) / q);
    }
}

void toMono (SampleData& d, int a, int b, int source)
{
    if (! clampRange (d, a, b) || d.audio.getNumChannels() < 2) return;
    float* l = d.audio.getWritePointer (0);
    float* r = d.audio.getWritePointer (1);
    for (int i = a; i < b; ++i)
    {
        const float m = source == 0 ? l[i] : source == 1 ? r[i] : 0.5f * (l[i] + r[i]);
        l[i] = r[i] = m;
    }
}

void discard (SampleData& d, int a, int b)
{
    if (! clampRange (d, a, b)) return;
    if (b - a >= d.numSamples()) return;
    replaceRange (d, a, b, juce::AudioBuffer<float> (d.audio.getNumChannels(), 0));
}

void crop (SampleData& d, int a, int b)
{
    if (! clampRange (d, a, b)) return;
    if (a == 0 && b == d.numSamples()) return;

    for (auto& slice : d.slices)
    {
        const int loop = slice.start + slice.loopOffset;
        slice.start = juce::jlimit (a, b, slice.start) - a;
        slice.end = juce::jlimit (a, b, slice.end) - a;
        slice.loopOffset = juce::jlimit (0, juce::jmax (0, slice.length() - 32), loop - a - slice.start);
    }
    d.audio = copyRange (d.audio, a, b);
    sanitiseSlices (d.slices, d.numSamples());
    if (d.slices.empty()) d.slices = slicesFromBoundaries ({}, d.numSamples());
}

//==============================================================================
juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& input, double speed)
{
    const int n = input.getNumSamples();
    const int nCh = input.getNumChannels();
    speed = juce::jlimit (0.05, 20.0, speed);
    const int outLen = juce::jmax (1, (int) std::floor (n / speed));

    constexpr int pad = 16;
    juce::AudioBuffer<float> out (nCh, outLen);
    std::vector<float> padded ((size_t) (n + pad), 0.0f);

    for (int c = 0; c < nCh; ++c)
    {
        std::copy_n (input.getReadPointer (c), n, padded.begin());

        // Speeding up moves high frequencies above the new Nyquist: filter them out first
        // (4 cascaded low-passes at 90% of the new Nyquist) so they don't fold back as noise.
        if (speed > 1.05)
        {
            const auto coeffs = juce::IIRCoefficients::makeLowPass (1.0, 0.45 / speed, 0.7071);
            for (int stage = 0; stage < 4; ++stage)
            {
                juce::IIRFilter f;
                f.setCoefficients (coeffs);
                f.processSamples (padded.data(), n);
            }
        }

        juce::LagrangeInterpolator interp;
        interp.process (speed, padded.data(), out.getWritePointer (c), outLen);
    }
    return out;
}

juce::AudioBuffer<float> wsolaStretch (const juce::AudioBuffer<float>& input, double ratio, double sampleRate)
{
    const int n = input.getNumSamples();
    const int nCh = input.getNumChannels();
    ratio = juce::jlimit (0.25, 4.0, ratio);
    const int outLen = juce::jmax (1, (int) std::llround (n * ratio));

    int W = (int) (sampleRate * 0.040);   // 40 ms grains
    W += (W & 1);
    const int Hs = W / 2;                 // synthesis hop (50% overlap)
    const double Ha = Hs / ratio;         // analysis hop
    const int tol = W / 4;                // search tolerance

    if (n < W * 2)  // too short to stretch meaningfully: fall back to a repitch-free resample
    {
        return resample (input, 1.0 / ratio);
    }

    // mono guide signal for the similarity search, padded so reads never run off the end
    const int padLen = n + W + tol * 2 + Hs + 4;
    std::vector<float> mono ((size_t) padLen, 0.0f);
    for (int c = 0; c < nCh; ++c)
    {
        const float* d = input.getReadPointer (c);
        for (int i = 0; i < n; ++i) mono[(size_t) i] += d[i];
    }

    std::vector<float> win ((size_t) W);
    for (int i = 0; i < W; ++i)
        win[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) W);

    juce::AudioBuffer<float> out (nCh, outLen + W);
    out.clear();
    std::vector<float> wsum ((size_t) (outLen + W), 0.0f);

    auto correlate = [&] (int p, int q)
    {
        double acc = 0.0;
        for (int i = 0; i < W; i += 4)
            acc += (double) mono[(size_t) (p + i)] * mono[(size_t) (q + i)];
        return acc;
    };

    int prevPos = 0;
    for (int k = 0; k * Hs < outLen; ++k)
    {
        int pos;
        const int nominal = (int) std::llround (k * Ha);

        if (k == 0)
        {
            pos = 0;
        }
        else
        {
            // grains must fit inside the input: one that runs off the end would add a click,
            // and the end of the output just holds the last grain instead
            const int lastGrain = juce::jmax (0, n - W);
            const int natural = juce::jlimit (0, lastGrain, prevPos + Hs);
            const int hi = juce::jlimit (0, lastGrain, nominal + tol);
            const int lo = juce::jlimit (0, hi, nominal - tol);

            // coarse search, then refine around the best candidate
            int best = juce::jlimit (lo, hi, nominal);
            double bestScore = -1.0e30;
            for (int p = lo; p <= hi; p += 4)
            {
                const double sc = correlate (p, natural);
                if (sc > bestScore) { bestScore = sc; best = p; }
            }
            const int c0 = best;
            for (int p = juce::jmax (lo, c0 - 3); p <= juce::jmin (hi, c0 + 3); ++p)
            {
                const double sc = correlate (p, natural);
                if (sc > bestScore) { bestScore = sc; best = p; }
            }
            pos = best;
        }

        const int outPos = k * Hs;
        for (int c = 0; c < nCh; ++c)
        {
            const float* src = input.getReadPointer (c);
            float* dst = out.getWritePointer (c);
            for (int i = 0; i < W; ++i)
            {
                const int si = pos + i;
                if (si >= n) break;
                dst[outPos + i] += src[si] * win[(size_t) i];
            }
        }
        for (int i = 0; i < W; ++i) wsum[(size_t) (outPos + i)] += win[(size_t) i];

        prevPos = pos;
    }

    for (int c = 0; c < nCh; ++c)
    {
        float* dst = out.getWritePointer (c);
        for (int i = 0; i < outLen; ++i)
            if (wsum[(size_t) i] > 1.0e-3f) dst[i] /= wsum[(size_t) i];
    }

    out.setSize (nCh, outLen, true);
    return out;
}

void timeStretch (SampleData& d, int a, int b, double ratio)
{
    if (! clampRange (d, a, b)) return;
    if (std::abs (ratio - 1.0) < 1.0e-4) return;
    const auto part = wsolaStretch (copyRange (d.audio, a, b), ratio, d.sampleRate);
    replaceRange (d, a, b, part);
}

void pitchShift (SampleData& d, int a, int b, double semitones, bool keepLength)
{
    if (! clampRange (d, a, b)) return;
    if (std::abs (semitones) < 1.0e-4) return;
    const double factor = std::pow (2.0, semitones / 12.0);
    auto part = copyRange (d.audio, a, b);

    if (keepLength)
    {
        // stretch by the pitch factor, then resample back to the original length
        part = wsolaStretch (part, factor, d.sampleRate);
        part = resample (part, (double) part.getNumSamples() / (double) (b - a));
        part.setSize (part.getNumChannels(), b - a, true, true);
    }
    else
    {
        part = resample (part, factor);
    }
    replaceRange (d, a, b, part);
}

} // namespace slicelab::ops
