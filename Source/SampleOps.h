#pragma once

#include "SampleModel.h"

namespace slicelab::ops
{

/** Destructive edits, in the spirit of the MPC's Sample Edit "Process" menu.
    Every function works on the range [a, b) of `data.audio` and keeps the slice
    list consistent with the edited audio. Ranges are clamped to the buffer. */

void normalise   (SampleData& data, int a, int b, float targetDb = -0.3f);
void reverse     (SampleData& data, int a, int b);
void silence     (SampleData& data, int a, int b);
void fadeIn      (SampleData& data, int a, int b);
void fadeOut     (SampleData& data, int a, int b);
void gain        (SampleData& data, int a, int b, float db);

/** Removes [a, b) from the sample ("Discard"). */
void discard     (SampleData& data, int a, int b);

/** Keeps only [a, b) ("Crop"/"Extract"). */
void crop        (SampleData& data, int a, int b);

/** Time-stretches [a, b) without changing pitch (WSOLA). ratio = newLength / oldLength. */
void timeStretch (SampleData& data, int a, int b, double ratio);

/** Pitch-shifts [a, b). With keepLength the duration stays the same (stretch + resample),
    otherwise it is a tape-style repitch that changes the length. */
void pitchShift  (SampleData& data, int a, int b, double semitones, bool keepLength);

/** Lower-level building blocks, exposed for tests. */
juce::AudioBuffer<float> wsolaStretch (const juce::AudioBuffer<float>& input, double ratio, double sampleRate);
juce::AudioBuffer<float> resample     (const juce::AudioBuffer<float>& input, double speed);

} // namespace slicelab::ops
