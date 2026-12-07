#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_data_structures/juce_data_structures.h>
#include <vector>

namespace slicelab
{

/** Playback behaviour of a slice, like the MPC's pad "One Shot" / "Note On" setting. */
enum class TriggerMode { oneShot = 0, noteOn = 1 };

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

    int length() const noexcept { return end - start; }
    void copyPlaybackSettingsFrom (const Slice& o) noexcept
    {
        tuneSemis = o.tuneSemis; fineCents = o.fineCents; gainDb = o.gainDb; pan = o.pan;
        attackMs = o.attackMs; decayMs = o.decayMs; reverse = o.reverse; mode = o.mode; muteGroup = o.muteGroup;
    }
};

/** The full editable state: audio plus slice list. Copied as a whole for undo. */
struct SampleData
{
    juce::AudioBuffer<float> audio;
    double sampleRate = 44100.0;
    std::vector<Slice> slices;
    juce::String name;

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

/** Moves a position to the nearest zero crossing (on the mono sum) within +-searchRadius. */
int nearestZeroCrossing (const juce::AudioBuffer<float>& audio, int position, int searchRadius = 2048);

juce::ValueTree sliceToTree (const Slice&);
Slice sliceFromTree (const juce::ValueTree&);

} // namespace slicelab
