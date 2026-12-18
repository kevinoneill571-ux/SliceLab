// SliceLabProcessor, part 2: recording takes into patterns, the Drums, Tracks and Bass pages' working
// patterns, erasing steps, and the sequencer's edits and events. (Audio, voices, undo history and
// saving are in PluginProcessor.cpp; tracks, programs and the library in ProcessorLibrary.cpp.)
#include "PluginProcessor.h"
#include "StemExport.h"
#include "SampleOps.h"
#include "ProcessorDetail.h"
#include <cstring>
#include <cmath>
#include <unordered_set>

using namespace slicelab;
using namespace slicelab::processor_detail;

namespace
{
    /** A Rec take into a page's working pattern runs for the Rec menu's take length: an empty pattern
        takes that length, and a shorter one with steps grows to it (repeating what it has). */
    void fitWorkToTake (seq::Sequencer& s, seq::Pattern& work)
    {
        const int bars = juce::jlimit (1, 16, s.takeBars.load());
        const int steps = juce::roundToInt (bars * seq::kBeatsPerBar / seq::stepBeats (work.stepSize));
        if (seq::partsOf (work).empty() || steps > work.length) seq::resizeRepeating (work, steps);
    }
}

void SliceLabProcessor::recordHit (seq::LaneKind kind, int index, int uid, int note, bool off, float velocity)
{
    if (eraseHeld.load (std::memory_order_relaxed))
    {
        if (! off) holdErasePad (kind, index, uid);   // while erasing, pads erase instead of recording
        return;
    }
    if (! sequencer.recording.load (std::memory_order_relaxed) || ! sequencer.isRunning() || sequencer.playsSong()) return;
    if (const auto source = sequencer.getRecordingSource(); source
        && (source->kind != kind || (kind == seq::LaneKind::trackPad && source->trackUid != uid))) return;
    const double beat = sequencer.beatAt (midiOffset);
    const int quantize = sequencer.quantizeOn.load() ? sequencer.quantizeDivision.load() : 0;
    if (! sequencer.takeAccepts (beat, quantize) && ! (off && kind == seq::LaneKind::bass)) return;
    if (kind != seq::LaneKind::bass && kind != seq::LaneKind::drum && (index < 0 || index >= kMaxSlices)) return;
    if (kind == seq::LaneKind::bass && note >= 0 && note < 128)
    {
        // a bass note goes in at the pitch you heard (the Octave dial's turn included), so the
        // pattern keeps it when the dial turns later; its note-off finds the pitch its note-on took
        if (! off) bassRecordedAs[(size_t) note] = (uint8_t) juce::jlimit (0, 127, note + bassDialShift());
        note = bassRecordedAs[(size_t) note];
    }
    const juce::AbstractFifo::ScopedWrite w (recFifo, 1);
    if (w.blockSize1 < 1) { droppedRecordedInput.fetch_add (1, std::memory_order_relaxed); return; }
    auto& h = recHits[(size_t) w.startIndex1];
    h.kind = kind;
    h.index = index;
    h.trackUid = uid;
    h.note = note;
    h.off = off;
    h.beat = beat - sequencer.takeOrigin();
    h.pattern = sequencer.takePattern();
    h.velocity = velocity;
}

int SliceLabProcessor::deleteLastTake()
{
    const HistoryEdit history (*this);
    const int idx = sequencer.lastTake.load();
    if (idx < 0 || idx >= sequencer.patternCount()) return -1;
    sequencer.stopTake();
    drainRecordedHits();   // hits still on their way go in first, then everything goes
    editSequencer ([idx] (seq::Sequencer& s)
    {
        s.deletePattern (idx);
        s.current = idx;   // stay on it: the next Rec records into the same slot
    });
    return idx;
}

int SliceLabProcessor::startRecordingTake (juce::String& error, std::optional<seq::RecordingSource> source)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (! source) { error = "Pick a track to record."; return -1; }   // chops are recorded on a track of their own
    if (source->kind == seq::LaneKind::trackPad && trackIndexForUid (source->trackUid) < 0)
    {
        error = "Select a track before recording a pattern.";
        return -1;
    }
    drainRecordedHits();
    settleWorkFit();
    auto before = makeStateTree (true);
    int target = -1;
    if (source->kind == seq::LaneKind::trackPad && sequencer.trackWorkMode.load() && source->trackUid == sequencer.trackWorkUid.load())
    {
        // the Tracks page: the track's pads overdub its working pattern as it loops, keeping what's
        // there, until Rec again (as on the Drums page; Shift+Rec saves it as a new pattern)
        target = sequencer.trackWorkIndex();
        fitWorkForTake (target);
        editSequencer ([&] (seq::Sequencer& s) { s.startTake (target, source); }, false);
    }
    else if (source->kind == seq::LaneKind::bass && sequencer.bassWorkMode.load())
    {
        // the Bass page: what you play overdubs its working pattern as it loops, keeping what's
        // there, until Rec again (as on the Drums page; Shift+Rec saves it as a new pattern)
        target = sequencer.bassWorkIndex();
        fitWorkForTake (target);
        editSequencer ([&] (seq::Sequencer& s) { s.startTake (target, source); }, false);
    }
    else editSequencer ([&] (seq::Sequencer& s)
    {
        // the pattern on screen if it's empty, else the first empty one: each take gets its own pattern
        target = s.emptyPatternSlot (s.current.load());
        if (target < 0) return;
        auto& p = s.claim (target);
        p = seq::Pattern{};
        if (source->kind == seq::LaneKind::drum) p.lanes = seq::Sequencer::defaultLanes();
        p.stepSize = seq::sixteenth;
        p.length = juce::jlimit (1, seq::kMaxSteps, juce::jlimit (1, 16, s.takeBars.load()) * 16);
        if (source && source->kind == seq::LaneKind::drum) p.drumMachine = drums.isHybrid() ? 1 : 0;
        s.startTake (target, source);
    }, false);
    if (target >= 0)
    {
        takeHistoryStart = std::move (before);
        ++takeHistoryId;
    }
    if (target < 0) error = "This set has the most patterns it can hold (" + juce::String (seq::kMaxPatterns) + "). Delete one to record a new take.";
    return target;
}

void SliceLabProcessor::startDrumRecording()
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (viewMode.load() != kDrumPage || sequencer.isDrumOverdub()) return;
    drainDrumRecording();
    overdubHistoryStart = makeStateTree (true);
    fitDrumWorkToTake();
    sequencer.startDrumOverdub();
}

void SliceLabProcessor::fitDrumWorkToTake()
{
    // as Rec on Tracks and Bass: an empty pattern takes the Rec menu's take length, a shorter one grows to it
    fitWorkForTake (sequencer.drumWorkIndex());
}

void SliceLabProcessor::fitWorkForTake (int workIndex)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    settleWorkFit();
    workFit = {};
    WorkFit fit;
    bool grew = false;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        if (workIndex == sequencer.drumWorkIndex()) syncDrumWorkLocked();
        else syncTrackWorkLocked();
        auto& work = workIndex == sequencer.drumWorkIndex() ? sequencer.drumWork
                   : workIndex == sequencer.bassWorkIndex() ? sequencer.bassWork : sequencer.trackWork;
        fit.original = work;
        fitWorkToTake (sequencer, work);
        grew = work.length != fit.original.length;
        mirrorWorkLocked();
    }
    ++seqVersion;
    if (! grew) return;
    // The pattern changed before anything was played into it: a change (a save now holds the longer
    // pattern), and one that is given back if the pass ends with nothing recorded (settleWorkFit).
    fit.active = true;
    fit.workIndex = workIndex;
    fit.trackUid = sequencer.trackWorkUid.load();
    fit.markBefore = editMark;
    editMark = fit.mark = ++lastEditMark;
    workFit = std::move (fit);
}

void SliceLabProcessor::settleWorkFit()
{
    if (! workFit.active) return;
    const bool drumsPass = workFit.workIndex == sequencer.drumWorkIndex();
    if (drumsPass ? sequencer.isDrumOverdub() : sequencer.getTakeState() != seq::TakeState::idle) return;   // still going
    auto fit = std::move (workFit);
    workFit = {};
    // anything recorded or edited since: the longer pattern stays (it is part of that change)
    if (editMark != fit.mark) return;
    bool restored = false;
    editSequencer ([&] (seq::Sequencer& s)
    {
        auto& work = drumsPass ? s.drumWork : fit.workIndex == s.bassWorkIndex() ? s.bassWork : s.trackWork;
        if (fit.workIndex == s.trackWorkIndex() && s.trackWorkUid.load() != fit.trackUid) return;   // another track's now
        if (drumsPass && work.drumMachine != fit.original.drumMachine) return;                      // the other machine's
        if (work.length == fit.original.length) return;
        work = fit.original;
        restored = true;
    }, false);
    if (restored) editMark = fit.markBefore;   // as it was: nothing was recorded, so nothing changed
}

void SliceLabProcessor::recordNewDrumPattern()
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (viewMode.load() != kDrumPage || sequencer.isDrumOverdub()) return;
    drainDrumRecording();
    auto before = makeStateTree (true);   // Undo goes back to the pattern you were on
    const bool newPattern = ! seq::partsOf (sequencer.drumWork).empty();
    if (newPattern) startNewWorkPattern (false);
    fitDrumWorkToTake();
    if (newPattern) workFit = {};   // a new pattern was made for the take: it stays (Phase 2 decides Rec's lifecycle)
    sequencer.startDrumOverdub();
    overdubHistoryStart = std::move (before);
}

void SliceLabProcessor::stopDrumRecording()
{
    const std::lock_guard<std::recursive_mutex> queues (recordingQueues);
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        sequencer.stopDrumOverdub();
    }
    drainDrumRecording();
}

void SliceLabProcessor::stopPatternInput()
{
    // Wait on the consumer side for processBlock to publish its last admitted writes.
    // Once stopped, subsequent callbacks cannot append while the queues are drained.
    const juce::SpinLock::ScopedLockType lock (dataLock);
    sequencer.stopTake();
    sequencer.stopDrumOverdub();
    eraseHeld = false;
    numErasePads = 0;
}

void SliceLabProcessor::finishRecording()
{
    const std::lock_guard<std::recursive_mutex> queues (recordingQueues);
    stopPatternInput();
    drainRecordedHits();
    drainErased();
    endEraseHistory();
    drainDrumRecording();
    settleWorkFit();
}

void SliceLabProcessor::serviceRecording()
{
    // the timer: skipped while a save on another thread is reading the queues (next time)
    std::unique_lock<std::recursive_mutex> queues (recordingQueues, std::try_to_lock);
    if (! queues.owns_lock()) return;
    drainRecordedHits();
    drainErased();
    drainDrumRecording();
    settleWorkFit();
}

// A take can end, a track selection can change or a machine can switch before a drain.
// Apply to the producer's work, mirror it once per group, then restore the foreground.
void SliceLabProcessor::applyHits (seq::Sequencer& s, const std::vector<seq::RecordedHit>& got)
{
    const int shown = s.trackWorkUid.load();
    bool track = false, bassChanged = false;
    for (const auto& h : got)
    {
        if (s.patternAt (h.pattern) == nullptr || h.pattern == s.drumWorkIndex()) continue;
        if (h.kind == seq::LaneKind::trackPad && h.trackUid <= 0) continue;
        if (h.pattern == s.trackWorkIndex())
        {
            if (h.kind != seq::LaneKind::trackPad) continue;
            if (h.trackUid != s.trackWorkUid.load())
            {
                if (track) mirrorRecordedWork (s, h.pattern);
                s.selectTrackWork (h.trackUid);
            }
            track = true;
        }
        if (h.pattern == s.bassWorkIndex())
        {
            if (h.kind != seq::LaneKind::bass) continue;
            bassChanged = true;
        }
        s.applyRecordedHit (h);
    }
    if (track) mirrorRecordedWork (s, s.trackWorkIndex());
    if (bassChanged) mirrorRecordedWork (s, s.bassWorkIndex());
    s.selectTrackWork (shown);
}

bool SliceLabProcessor::applyErases (seq::Sequencer& s, const std::vector<seq::EraseRequest>& got)
{
    const int shown = s.trackWorkUid.load(), machine = s.drumWorkMachine.load();
    bool changed = false, track = false, drumsChanged = false, bassChanged = false;
    for (const auto& e : got)
    {
        if (e.pattern == s.trackWorkIndex())
        {
            if (e.kind != seq::LaneKind::trackPad || e.trackUid <= 0) continue;
            if (e.trackUid != s.trackWorkUid.load())
            {
                if (track) mirrorRecordedWork (s, e.pattern);
                track = false;
                s.selectTrackWork (e.trackUid);
            }
        }
        if (e.pattern == s.drumWorkIndex() && e.machine != s.drumWorkMachine.load())
        {
            if (drumsChanged) mirrorRecordedWork (s, e.pattern);
            drumsChanged = false;
            s.selectDrumWork (e.machine);
        }
        if (! s.eraseStep (e)) continue;
        changed = true;
        track |= e.pattern == s.trackWorkIndex();
        drumsChanged |= e.pattern == s.drumWorkIndex();
        bassChanged |= e.pattern == s.bassWorkIndex();
    }
    if (track) mirrorRecordedWork (s, s.trackWorkIndex());
    if (drumsChanged) mirrorRecordedWork (s, s.drumWorkIndex());
    if (bassChanged) mirrorRecordedWork (s, s.bassWorkIndex());
    s.selectTrackWork (shown);
    s.selectDrumWork (machine);
    return changed;
}

bool SliceLabProcessor::applyOverdubHits (seq::Sequencer& s, const std::vector<OverdubHit>& got)
{
    const int shown = s.drumWorkMachine.load();
    auto& pat = s.drumWork;
    bool changed = false;
    auto laneFor = [&pat] (seq::LaneKind kind, int index) -> seq::Lane*
    {
        for (auto& l : pat.lanes)
            if (l.kind == kind && (kind == seq::LaneKind::accent || l.index == index)) return &l;
        if (pat.lanes.size() >= (size_t) seq::kMaxLanes) return nullptr;
        seq::Lane l;
        l.kind = kind;
        l.index = kind == seq::LaneKind::accent ? 0 : index;
        if (kind == seq::LaneKind::accent) { pat.lanes.insert (pat.lanes.begin(), l); return &pat.lanes.front(); }
        pat.lanes.push_back (l);
        return &pat.lanes.back();
    };
    auto set = [&changed] (seq::Lane* lane, int step)
    {
        if (lane == nullptr || lane->steps[(size_t) step].on) return;
        lane->steps[(size_t) step].on = true;
        changed = true;
    };
    bool any = false;
    for (const auto& h : got)
    {
        if (h.step < 0 || h.step >= seq::kMaxSteps) continue;
        if (h.machine != s.drumWorkMachine.load())
        {
            if (changed) mirrorRecordedWork (s, s.drumWorkIndex());
            any |= changed;
            changed = false;
            s.selectDrumWork (h.machine);
        }
        set (laneFor (seq::LaneKind::drum, h.voice), h.step);
        if (h.accent) set (laneFor (seq::LaneKind::accent, 0), h.step);
    }
    if (changed) mirrorRecordedWork (s, s.drumWorkIndex());
    s.selectDrumWork (shown);
    return any || changed;
}

void SliceLabProcessor::drainDrumRecording (int limit)
{
    const std::lock_guard<std::recursive_mutex> queues (recordingQueues);
    if (const int n = limit < 0 ? overdubFifo.getNumReady() : limit; n > 0)
    {
        std::vector<OverdubHit> got;
        {
            const juce::AbstractFifo::ScopedRead r (overdubFifo, n);
            for (int i = 0; i < r.blockSize1; ++i) got.push_back (overdubHits[(size_t) (r.startIndex1 + i)]);
            for (int i = 0; i < r.blockSize2; ++i) got.push_back (overdubHits[(size_t) (r.startIndex2 + i)]);
        }
        splitOpenHistoryEdit();   // an edit being dragged: what it changed so far is its own step
        bool changed = false;
        editSequencer ([&got, &changed] (seq::Sequencer& s) { changed = applyOverdubHits (s, got); }, false);
        // the set has changed now, not when the pass ends (unsaved work, a recovery copy)
        if (changed)
        {
            // the pass's undo step goes back to before its pattern grew for it
            if (workFit.active && workFit.workIndex == sequencer.drumWorkIndex())
            {
                if (overdubStartMark == 0) overdubStartMark = workFit.markBefore;
                workFit = {};
            }
            markPassChanged (overdubStartMark);
        }
        rebaseOpenHistoryEdit();
    }
    if (! sequencer.isDrumOverdub())   // the pass ended (Rec, Stop or another page)
    {
        settleWorkFit();
        endDrumRecordingHistory();
    }
}

void SliceLabProcessor::endDrumRecordingHistory()
{
    if (! overdubHistoryStart.isValid()) return;
    auto after = makeStateTree (true);
    if (! overdubHistoryStart.getChildWithName ("SEQUENCER").isEquivalentTo (after.getChildWithName ("SEQUENCER")))
    {
        // a pass whose hits moved the mark keeps it: the set is as it was at its last hit (a save
        // since then still holds all of it)
        const auto mark = overdubStartMark != 0 ? editMark : 0;
        pushUndo ({ recordedBefore (overdubHistoryStart, after), std::move (after), -1, overdubStartMark, mark });
        trimHistory();
    }
    overdubHistoryStart = juce::ValueTree{};
    overdubStartMark = 0;
}

namespace
{
    // Which working pattern: track `uid`'s pads (uid > 0), the bass (0), or the drums of a machine
    // (drumsUid (0) Analog, drumsUid (1) Hybrid).
    constexpr int drumsUid (int machine) noexcept { return -1 - machine; }
    constexpr int drumsMachine (int uid) noexcept { return -1 - uid; }

    // the working pattern's own lanes
    bool ownLane (const seq::Lane& lane, int uid) noexcept
    {
        if (uid < 0) return lane.kind == seq::LaneKind::drum || lane.kind == seq::LaneKind::accent;
        return uid > 0 ? lane.kind == seq::LaneKind::trackPad && lane.trackUid == uid : lane.kind == seq::LaneKind::bass;
    }
    bool ownPart (const seq::PatternPart& part, int uid) noexcept
    {
        if (uid < 0) return part.kind == seq::RowKind::drums;
        return uid > 0 ? part.kind == seq::RowKind::track && part.trackUid == uid : part.kind == seq::RowKind::bass;
    }
    // a pattern slot holding another instrument's part (or the other drum machine's): not this
    // working pattern's any more
    bool heldByOther (const seq::Pattern& p, int uid)
    {
        const auto parts = seq::partsOf (p);
        if (uid < 0 && ! parts.empty() && seq::drumMachineOf (p) != drumsMachine (uid)) return true;
        return std::any_of (parts.begin(), parts.end(), [uid] (const seq::PatternPart& part) { return ! ownPart (part, uid); });
    }
    seq::Pattern ownCopy (const seq::Pattern& p, int uid)
    {
        auto copy = p;
        std::erase_if (copy.lanes, [uid] (const seq::Lane& lane) { return ! ownLane (lane, uid); });
        copy.drumDraft = false;
        if (uid >= 0) copy.cutoff.fill (-1);   // the filter automation belongs to the drums
        copy.drumMachine = uid < 0 ? drumsMachine (uid) : 0;
        return copy;
    }

    void mirrorWork (seq::Sequencer& s, const seq::Pattern& work, std::atomic<int>& from, int uid)
    {
        auto copy = ownCopy (work, uid);
        const auto parts = seq::partsOf (copy);
        const bool content = std::any_of (parts.begin(), parts.end(), [uid] (const seq::PatternPart& part) { return ownPart (part, uid); });
        int slot = from.load();
        if (slot >= s.patternCount() || (slot >= 0 && heldByOther (s.patterns[(size_t) slot], uid))) slot = -1;
        if (slot < 0)
        {
            if (! content) { from = -1; return; }   // nothing yet: no slot taken
            slot = s.emptyPatternSlot();
            if (slot < 0) return;                    // the most patterns a set can have: it stays on this page
            if (s.lastTake.load() == slot) s.lastTake = -1;   // Delete take no longer means this pattern
        }
        auto& dest = s.claim (slot);
        if (! content)
        {
            // emptied (Clear, or Undo back to nothing): the slot is an empty pattern again
            auto fresh = seq::emptyLike (copy);
            fresh.lanes = seq::Sequencer::defaultLanes();
            fresh.drumMachine = copy.drumMachine;
            dest = std::move (fresh);
        }
        else
        {
            if (uid == 0) copy.bassSound = dest.bassSound;   // a bassline's own sound stays with it
            dest = std::move (copy);
        }
        from = slot;
    }

    void reloadWork (seq::Sequencer& s, seq::Pattern& work, std::atomic<int>& from, int uid)
    {
        const int slot = from.load();
        if (slot < 0 || slot >= s.patternCount())
        {
            mirrorWork (s, work, from, uid);   // not in a slot yet (a set saved before this): it takes one
            return;
        }
        const auto& p = s.patterns[(size_t) slot];
        if (heldByOther (p, uid))
        {
            // its slot went to another instrument: a new, empty one
            work = seq::emptyLike (work);
            if (uid < 0) work.lanes = seq::Sequencer::defaultLanes();
            from = -1;
            return;
        }
        auto copy = ownCopy (p, uid);
        copy.bassSound.reset();
        if (uid < 0 && copy.lanes.empty()) copy.lanes = seq::Sequencer::defaultLanes();
        work = std::move (copy);
    }

    //==========================================================================
    // What the Drums, Tracks and Bass pages do to their working pattern, written once. A page's
    // working pattern is a Work: the pattern, the slot it's saved as (-1: none yet), and whose it is
    // (uid: a track's pads, 0 the bass, drumsUid() a drum machine).
    struct Work
    {
        seq::Pattern& pattern;
        std::atomic<int>& from;
        int uid;
    };
    Work drumWorkOf (seq::Sequencer& s)  { return { s.drumWork, s.drumWorkFrom, drumsUid (s.drumWorkMachine.load()) }; }
    Work bassWorkOf (seq::Sequencer& s)  { return { s.bassWork, s.bassWorkFrom, 0 }; }
    Work trackWorkOf (seq::Sequencer& s) { return { s.trackWork, s.trackWorkFrom, s.trackWorkUid.load() }; }

    /** Clear and Start new pattern: an empty pattern, keeping its length, step size and swing. */
    void emptyWork (const Work& w)
    {
        w.pattern = seq::emptyLike (w.pattern);
        if (w.uid < 0) w.pattern.lanes = seq::Sequencer::defaultLanes();
    }

    /** Opens pattern slot `index` on the page: its own part only, playing the knobs as they are. */
    void loadWorkFrom (const Work& w, const seq::Pattern& saved, int index)
    {
        auto copy = ownCopy (saved, w.uid);
        copy.bassSound.reset();
        if (w.uid < 0 && copy.lanes.empty()) copy.lanes = seq::Sequencer::defaultLanes();
        w.pattern = std::move (copy);
        w.from = index;
    }

    /** Duplicate: a copy of the page's pattern as a new one, and that's the one the page is on now
        (the one copied stays as it was). -1, with `error` set, if it's empty or no slot is free. */
    int captureWork (seq::Sequencer& s, const Work& w, juce::String& error, const juce::String& emptyMessage)
    {
        const auto parts = seq::partsOf (w.pattern);
        if (std::none_of (parts.begin(), parts.end(), [&w] (const seq::PatternPart& part) { return ownPart (part, w.uid); }))
        {
            error = emptyMessage;
            return -1;
        }
        const int slot = s.emptyPatternSlot();
        if (slot < 0)
        {
            error = "This set has the most patterns it can hold (" + juce::String (seq::kMaxPatterns) + "). Delete one first.";
            return -1;
        }
        s.claim (slot) = ownCopy (w.pattern, w.uid);
        w.from = slot;
        if (s.lastTake.load() == slot) s.lastTake = -1;
        return slot;
    }

    /** Coming to or leaving a page: a pattern playing stops (not the Grid, nor a take). */
    void stopPatternPlayback (seq::Sequencer& s)
    {
        if (s.toolbarTarget() == 0 && s.isInternalPlay() && s.getTakeState() == seq::TakeState::idle && ! s.playsSong())
            s.setInternalPlay (false);
    }
}

int SliceLabProcessor::captureDrumPattern (juce::String& error)
{
    drainRecordedHits();
    int slot = -1;
    editSequencer ([&] (seq::Sequencer& s) { slot = captureWork (s, drumWorkOf (s), error, "Add drum steps before saving a drum pattern."); });
    return slot;
}

bool SliceLabProcessor::loadDrumWork (int index)
{
    if (index < 0 || index >= sequencer.patternCount()) return false;
    // a pattern of the other machine: switch the Drums page to that machine first (the pattern you
    // were on stays in its own machine's place)
    if (const int machine = seq::drumMachineOf (sequencer.patterns[(size_t) index]); machine != (drums.isHybrid() ? 1 : 0))
        if (auto* hybrid = apvts.getParameter ("drum_hybrid"))
            hybrid->setValueNotifyingHost (machine == 1 ? 1.0f : 0.0f);
    editSequencer ([index] (seq::Sequencer& s)
    {
        const auto saved = s.patterns[(size_t) index];
        s.selectDrumWork (seq::drumMachineOf (saved));   // into its own machine's working pattern
        loadWorkFrom (drumWorkOf (s), saved, index);
    });
    return true;
}

void SliceLabProcessor::clearDrumWork()
{
    // it stays the same pattern: Clear empties that pattern (Start new pattern makes a new one)
    editSequencer ([] (seq::Sequencer& s) { emptyWork (drumWorkOf (s)); });
}

void SliceLabProcessor::setDrumWorkMode (bool on)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (sequencer.drumWorkMode.load() == on) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    // the working pattern only plays on the Drums page: leaving it (or coming to it) stops pattern playback
    // (the Grid, though, keeps playing: the working pattern plays along with it)
    stopPatternPlayback (sequencer);
    syncDrumWorkLocked();
    sequencer.drumWorkMode = on;
    if (on)
    {
        reloadDrumWorkLocked();   // as its pattern is now (the Seq or Grid page may have changed it)
        // its length is yours: the Grid loop doesn't change it (Length, a step in a greyed bar, or Rec's take length)
    }
    ++seqVersion;
}

int SliceLabProcessor::captureBassPattern (juce::String& error)
{
    drainRecordedHits();
    // a bassline that came with its own sound (pulled from another set) keeps one: the knobs as they are now
    std::optional<BassSynth::Sound> sound;
    if (const int from = sequencer.bassWorkFrom.load(); from >= 0 && from < sequencer.patternCount() && sequencer.patterns[(size_t) from].bassSound)
        sound = BassSynth::captureSound (apvts, bassPresetName);
    // a copy, as a new pattern; the working pattern stays as it is (and keeps playing if it was)
    int slot = -1;
    editSequencer ([&] (seq::Sequencer& s)
    {
        slot = captureWork (s, bassWorkOf (s), error, "Add bass notes before saving a bass pattern.");
        if (slot >= 0) s.patterns[(size_t) slot].bassSound = sound;
    });
    return slot;
}

bool SliceLabProcessor::loadBassWork (int index)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (index < 0 || index >= sequencer.patternCount()) return false;
    std::optional<BassSynth::Sound> sound;
    editSequencer ([index, &sound] (seq::Sequencer& s)
    {
        sound = s.patterns[(size_t) index].bassSound;   // the working pattern plays the knobs as they are
        loadWorkFrom (bassWorkOf (s), s.patterns[(size_t) index], index);
    });
    if (sound)
    {
        BassSynth::applySound (*sound, apvts);   // the knobs go to the sound it came with
        if (sound->preset.isNotEmpty()) bassPresetName = sound->preset;
    }
    return true;
}

void SliceLabProcessor::clearBassWork()
{
    // it stays the same pattern: Clear empties that pattern (Start new pattern makes a new one)
    editSequencer ([] (seq::Sequencer& s) { emptyWork (bassWorkOf (s)); });
}

void SliceLabProcessor::setBassWorkMode (bool on)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (sequencer.bassWorkMode.load() == on) return;
    if (! on) drainRecordedHits();   // the last notes recorded go into its pattern slot before the page closes
    const juce::SpinLock::ScopedLockType lock (dataLock);
    // as on the Drums page: coming or going stops a pattern playing (not the Grid, nor a take)
    stopPatternPlayback (sequencer);
    if (! on && sequencer.getTakeState() != seq::TakeState::idle && sequencer.takePattern() == sequencer.bassWorkIndex())
        sequencer.stopTake();   // a take into the working pattern ends with the page
    sequencer.bassWorkMode = on;
    reloadBassWorkLocked();   // as its pattern slot is now
    ++seqVersion;
}

bool SliceLabProcessor::syncTrackWorkLocked()
{
    const int index = currentTrack.load();
    const int uid = index >= 0 && index < (int) tracks.size() ? tracks[(size_t) index]->uid : 0;
    // not while a take records into the working pattern: it stays the track it began on
    if (sequencer.getTakeState() != seq::TakeState::idle && sequencer.takePattern() == sequencer.trackWorkIndex()) return false;
    if (! sequencer.selectTrackWork (uid)) return false;
    reloadTrackWorkLocked();   // as its pattern slot is now
    return true;
}

void SliceLabProcessor::mirrorRecordedWork (seq::Sequencer& s, int index)
{
    if (index == s.drumWorkIndex()) mirrorWork (s, s.drumWork, s.drumWorkFrom, drumsUid (s.drumWorkMachine.load()));
    if (index == s.trackWorkIndex() && s.trackWorkUid.load() > 0) mirrorWork (s, s.trackWork, s.trackWorkFrom, s.trackWorkUid.load());
    if (index == s.bassWorkIndex()) mirrorWork (s, s.bassWork, s.bassWorkFrom, 0);
}

void SliceLabProcessor::mirrorWorkLocked()
{
    auto& s = sequencer;
    if (s.drumWorkMode.load()) mirrorRecordedWork (s, s.drumWorkIndex());
    if (s.trackWorkMode.load()) mirrorRecordedWork (s, s.trackWorkIndex());
    if (s.bassWorkMode.load()) mirrorRecordedWork (s, s.bassWorkIndex());
}

void SliceLabProcessor::reloadTrackWorkLocked()
{
    auto& s = sequencer;
    if (s.trackWorkMode.load() && s.trackWorkUid.load() > 0) reloadWork (s, s.trackWork, s.trackWorkFrom, s.trackWorkUid.load());
}

void SliceLabProcessor::reloadDrumWorkLocked()
{
    auto& s = sequencer;
    if (s.drumWorkMode.load()) reloadWork (s, s.drumWork, s.drumWorkFrom, drumsUid (s.drumWorkMachine.load()));
}

void SliceLabProcessor::reloadBassWorkLocked()
{
    auto& s = sequencer;
    if (s.bassWorkMode.load()) reloadWork (s, s.bassWork, s.bassWorkFrom, 0);
}

int SliceLabProcessor::recordNewPattern (juce::String& error, seq::RecordingSource source)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (source.kind == seq::LaneKind::trackPad && trackIndexForUid (source.trackUid) < 0)
    {
        error = "Select a track before recording a pattern.";
        return -1;
    }
    drainRecordedHits();
    syncTrackWork();
    auto before = makeStateTree (true);   // Undo goes back to the pattern you were on
    const auto* work = sequencer.workPattern();
    const bool newPattern = work != nullptr && ! seq::partsOf (*work).empty();
    if (newPattern) startNewWorkPattern (false);
    const int target = startRecordingTake (error, source);
    if (target >= 0) takeHistoryStart = std::move (before);
    if (newPattern) workFit = {};   // a new pattern was made for the take: it stays (Phase 2 decides Rec's lifecycle)
    return target;
}

void SliceLabProcessor::startNewWorkPattern (bool recordHistory)
{
    editSequencer ([] (seq::Sequencer& s)
    {
        auto fresh = [] (const Work& w)
        {
            emptyWork (w);
            w.from = -1;   // before the mirror: the pattern it was keeps its steps
        };
        if (s.drumWorkMode.load()) fresh (drumWorkOf (s));
        else if (s.trackWorkMode.load()) fresh (trackWorkOf (s));
        else if (s.bassWorkMode.load()) fresh (bassWorkOf (s));
    }, recordHistory);
}

int SliceLabProcessor::pagePatternIndex() const noexcept
{
    const auto& s = sequencer;
    if (s.drumWorkMode.load()) return s.drumWorkFrom.load();
    if (s.bassWorkMode.load()) return s.bassWorkFrom.load();
    if (s.trackWorkMode.load()) return s.trackWorkFrom.load();
    return s.patternIndex (s.current.load());
}

bool SliceLabProcessor::editPagePattern (const std::function<void (seq::Sequencer&, int)>& fn)
{
    drainRecordedHits();
    const int index = pagePatternIndex();
    if (index < 0 || index >= sequencer.patternCount()) return false;
    editSequencer ([this, index, &fn] (seq::Sequencer& s)
    {
        fn (s, index);
        // the page's working copy takes the change (before it's copied back into the pattern)
        reloadDrumWorkLocked();
        reloadBassWorkLocked();
        reloadTrackWorkLocked();
    });
    return true;
}

int SliceLabProcessor::quantizePagePattern()
{
    int moved = -1;
    const int division = sequencer.quantizeDivision.load();
    editPagePattern ([&moved, division] (seq::Sequencer& s, int index) { moved = s.quantizePattern (index, division); });
    return moved;
}

bool SliceLabProcessor::deletePagePattern()
{
    return editPagePattern ([] (seq::Sequencer& s, int index) { s.deletePattern (index); });
}

void SliceLabProcessor::syncTrackWork()
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    const int index = currentTrack.load();
    const int uid = index >= 0 && index < (int) tracks.size() ? tracks[(size_t) index]->uid : 0;
    if (uid == sequencer.trackWorkUid.load()) return;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        if (! syncTrackWorkLocked()) return;
    }
    ++seqVersion;
}

int SliceLabProcessor::captureTrackPattern (juce::String& error)
{
    drainRecordedHits();
    syncTrackWork();
    const juce::String empty ("Record or add pad steps before saving a track pattern.");
    if (sequencer.trackWorkUid.load() <= 0) { error = empty; return -1; }
    int slot = -1;
    editSequencer ([&] (seq::Sequencer& s) { slot = captureWork (s, trackWorkOf (s), error, empty); });
    return slot;
}

bool SliceLabProcessor::loadTrackWork (int index)
{
    if (index < 0 || index >= sequencer.patternCount()) return false;
    bool loaded = false;
    editSequencer ([index, &loaded] (seq::Sequencer& s)
    {
        if (s.trackWorkUid.load() <= 0) return;
        loadWorkFrom (trackWorkOf (s), s.patterns[(size_t) index], index);
        loaded = true;
    });
    return loaded;
}

void SliceLabProcessor::clearTrackWork()
{
    // it stays the same pattern: Clear empties that pattern (Start new pattern makes a new one)
    editSequencer ([] (seq::Sequencer& s) { emptyWork (trackWorkOf (s)); });
}

void SliceLabProcessor::setTrackWorkMode (bool on)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (sequencer.trackWorkMode.load() == on) return;
    if (! on) drainRecordedHits();   // the last hits recorded go into its pattern slot before the page closes
    const juce::SpinLock::ScopedLockType lock (dataLock);
    stopPatternPlayback (sequencer);
    if (! on && sequencer.getTakeState() != seq::TakeState::idle && sequencer.takePattern() == sequencer.trackWorkIndex())
        sequencer.stopTake();   // a take into the working pattern ends with the page
    syncTrackWorkLocked();
    sequencer.trackWorkMode = on;
    reloadTrackWorkLocked();   // as its pattern slot is now
    ++seqVersion;
}

bool SliceLabProcessor::syncDrumWorkLocked()
{
    // Each machine has its own working pattern: picking the other machine brings its beat
    // forward (a fresh one the first time), and the one you leave keeps its steps for later.
    if (! sequencer.selectDrumWork (drums.isHybrid() ? 1 : 0)) return false;
    reloadDrumWorkLocked();   // as its pattern is now
    return true;
}

void SliceLabProcessor::syncDrumWorkMachine()
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if ((drums.isHybrid() ? 1 : 0) == sequencer.drumWorkMachine.load()) return;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        if (! syncDrumWorkLocked()) return;
    }
    ++seqVersion;
}

void SliceLabProcessor::holdErasePad (seq::LaneKind kind, int index, int uid)
{
    ErasePad pad { kind, kind == seq::LaneKind::bass ? 0 : index, uid, eraseChannel, eraseNote, -1 };
    queueErase (pad);
    if (pad.note < 0) return;   // a one-off (a drum name clicked on screen): just the step it landed on
    for (int i = 0; i < numErasePads; ++i)
        if (const auto& p = erasePads[(size_t) i]; p.channel == pad.channel && p.note == pad.note
                                                   && p.kind == pad.kind && p.index == pad.index && p.trackUid == pad.trackUid)
        {
            erasePads[(size_t) i] = pad;
            return;
        }
    if (numErasePads < (int) erasePads.size()) erasePads[(size_t) numErasePads++] = pad;
}

void SliceLabProcessor::releaseErasePad (int channel, int note)
{
    for (int i = numErasePads; --i >= 0;)   // every lane the note held (a channel several tracks listen on)
        if (erasePads[(size_t) i].channel == channel && erasePads[(size_t) i].note == note)
            erasePads[(size_t) i] = erasePads[(size_t) --numErasePads];
}

bool SliceLabProcessor::queueErase (ErasePad& pad)
{
    // only a pattern that is playing: on the Drums page its working pattern, else the pattern on its own
    const int workIndex = sequencer.workIndex();
    const bool work = workIndex >= 0;
    if (! sequencer.isRunning() || (sequencer.playsSong() && ! work)) return false;
    const int step = sequencer.getStep();
    if (step < 0 || step == pad.lastStep) return false;   // once a step
    const juce::AbstractFifo::ScopedWrite w (eraseFifo, 1);
    if (w.blockSize1 < 1) { droppedRecordedInput.fetch_add (1, std::memory_order_relaxed); return false; }
    pad.lastStep = step;
    eraseRequests[(size_t) w.startIndex1] = { pad.kind, pad.index, pad.trackUid,
                                              work ? workIndex : sequencer.current.load(), step, sequencer.drumWorkMachine.load() };
    return true;
}

void SliceLabProcessor::setErase (bool held)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (held == eraseHeld.load()) return;
    if (held)
    {
        drainRecordedHits();
        drainErased();
        endEraseHistory();
        eraseHistoryStart = makeStateTree (true);
        eraseHeld.store (true);
    }
    else
    {
        {
            const juce::SpinLock::ScopedLockType lock (dataLock);
            eraseHeld = false;
            numErasePads = 0;
        }
        drainErased();
        endEraseHistory();
    }
}

void SliceLabProcessor::drainErased (int limit)
{
    const std::lock_guard<std::recursive_mutex> queues (recordingQueues);
    const int n = limit < 0 ? eraseFifo.getNumReady() : limit;
    if (n <= 0) return;
    std::vector<seq::EraseRequest> got;
    {
        const juce::AbstractFifo::ScopedRead r (eraseFifo, n);
        for (int i = 0; i < r.blockSize1; ++i) got.push_back (eraseRequests[(size_t) (r.startIndex1 + i)]);
        for (int i = 0; i < r.blockSize2; ++i) got.push_back (eraseRequests[(size_t) (r.startIndex2 + i)]);
    }
    splitOpenHistoryEdit();
    std::erase_if (got, [this] (const auto& e) { return e.kind == seq::LaneKind::trackPad && trackIndexForUid (e.trackUid) < 0; });
    bool changed = false;
    editSequencer ([&] (seq::Sequencer& s) { changed = applyErases (s, got); }, false);
    if (changed && eraseHistoryStart.isValid()) markPassChanged (eraseStartMark);   // changed now (see drainDrumRecording)
    rebaseOpenHistoryEdit();
}

void SliceLabProcessor::endEraseHistory()
{
    if (! eraseHistoryStart.isValid()) return;
    auto after = makeStateTree (true);
    if (! eraseHistoryStart.getChildWithName ("SEQUENCER").isEquivalentTo (after.getChildWithName ("SEQUENCER")))
    {
        const auto mark = eraseStartMark != 0 ? editMark : 0;   // (as a Drums pass: see endDrumRecordingHistory)
        pushUndo ({ recordedBefore (eraseHistoryStart, after), std::move (after), -1, eraseStartMark, mark });
        trimHistory();
        ++dataVersion;
    }
    else if (eraseStartMark != 0) editMark = eraseStartMark;   // nothing was there to erase after all
    eraseHistoryStart = juce::ValueTree{};
    eraseStartMark = 0;
}

void SliceLabProcessor::drainRecordedHits (int limit)
{
    const std::lock_guard<std::recursive_mutex> queues (recordingQueues);
    const int n = limit < 0 ? recFifo.getNumReady() : limit;
    if (n <= 0) return;
    std::vector<seq::RecordedHit> got;
    {
        const juce::AbstractFifo::ScopedRead r (recFifo, n);
        for (int i = 0; i < r.blockSize1; ++i) got.push_back (recHits[(size_t) (r.startIndex1 + i)]);
        for (int i = 0; i < r.blockSize2; ++i) got.push_back (recHits[(size_t) (r.startIndex2 + i)]);
    }
    splitOpenHistoryEdit();   // an edit being dragged (the tempo, a knob): what it changed so far is its own step
    // A take's hits go into the newest undo step, so the edit mark (unsaved work, recovery copies)
    // moves with each of them and Undo takes the latest back first. While the take's step is the
    // newest they join it; once another edit (a setting, the root note, Undo) came after it, the
    // hits from here make a step of their own, starting from the set as it is now.
    const bool joinStep = takeHistoryId > 0 && ! takeHistoryStart.isValid()
                       && ! undoHistory.empty() && undoHistory.back().takeId == takeHistoryId;
    if (! joinStep && ! takeHistoryStart.isValid()) takeHistoryStart = makeStateTree (true);
    std::erase_if (got, [this] (const auto& h) { return h.kind == seq::LaneKind::trackPad && trackIndexForUid (h.trackUid) < 0; });
    editSequencer ([&got] (seq::Sequencer& s) { applyHits (s, got); }, false);
    if (takeHistoryStart.isValid())
    {
        auto after = makeStateTree (true);
        if (! takeHistoryStart.getChildWithName ("SEQUENCER").isEquivalentTo (after.getChildWithName ("SEQUENCER")))
        {
            HistoryEntry entry { recordedBefore (takeHistoryStart, after), after, juce::jmax (1, takeHistoryId) };
            // the take's first step goes back to before its pattern grew for it (that mark had it)
            if (workFit.active && workFit.workIndex != sequencer.drumWorkIndex())
            {
                entry.beforeMark = workFit.markBefore;
                workFit = {};
            }
            pushUndo (std::move (entry));
            takeHistoryStart = juce::ValueTree{};
            trimHistory();
            ++dataVersion;
        }
    }
    else
    {
        // the whole sequencer as it is now (a working pattern's pass also changes its pattern slot)
        auto& step = undoHistory.back();
        const auto dest = step.after.getChildWithName ("SEQUENCER");
        const int at = step.after.indexOf (dest);
        step.after.removeChild (at, nullptr);
        step.after.addChild (sequencer.toTree ([this] (int uid) { return trackIndexForUid (uid); }), at, nullptr);
        editMark = step.afterMark = ++lastEditMark;   // the take goes on: changed again
        redoHistory.clear();
    }
    rebaseOpenHistoryEdit();
}

int SliceLabProcessor::bassDialShift() const noexcept
{
    return bassOctaveParam != nullptr ? 12 * juce::roundToInt (bassOctaveParam->load (std::memory_order_relaxed)) : 0;
}

void SliceLabProcessor::releaseSequencedBass (int note, int voice)
{
    if (voice > 0) { bass2.noteOff (note); return; }   // no keys play the second synth
    // A key you are holding keeps its note sounding: a sequenced note of the same pitch ending
    // (or the note you are recording, played back) doesn't cut it short.
    const int key = note - bassDialShift();   // patterns hold the pitch heard, keys the pitch before the dial
    if (key >= 0 && key < 128 && bassKeysDown[(size_t) key] > 0)
    {
        if (key == note) return;
        bass.useSound (nullptr);   // back to the key you hold, as you play it (the knobs, the dial)
    }
    bass.noteOff (note);
}

void SliceLabProcessor::fireSequencerEvent (const seq::Event& e)
{
    if (e.kind == seq::LaneKind::drum)
    {
        const bool played = e.playedVelocity >= 0.0f;
        // every drum pattern plays the knobs as they are, on its own machine (on the Grid, the
        // Drums row's machine; the Drums page's working pattern, the machine selected there)
        int machine = e.machine;
        if (machine < 0 && e.pattern >= 0 && e.pattern < sequencer.patternCount())
            machine = seq::drumMachineOf (sequencer.patterns[(size_t) e.pattern]);
        drums.trigger (e.index, e.accent || (played && e.playedVelocity >= 110.0f / 127.0f),
                       e.level * (played ? e.playedVelocity : 1.0f), nullptr, machine);
        return;
    }
    if (e.kind == seq::LaneKind::bass)
    {
        // Bass 2 rows play the second synth (it starts running the first time)
        const int voice = e.voice > 0 ? 1 : 0;
        const int offSource = voice > 0 ? kBass2Source : kBassSource;
        auto& synth = bassVoice (voice);
        if (voice > 0) bass2Running = true;
        // a pending note-off for the same note would cut this one short: drop it
        for (auto& o : pendingOffs)
            if (o.used && o.source == offSource && o.note == e.note) o.used = false;
        // a saved pattern with a sound of its own plays it; everything else plays the knobs
        const BassSynth::Sound* sound = nullptr;
        if (e.pattern >= 0 && e.pattern < sequencer.patternCount())
            if (const auto& saved = sequencer.patterns[(size_t) e.pattern].bassSound) sound = &*saved;
        synth.useSound (sound, 0);   // its notes are the pitches you heard: the Octave dial doesn't move them
        synth.noteOn (e.note, (e.playedVelocity >= 0.0f ? e.playedVelocity : e.accent ? 1.0f : 0.8f) * e.level);
        for (auto& o : pendingOffs)
            if (! o.used)
            {
                o = { sampleClock + e.offset + e.lengthSamples, offSource, e.note, true };
                break;
            }
        return;
    }
    int source = kEditorSource;
    if (e.kind == seq::LaneKind::trackPad)
    {
        source = trackIndexForUid (e.trackUid);
        if (source < 0) return;
    }
    else if (e.kind != seq::LaneKind::chop) return;

    const int note = 1000 + e.index;   // outside MIDI's range, so only the sequencer lets these go
    releaseVoices (source, note, kSeqChannel);
    startVoice (source, e.index, note, kSeqChannel, (e.playedVelocity >= 0.0f ? e.playedVelocity : e.accent ? 1.0f : 0.85f) * e.level);
    for (auto& o : pendingOffs)
        if (! o.used)
        {
            o = { sampleClock + e.offset + e.lengthSamples, source, note, true };
            break;
        }
}

int SliceLabProcessor::trackIndexForUid (int uid) const noexcept
{
    for (int i = 0; i < (int) tracks.size(); ++i)
        if (tracks[(size_t) i]->uid == uid) return i;
    return -1;
}

void SliceLabProcessor::setToolbarPlayback (int target, bool play)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        if (play && (target == seq::Sequencer::toolbarGrid ? sequencer.song.empty() : trackIndexForUid (target) < 0))
            return;

        releaseToolbarNotes = true;
        if (play) sequencer.playFromToolbar (target);
        else      sequencer.stopFromToolbar (target);
    }
    // both end a take: one that recorded nothing gives its pattern back as it was
    drainRecordedHits();
    settleWorkFit();
}

void SliceLabProcessor::openPattern (int index, bool recallDrumKit)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    const HistoryEdit history (*this);
    juce::ignoreUnused (recallDrumKit);   // drum patterns play the knobs as they are
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        sequencer.current = sequencer.patternIndex (index);
    }
    ++seqVersion;
}

void SliceLabProcessor::auditionPattern (int index)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    const int previous = sequencer.current.load();
    const HistoryEdit history (*this);
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        sequencer.auditionAlongside (index, previous);
    }
    ++seqVersion;
}

void SliceLabProcessor::editSequencer (const std::function<void (seq::Sequencer&)>& fn, bool recordHistory)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    std::optional<HistoryEdit> history;
    if (recordHistory) history.emplace (*this);
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        syncDrumWorkLocked();
        syncTrackWorkLocked();
        fn (sequencer);
        mirrorWorkLocked();   // Tracks and Bass: what changed goes into the pattern slot
        std::vector<int> uids;
        for (const auto& t : tracks) uids.push_back (t->uid);
        sequencer.syncRows ([this] (int uid) { return trackIndexForUid (uid) >= 0; }, uids);
    }
    ++seqVersion;
}
