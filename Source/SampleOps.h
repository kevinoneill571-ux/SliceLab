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
/** Fade shapes, as on the MPC. Sine is the original SliceLab fade. */
enum class FadeCurve { linear = 0, log = 1, exp = 2, sqrt = 3, square = 4, sine = 5 };
float fadeShape (FadeCurve, float x);   // 0..1 -> 0..1

void fadeIn      (SampleData& data, int a, int b, FadeCurve curve = FadeCurve::sine);
void fadeOut     (SampleData& data, int a, int b, FadeCurve curve = FadeCurve::sine);
void gain        (SampleData& data, int a, int b, float db);

/** Lo-fi: quantises the range to `bits` (1..16). */
void bitReduce   (SampleData& data, int a, int b, int bits);

/** Stereo to mono over the range: 0 = left, 1 = right, 2 = sum (L+R)/2, copied to both channels. */
void toMono      (SampleData& data, int a, int b, int source);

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
