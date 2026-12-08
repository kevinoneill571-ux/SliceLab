#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <vector>

/** Checks the Drums page's Analog machine against recordings of real hardware.

    The real machine's knobs are analog and can't be set over MIDI, so a test kit is a list of
    "takes": for each voice, its knobs dialled to set positions (one knob moved at a time), and a
    MIDI file to play into the machine (8 normal hits then 8 accented, a second apart). The user
    records each take from the voice's own output. `compare` then renders SliceLab at the same
    settings and measures both: pitch, decay (to -20 dB, as the service manual measures it),
    brightness (spectral centroid), and level and accent relative to the voice's centred take
    (recordings have no absolute level). */
namespace calib
{
    /** One knob position of a take. `position` is 0..1 of the knob's turn. */
    struct Setting { juce::String knob; double position = 0.5; };

    struct Take
    {
        int voice = 0;
        juce::String file;               // e.g. "bd_decay_100.wav"
        std::vector<Setting> settings;   // the knob moved from 12 o'clock (empty = all centred)
    };

    /** Every take for every voice: all knobs centred, then each knob the hardware has at 5 positions. */
    std::vector<Take> takes();

    /** Where a knob should point, as a clock position ("12 o'clock", "fully left" ...). */
    juce::String clockPosition (double position);

    /** Writes the MIDI files (one per voice) and TAKES.md, the list of takes to record. */
    juce::Result writeKit (const juce::File& folder);

    /** Measurements of one hit. */
    struct Hit
    {
        double peak = 0.0;               // linear
        double decayMs = 0.0;            // loudest moment to the last time the level is 1/10 of it
        double pitchHz = 0.0;            // strongest partial, 20 Hz..2 kHz (0 for noise voices)
        double centroidHz = 0.0;         // over the first 100 ms
    };
    Hit measure (const float* x, int n, double sampleRate, bool tonal);

    /** The 16 hits of a take (as the kit's MIDI file plays them), found in a recording: the
        first onset, then one hit a second. Returns false if the file is too short or silent. */
    bool sliceTake (const juce::AudioBuffer<float>&, double sampleRate, std::vector<Hit>& normal,
                    std::vector<Hit>& accented, bool tonal);

    /** SliceLab's own take: the Analog machine at the take's settings, levels at full and Accent
        at 12 o'clock, at `sampleRate`, laid out like the kit's MIDI file plays it. */
    juce::AudioBuffer<float> renderTake (const Take&, double sampleRate);

    /** Compares every take found in `folder` with SliceLab and writes REPORT.md there. Returns
        the report text. */
    juce::String compare (const juce::File& folder);

    bool isTonal (int voice);
}
