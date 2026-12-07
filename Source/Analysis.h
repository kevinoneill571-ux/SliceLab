#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

namespace slicelab
{

/** Musical key as one number: tonic 0..11 (C = 0) for major, 12..23 for minor. -1 = unknown. */
using KeyId = int;

inline int  keyTonic (KeyId k)   { return k < 0 ? -1 : k % 12; }
inline bool keyIsMinor (KeyId k) { return k >= 12; }
inline KeyId makeKey (int tonic, bool minor) { return tonic < 0 ? -1 : ((tonic % 12) + 12) % 12 + (minor ? 12 : 0); }

/** Moves a key by a number of semitones (C min + 2 = D min). */
inline KeyId transposeKey (KeyId k, int semitones)
{
    return k < 0 ? -1 : makeKey (keyTonic (k) + semitones, keyIsMinor (k));
}

/** "A min", "F# maj", "Bb min" ... or "-" when unknown. */
juce::String keyName (KeyId k);

/** Estimates the key from the audio (chroma + Krumhansl-Schmuckler key profiles).
    Returns -1 when the audio has no clear tonal centre (drums, noise, very short sounds). */
KeyId detectKey (const juce::AudioBuffer<float>& audio, double sampleRate);

/** Estimates the tempo of a loop from its onsets, snapped to a whole number of bars when the
    loop is trimmed to bars. Returns 0 when there's no steady beat (one-shots, very short sounds). */
double detectTempo (const juce::AudioBuffer<float>& audio, double sampleRate);

/** Key and tempo written in a file name, as sample packs and Splice do:
    "Loop_92_Am.wav", "Keys 120bpm C#min.wav", "vox_Key_F_90.wav". Missing values are 0 / -1. */
struct NameHints { double bpm = 0.0; KeyId key = -1; };
NameHints parseNameHints (const juce::String& fileName);

} // namespace slicelab
