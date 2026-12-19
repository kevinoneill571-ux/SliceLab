// Shared by the test files: the includes, CHECK, and the helpers that make test sounds.
#pragma once
#include <set>
#include <sstream>
#include <iomanip>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Source/Chopper.h"
#include "../Source/SampleOps.h"
#include "../Source/Analysis.h"
#include "../Source/PluginProcessor.h"
#include "../Source/Calibration.h"
#include "../Source/SampleModel.h"
#include "../Source/Widgets.h"
#include "../Source/WaveformView.h"
#include "../Source/PadGrid.h"
#include "../Source/TuneStrip.h"
#include "../Source/BassView.h"
#include "../Source/BassPresets.h"
#include "../Source/StemExport.h"
#include "../Source/ExportPanel.h"
#include "../Source/DrumView.h"
#include "../Source/PluginEditor.h"
#include "../Source/PatternSlots.h"
#if SLICELAB_WITH_DIG
 #include "../Source/DigPage.h"
#endif
#include <cmath>
#include <algorithm>
#include <iostream>

using namespace slicelab;

inline int failures = 0;
#define CHECK(cond, msg) do { if (cond) std::cout << "  ok   " << msg << "\n"; \
                              else { std::cout << "  FAIL " << msg << "\n"; ++failures; } } while (0)

inline constexpr double SR = 44100.0;

/** The page selector's button for the button number written in these tests, which count the Dig
    button (Sampler 0, Dig 1, Edit 2 ... Grid 8). A build without Dig has no Dig button. */
/** The page switch's button for a page, numbered as the buttons were with Dig and the Sampler
    (0 Sampler, 1 Dig, 2 Edit ... 8 Grid). The Sampler (0) has no button now: it's the Edit page's Sample tab. */
inline int pageButton (int withDigAndSampler)
{
    jassert (withDigAndSampler > 0 && withDigAndSampler != 7);   // 7 was the Patterns page: gone
    if (withDigAndSampler == 8) withDigAndSampler = 7;            // the Grid took its place
    const int i = withDigAndSampler - 1;
    return SLICELAB_WITH_DIG || i < 1 ? i : i - 1;
}

inline juce::AudioBuffer<float> makeDrumLoop (const std::vector<int>& hits, int length)
{
    juce::AudioBuffer<float> b (2, length);
    b.clear();
    juce::Random rng (42);
    for (int h : hits)
        for (int i = 0; i < 6000 && h + i < length; ++i)
        {
            const float env = std::exp (-i / 900.0f);
            const float v = (rng.nextFloat() * 2.0f - 1.0f) * 0.4f * env
                          + 0.5f * env * std::sin (2.0f * juce::MathConstants<float>::pi * 80.0f * i / (float) SR);
            b.addSample (0, h + i, v);
            b.addSample (1, h + i, v);
        }
    // low background noise so silence isn't perfectly digital
    for (int i = 0; i < length; ++i) { const float n = (rng.nextFloat() - 0.5f) * 0.002f; b.addSample (0, i, n); b.addSample (1, i, n); }
    return b;
}

inline juce::AudioBuffer<float> makeSine (double freq, int length)
{
    juce::AudioBuffer<float> b (1, length);
    for (int i = 0; i < length; ++i) b.setSample (0, i, 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / SR));
    return b;
}

inline double estimateFreq (const juce::AudioBuffer<float>& b, int from, int to)
{
    int crossings = 0;
    for (int i = from + 1; i < to; ++i)
        if (b.getSample (0, i - 1) < 0.0f && b.getSample (0, i) >= 0.0f) ++crossings;
    return crossings * SR / (to - from);
}

// Chords of piano-like tones (fundamental + harmonics), one chord per `secondsPerChord`
inline juce::AudioBuffer<float> makeChords (const std::vector<std::vector<int>>& chords, double secondsPerChord)
{
    const int per = (int) (secondsPerChord * SR);
    juce::AudioBuffer<float> b (1, per * (int) chords.size());
    b.clear();
    for (size_t c = 0; c < chords.size(); ++c)
        for (int note : chords[c])
        {
            const double f = 440.0 * std::pow (2.0, (note - 69) / 12.0);
            for (int i = 0; i < per; ++i)
            {
                const double t = i / SR, env = std::exp (-t * 1.5);
                double v = 0.0;
                for (int h = 1; h <= 4; ++h) v += std::sin (2.0 * juce::MathConstants<double>::pi * f * h * t) / (h * h);
                b.addSample (0, (int) c * per + i, (float) (0.15 * env * v));
            }
        }
    return b;
}

inline std::vector<int> beatHits (double bpm, int beats, int offset = 0)
{
    std::vector<int> h;
    for (int i = 0; i < beats; ++i) h.push_back (offset + (int) std::lround (i * 60.0 / bpm * SR));
    return h;
}

// Pitch from the median cycle length: unlike counting crossings, one phase jump where two
// stretch grains meet doesn't skew it.
inline double medianFreq (const juce::AudioBuffer<float>& b, int from, int to)
{
    std::vector<double> periods;
    double last = -1.0;
    for (int i = from + 1; i < to; ++i)
    {
        const float a = b.getSample (0, i - 1), c = b.getSample (0, i);
        if (a < 0.0f && c >= 0.0f)
        {
            const double x = i - 1 + a / (a - c);   // sub-sample crossing
            if (last >= 0.0) periods.push_back (x - last);
            last = x;
        }
    }
    if (periods.empty()) return 0.0;
    std::nth_element (periods.begin(), periods.begin() + (long) periods.size() / 2, periods.end());
    return SR / periods[periods.size() / 2];
}

// The test groups, run in this order by main() (CoreTests.cpp)
void testEngine();
void testProcessor();
void testRecordingSafety();
void testSampling();
void testBass();
void testDrums();
void testStems();
void testHybridDrums();
void testCalibrationKit();
void testEditorParts();
void testTransport();
void testMailbox();
