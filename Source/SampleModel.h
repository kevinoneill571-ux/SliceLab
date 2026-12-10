#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_data_structures/juce_data_structures.h>
#include <vector>

namespace slicelab
{

/** Playback behaviour of a slice, like the MPC's pad "One Shot" / "Note On" setting. */
enum class TriggerMode { oneShot = 0, noteOn = 1 };

/** Pad filter (MPC "Filter" on the pad), a 12 dB/oct state-variable filter. */
enum class FilterType { off = 0, lowPass = 1, highPass = 2, bandPass = 3 };

/** MPC Trim mode loop: plays from the start, then repeats from the loop point while the key is held. */
enum class LoopMode { off = 0, forward = 1, reverse = 2, alternating = 3 };

/** One chop of the sample, with its own playback settings (MPC "Program" pad params). */
struct Slice
{
    int start = 0;   // inclusive, in samples
    int end   = 0;   // exclusive, in samples

    float tuneSemis  = 0.0f;   // -36 .. +36
    float fineCents  = 0.0f;   // -100 .. +100
    float gainDb     = 0.0f;   // -48 .. +12
    float pan        = 0.0f;   // -1 .. +1
    float attackMs   = 0.0f;   // 0 .. 2000
    float decayMs    = 30.0f;  // 0 .. 5000 (release for Note On, end fade for One Shot)
    bool  reverse    = false;
    TriggerMode mode = TriggerMode::oneShot;
    int   muteGroup  = 0;      // 0 = off, 1..16

    // envelope: attack -> hold -> decay down to sustain; decayMs above is the release
    float holdMs     = 0.0f;   // 0 .. 2000
    float envDecayMs = 300.0f; // 0 .. 5000, time to fall from full to the sustain level
    float sustain    = 1.0f;   // 0 .. 1 (1 = no decay stage, the original behaviour)
    float velToLevel = 1.0f;   // 0 .. 1: how much key velocity changes the level

    FilterType filter = FilterType::off;
    float cutoffHz    = 20000.0f;  // 20 .. 20000
    float resonance   = 0.0f;      // 0 .. 1

    LoopMode loopMode   = LoopMode::off;
    int   loopOffset    = 0;       // loop point, in samples from the slice start (loops between it and the end)
    float xfadeMs       = 0.0f;    // 0 .. 500, crossfade across the loop seam
    bool  xfadeEqualPower = true;  // else linear

    int length() const noexcept { return end - start; }
    bool loops() const noexcept { return loopMode != LoopMode::off; }
    void copyPlaybackSettingsFrom (const Slice& o) noexcept
    {
        const int s0 = start, e0 = end;
        *this = o;
        start = s0; end = e0;
    }
};

/** The full editable state: audio plus slice list. Copied as a whole for undo. */
struct SampleData
{
    juce::AudioBuffer<float> audio;
    double sampleRate = 44100.0;
    std::vector<Slice> slices;
    juce::String name, sourceCredit;
    mutable juce::var historyAudio; // immutable audio shared by the session undo entries

    int numSamples() const noexcept { return audio.getNumSamples(); }
    bool hasAudio() const noexcept   { return audio.getNumSamples() > 0; }
};

/** A "track" made by Slice to New Track (like an MPC program): its own copy of the audio and
    chops, plus 128 pads. Each pad plays one chop with its own playback settings. Every track
    listens on its own MIDI channel. */
struct Track
{
    static constexpr int numPads = 128;

    juce::String name;
    int midiChannel = 1;              // 1..16
    /** Pads cut: what a new hit on this track stops. Any pad: whatever the track was playing
        (one sound at a time, the default). Same pad: that pad's last hit. Off: hits overlap. */
    enum class PadsCut { off = 0, samePad = 1, anyPad = 2 };
    PadsCut padsCut = PadsCut::anyPad;
    int uid = 0;                      // stable id for UI caches
    SampleData sample;                // own audio copy; sample.slices are the chops
    std::vector<Slice> pads;          // numPads entries; start/end of the assigned chop + pad settings
    std::vector<int> padChop;         // chop index for each pad, -1 = empty

    bool padHasChop (int pad) const noexcept
    {
        return pad >= 0 && pad < (int) padChop.size() && padChop[(size_t) pad] >= 0
               && pads[(size_t) pad].length() > 0;
    }

    /** Points `pad` at `chop` (-1 clears it), keeping the pad's own playback settings. */
    void assignChop (int pad, int chop)
    {
        if (pad < 0 || pad >= numPads) return;
        auto& p = pads[(size_t) pad];
        if (chop >= 0 && chop < (int) sample.slices.size())
        {
            p.start = sample.slices[(size_t) chop].start;
            p.end   = sample.slices[(size_t) chop].end;
            padChop[(size_t) pad] = chop;
        }
        else
        {
            p.start = p.end = 0;
            padChop[(size_t) pad] = -1;
        }
    }

    /** Chop 1 -> pad 1, chop 2 -> pad 2 ... with each chop's own settings. */
    void assignChopsInOrder()
    {
        pads.assign ((size_t) numPads, Slice{});
        padChop.assign ((size_t) numPads, -1);
        for (int i = 0; i < juce::jmin (numPads, (int) sample.slices.size()); ++i)
        {
            pads[(size_t) i] = sample.slices[(size_t) i];
            padChop[(size_t) i] = i;
        }
    }
};

/** Sorts slices by start, clamps to the buffer and drops empty ones. */
void sanitiseSlices (std::vector<Slice>& slices, int numSamples, int minLength = 1);

/** Builds contiguous slices from a sorted list of boundary positions (0 and length are added). */
std::vector<Slice> slicesFromBoundaries (std::vector<int> boundaries, int numSamples,
                                         const std::vector<Slice>& previous = {});

/** Remaps slice positions after the range [a, b) was replaced by `newLength` samples. */
void remapSlicesForRangeEdit (std::vector<Slice>& slices, int a, int b, int newLength, int newTotalLength);

/** Moves one slice edge, optionally moving the neighbouring edge at a shared boundary. */
std::vector<Slice> movedSliceBoundary (const SampleData& sample, std::vector<Slice> slices, int index,
                                       bool isStart, int position, bool linkSlices, bool snapZero);

/** Moves a position to the nearest zero crossing (on the mono sum) within +-searchRadius. */
int nearestZeroCrossing (const juce::AudioBuffer<float>& audio, int position, int searchRadius = 2048);

juce::ValueTree sliceToTree (const Slice&);
Slice sliceFromTree (const juce::ValueTree&);

} // namespace slicelab
