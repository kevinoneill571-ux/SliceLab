// What the audio thread says about each callback, and what the message thread shows of it
// (Phase 2, step 2.2b). Observation only: nothing here decides what plays, what is recorded or
// what is saved. No JUCE, no other SliceLab header.
//
// Ownership
//  - AudioState is written by the audio thread alone, into one copy the processor keeps for it
//    (never built anew in a callback), and published whole once a callback through a
//    LatestValue<AudioState> (Source/LatestValue.h): at the end of a callback that ran, and on
//    the way out of one that missed the data lock.
//  - The message thread is the only reader. It reads into storage it already has and hands
//    callers a TransportSnapshot by value. Nothing else reads the mailbox.
//  - A display snapshot is not a project snapshot: it is the latest value only (states can be
//    skipped, and it can be a callback or more old). Saving, recovery copies, Undo and project
//    changes never read it.
//
// A callback that missed the data lock
// It must not look at anything the lock protects. So it publishes `ran` false, its own counters
// and the capture's state as they are now, and the sequencer part exactly as the last callback
// that ran left it (`sequencerAsOf` says which callback that was).
//
// Counters (AudioCounters)
//  - Lifetime: the processor's. They start at 0 and are never reset: not by prepareToPlay, not by
//    a project change, not by Stop. A reader that wants "since X" keeps the value it saw at X and
//    subtracts.
//  - Wrap: the 64-bit ones cannot wrap in practice (2^64 callbacks). `queueDrops` is the
//    processor's existing 32-bit count and wraps at 2^32; compare it by difference. The two run
//    lengths stop at their largest value instead of wrapping.
//  - `missRun` and `missRunSamples` are the run of missed callbacks going on now: 0 after any
//    callback that ran. `longestMissRun` is the longest ever (never reset).
#pragma once
#include <cstdint>
#include <type_traits>

namespace slicelab
{
struct AudioCounters
{
    uint64_t callbacks = 0;                  // processBlock calls, this one included (so it also numbers the callback)
    uint64_t ran = 0;                        // of those, the ones that got the data lock
    uint64_t dataLockMisses = 0;             // ... and the ones that did not (callbacks = ran + dataLockMisses)
    uint64_t missedSamples = 0;              // samples: the lengths of every callback that missed the data lock, added up
    uint64_t missRunSamples = 0;             // samples: the same for the run of misses going on now
    uint64_t lostNoteOns = 0;                // MIDI note-on messages (velocity > 0) that arrived in callbacks that missed the
                                             // data lock: not played, not recorded, not replayed. (Other messages lost there,
                                             // a pitch wheel say, are not counted.)
    uint64_t captureLockMisses = 0;          // callbacks whose sampler capture missed the capture lock, whatever the sampler was doing
    uint64_t captureLockMissesActive = 0;    // ... of those, the ones with the sampler armed or recording: that block is not in the take
    // Releases a missed callback carried, kept for the next callback that runs (Phase 1.1).
    // kept = applied + discarded + still waiting, always.
    uint64_t deferredReleasesKept = 0;       // note-offs kept (one a channel and key: the same key let go twice in a run counts once)
    uint64_t deferredReleasesApplied = 0;    // note-offs handed to the instruments by a callback that ran
    uint64_t deferredReleasesDiscarded = 0;  // note-offs dropped because the project was replaced before a callback ran
    uint64_t deferredPanicsKept = 0;         // All Notes Off / All Sound Off, the same three ways (one a run)
    uint64_t deferredPanicsApplied = 0;
    uint64_t deferredPanicsDiscarded = 0;
    uint32_t missRun = 0;                    // callbacks: the run of data-lock misses going on now
    uint32_t longestMissRun = 0;             // callbacks: the longest such run so far
    uint32_t queueDrops = 0;                 // recorded events refused by a full queue (getDroppedRecordedInput): not lock misses
    uint32_t deferredReleasesWaiting = 0;    // note-offs kept and not yet applied or discarded
};

/** The sequencer as the last callback that ran left it. Only such a callback writes this. */
struct SequencerSeen
{
    double blockStartBeat = 0.0;             // the beat that callback started at
    double bpm = 0.0;                        // the tempo it played at
    uint64_t missedSamplesBefore = 0;        // samples: the run of missed callbacks just before it (0: none)
    uint32_t missedBefore = 0;               // callbacks: the same run
    uint32_t projectGeneration = 0;          // goes up when the project is replaced (waiting input is dropped then)
    int32_t step = -1;                       // the step shown (-1: stopped)
    int32_t takeState = 0;                   // seq::TakeState: 0 idle, 1 armed, 2 counting in, 3 recording
    int32_t takePattern = 0;                 // the pattern a take records into (meaningful while takeState is not idle)
    int32_t takeSourceKind = -1;             // the take's instrument (seq::LaneKind), -1: none given
    int32_t takeSourceUid = 0;               // ... and its track, for a Tracks take
    bool running = false;                    // the sequencer is playing
    bool hostDriven = false;                 // ... on the host's clock
    bool hostPlaying = false;                // the host said it was playing, with a position
    bool playsSong = false;                  // the arrangement plays, not a pattern
    bool recordFlag = false;                 // Rec is on (a take is armed, counting in or recording)
    bool drumOverdub = false;                // the Drums page's own recording pass is on
};

struct AudioState
{
    AudioCounters counters;
    uint64_t sequencerAsOf = 0;              // the callback (counters.callbacks then) `sequencer` is from; 0: none has run yet
    SequencerSeen sequencer;
    // the sampler's capture, as it is at the end of this callback, whether it ran or not
    int32_t captureState = 0;                // SliceLabProcessor::RecState: 0 idle, 1 armed, 2 recording, 3 done
    int32_t captureLength = 0;               // samples in the take so far
    int32_t blockSamples = 0;                // this callback's length
    bool ran = false;                        // this callback got the data lock
    bool captureTried = false;               // this callback offered audio to the sampler
    bool captureLockMissed = false;          // ... and missed the capture lock

    /** This callback's number, from 1. 0: no callback has published yet (the initial state). */
    uint64_t callback() const noexcept { return counters.callbacks; }
    /** How many callbacks old the sequencer part is (0: this callback ran). */
    uint64_t sequencerAge() const noexcept { return counters.callbacks - sequencerAsOf; }
};

// The audio thread copies one of these a callback; the copy must be a plain memory copy, and making
// one must not be able to allocate, throw or block.
static_assert (std::is_trivially_copyable_v<AudioState> && std::is_trivially_destructible_v<AudioState>);
static_assert (std::is_nothrow_default_constructible_v<AudioState> && std::is_standard_layout_v<AudioState>);
static_assert (sizeof (AudioState) <= 256, "AudioState is copied every callback: keep it to a few cache lines");

/** What the message thread hands out. Built on the message thread, by value. */
struct TransportSnapshot
{
    AudioState audio;                        // the latest state read (the initial state if nothing was published yet)
    bool published = false;                  // some callback has published (audio.callback() != 0)
    bool fresh = false;                      // newer than the snapshot handed out before this one
    uint32_t ticksUnchanged = 0;             // the processor's 20 ms timer ticks since the callback number last moved
    /** A display hint only: no new callback for half a second of timer ticks. It never shows that
        no callback is in flight, and nothing may be decided from it. */
    bool audioSeemsStopped() const noexcept { return ticksUnchanged >= 25; }
};
}
