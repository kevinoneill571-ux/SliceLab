#pragma once

#include "SampleModel.h"

namespace slicelab
{

/** The MPC-style chop modes. */
enum class ChopMode { threshold = 0, regions = 1, bpm = 2, manual = 3 };

struct ChopSettings
{
    ChopMode mode = ChopMode::threshold;
    float sensitivity   = 50.0f;  // threshold mode, 0..100 (higher = more slices)
    float minSliceMs    = 60.0f;  // threshold mode, shortest allowed slice
    int   regions       = 16;     // regions mode
    double bpm          = 90.0;   // bpm mode
    double beatsPerSlice = 1.0;   // bpm mode: 4 = bar, 1 = quarter, 0.5 = 8th, 0.25 = 16th
    bool  snapToZero    = true;
    int   padsCut       = 2;      // Edit page pads: 0 off, 1 same pad, 2 any pad (as Track::PadsCut); not a chop setting,
                                  // but kept here so each program saves and switches it with its chop settings
};

/** Returns interior slice boundaries (sample positions) for the given mode.
    Manual mode returns an empty list (slices are placed by hand). */
std::vector<int> computeChopBoundaries (const juce::AudioBuffer<float>& audio, double sampleRate,
                                        const ChopSettings& settings);

/** Onset detection (spectral flux + adaptive threshold). */
std::vector<int> detectTransients (const juce::AudioBuffer<float>& audio, double sampleRate,
                                   float sensitivity, float minSliceMs);

/** Estimates the tempo of a loop, assuming the whole buffer is a whole number of bars. */
double estimateLoopBpm (int numSamples, double sampleRate, double minBpm = 70.0, double maxBpm = 180.0);

} // namespace slicelab
