#include "Sequencer.h"
#include <algorithm>
#include <cmath>

namespace seq
{
double stepBeats (int s) noexcept
{
    switch (s)
    {
        case eighth:           return 0.5;
        case eighthTriplet:    return 1.0 / 3.0;
        case sixteenthTriplet: return 1.0 / 6.0;
        case thirtySecond:     return 0.125;
        default:               return 0.25;
    }
}

juce::String stepSizeName (int s)
{
    static const char* n[] { "1/8", "1/8T", "1/16", "1/16T", "1/32" };
    return n[juce::jlimit (0, numStepSizes - 1, s)];
}

double swungBeat (const Pattern& p, double beat) noexcept
{
    const int amount = juce::jlimit (kSwingMin, kSwingMax, p.swing);
    if (amount == 50) return beat;
    const double g = 4.0 / (p.swingDivision == 8 ? 8 : 16), pair = 2.0 * g;
    const double k = std::floor (beat / pair), r = beat - k * pair;
    const double second = pair * amount / 100.0;   // where the pair's second note lands
    return k * pair + (r < g ? r * second / g : second + (r - g) * (pair - second) / g);
}

Sequencer::Sequencer()
{
    // room for every pattern a set can have, so adding one never moves the others
    patterns.reserve ((size_t) kMaxPatterns);
    patterns.resize ((size_t) kNumPatterns);
    drumWork.lanes = defaultLanes();
    drumWorkOther.lanes = defaultLanes();
    drumWork.length = drumWorkOther.length = 64;   // the Drums page starts at 4 bars
    clearAuditionLayers();
    for (auto& p : patterns) p.lanes = defaultLanes();
}

std::vector<Lane> Sequencer::defaultLanes()
{
    std::vector<Lane> l;
    Lane a;
    a.kind = LaneKind::accent;
    l.push_back (a);
    for (int v = 0; v < 11; ++v)
    {
        Lane d;
        d.kind = LaneKind::drum;
        d.index = v;
        l.push_back (d);
    }
    return l;
}

void Sequencer::startTake (int index, std::optional<RecordingSource> source)
{
    const int previous = current.load();
    const bool monitor = source && running.load() && ! playsSong() && previous != index;
    takeMonitorPattern = monitor ? previous : -1;
    takeMonitorTrack = monitor ? juce::jmax (0, toolbarTarget()) : 0;
    toolbarRoute = 0;
    takeSourceUid = source ? source->trackUid : 0;
    takeSourceKind = source ? (int) source->kind : -1;
    held = {};
    takeLoops.store (index == bassWorkIndex() || index == trackWorkIndex());
    if (takeLoops.load())
    {
        // a take into the Bass or Tracks page's working pattern: the pattern slots stay as they are,
        // and it overdubs the pattern as it loops until Rec again (as the Drums page's Rec does)
        takeMonitorPattern = -1;
        takeMonitorTrack = 0;
        takePat.store (index);
    }
    else
    {
        takePat.store (patternIndex (index));
        current = takePat.load();
        lastTake = takePat.load();
    }
    const bool fromStop = ! running.load();
    takeFromStop.store (fromStop);
    recording = true;
    if (fromStop) setInternalPlay (true);   // before arming, so the audio thread never sees a stopped take
    takeState.store ((int) TakeState::armed);
}

std::optional<RecordingSource> Sequencer::getRecordingSource() const noexcept
{
    if (getTakeState() == TakeState::idle) return std::nullopt;
    const int kind = takeSourceKind.load();
    if (kind < 0) return std::nullopt;
    return RecordingSource { (LaneKind) kind, takeSourceUid.load() };
}

void Sequencer::stopTake()
{
    takeState.store ((int) TakeState::idle);
    recording = false;
}

int Sequencer::countInBeatsLeft() const noexcept
{
    const auto st = getTakeState();
    if (st == TakeState::armed) return juce::jlimit (1, 4, countInBars.load()) * (int) kBeatsPerBar;
    if (st != TakeState::countIn) return 0;
    return juce::jmax (1, (int) std::ceil (takeStart.load() - nowBeat.load() - 1.0e-9));
}

bool Sequencer::takeAccepts (double beat, int quantize) const noexcept
{
    const auto st = getTakeState();
    if (st != TakeState::countIn && st != TakeState::recording) return false;
    const double half = quantize > 0 ? 2.0 / quantize : 0.0;
    beat += takeShift.load();
    return beat >= takeStart.load() - half && beat < takeEnd.load();
}

void Sequencer::runTake (double hostStart, double hostEnd, double bps, int numSamples, double)
{
    numClicks = 0;
    auto st = getTakeState();
    if (st == TakeState::armed) takeShift.store (0.0);
    // the take's own beat count (Live's position, plus any jumps it has taken up)
    const double start = hostStart + takeShift.load(), end = hostEnd + takeShift.load();
    nowBeat.store (start, std::memory_order_relaxed);
    if (st == TakeState::idle) return;

    if (st == TakeState::armed)
    {
        const double ci = juce::jlimit (1, 4, countInBars.load()) * kBeatsPerBar;
        const bool fromStop = takeFromStop.exchange (false);
        takeMonitorOrigin = patternOrigin;
        if (takeLoops.load() && ! fromStop)
        {
            // overdubbing a working pattern that's playing: it records straight away, in step with the loop
            countStart.store (patternOrigin);
            takeStart.store (patternOrigin);
            takeEnd.store (kEndlessTake);
        }
        else
        {
            // from a stop the sequencer started ci beats early; otherwise count in from the next bar line
            const double ts = fromStop ? start + ci : std::ceil (start / kBeatsPerBar - 1.0e-9) * kBeatsPerBar + ci;
            countStart.store (ts - ci);
            takeStart.store (ts);
            takeEnd.store (takeLoops.load() ? kEndlessTake : ts + juce::jlimit (1, 16, takeBars.load()) * kBeatsPerBar);
            patternOrigin = ts;              // the take's first step is the pattern's first step
        }
        st = TakeState::countIn;
    }
    if (st == TakeState::countIn && start >= takeStart.load() - 1.0e-9) st = TakeState::recording;
    if (st == TakeState::recording && start >= takeEnd.load() - 1.0e-9)
    {
        takeState.store ((int) TakeState::idle);
        recording = false;
        return;
    }
    takeState.store ((int) st);

    // the click: every beat of the count-in, and of the take if Click is on
    const double cs = countStart.load(), ts = takeStart.load(), te = takeEnd.load();
    const bool clickTake = clickWhileRecording.load();
    for (double b = std::ceil (start - 1.0e-9); b < end && numClicks < (int) clicks.size(); b += 1.0)
    {
        const bool inCount = b >= cs - 1.0e-6 && b < ts - 1.0e-6;
        const bool inTake = clickTake && b >= ts - 1.0e-6 && b < te - 1.0e-6;
        if (! inCount && ! inTake) continue;
        const double bar = std::fmod (b - cs, kBeatsPerBar);
        clicks[(size_t) numClicks++] = { juce::jlimit (0, numSamples - 1, (int) std::lround ((b - start) / bps)),
                                         bar < 1.0e-6 || bar > kBeatsPerBar - 1.0e-6 };
    }
}

void Sequencer::startDrumOverdub() noexcept
{
    if (! isRunning() && ! internalPlay.load())
    {
        // process() counts in, then it records from the loop's first step
        overdubStart = 0.0;
        overdubFromStop = true;
        drumOverdub = true;
        setInternalPlay (true);
    }
    else
    {
        overdubStart = -1.0e9;   // playing already: it records straight away
        drumOverdub = true;
    }
}

int Sequencer::drumOverdubStepAt (int sampleOffset) const noexcept
{
    if (! drumOverdub.load (std::memory_order_relaxed) || ! isRunning() || ! drumWorkMode.load (std::memory_order_relaxed))
        return -1;
    const double sb = stepBeats (drumWork.stepSize);
    const double beat = beatAt (sampleOffset);
    if (beat < overdubStart.load (std::memory_order_relaxed) - 0.5 * sb) return -1;   // counting in (a hit just before step 1 is on it)
    const int len = juce::jlimit (1, kMaxSteps, drumWork.length);
    const auto n = (int64_t) std::llround ((beat - workOriginNow) / sb);
    return (int) (((n % len) + len) % len);
}

void Sequencer::addOverdubClicks (double start, double end, double, int numSamples) noexcept
{
    // every beat of the count-in, and of the recording if Click is on
    const double recordFrom = overdubStart.load (std::memory_order_relaxed);
    const bool clickAll = clickWhileRecording.load();
    for (double b = std::ceil (start - 1.0e-9); b < end && numClicks < (int) clicks.size(); b += 1.0)
    {
        if (b >= recordFrom - 1.0e-6 && ! clickAll) continue;
        const double bar = std::fmod (std::fmod (b, kBeatsPerBar) + kBeatsPerBar, kBeatsPerBar);
        clicks[(size_t) numClicks++] = { juce::jlimit (0, numSamples - 1, (int) std::lround ((b - start) / blockBeatsPerSample)),
                                         bar < 1.0e-6 || bar > kBeatsPerBar - 1.0e-6 };
    }
}

void Sequencer::setInternalPlay (bool on) noexcept
{
    toolbarRoute = 0;
    paused = false;
    internalPlay = on;
    if (on) restartRequested = true;
    else    clearAuditionLayers();
}

void Sequencer::playFromToolbar (int target) noexcept
{
    clearAuditionLayers();
    stopTake();
    setInternalPlay (true);
    toolbarRoute = target;
}

void Sequencer::stopFromToolbar (int target) noexcept
{
    stopTake();
    stop();
    // Suppress Live-driven notes for this route until playback is requested again.
    toolbarRoute = target == toolbarGrid || hostDriven.load() ? toolbarStopped : 0;
}

void Sequencer::clearToolbarStop() noexcept
{
    int expected = toolbarStopped;
    toolbarRoute.compare_exchange_strong (expected, 0);
}

void Sequencer::auditionPlay (int index) noexcept
{
    toolbarRoute = 0;
    index = patternIndex (index);
    if (getTakeState() != TakeState::idle) stopTake();
    const bool resume = paused.load() && pausedPattern.load() == index;
    current = index;
    if (resume)
    {
        paused.store (false);
        internalPlay.store (true);           // carries on from where it was paused
    }
    else setInternalPlay (true);             // from the start
}

void Sequencer::auditionPause() noexcept
{
    if (! internalPlay.load()) return;
    pausedPattern.store (current.load());
    pausedStep.store (shownStep.load());
    internalPlay.store (false);              // the audio thread keeps its position until the next restart
    paused.store (true);
}

void Sequencer::auditionStop() noexcept
{
    if (getTakeState() != TakeState::idle) stopTake();
    setInternalPlay (false);
}

void Sequencer::stop() noexcept
{
    clearAuditionLayers();
    toolbarRoute = 0;
    paused.store (false);
    internalPlay.store (false);
    running.store (false);
    shownStep.store (-1);
}

namespace
{
    uint32_t hashStep (int lane, int64_t n, uint32_t salt) noexcept
    {
        uint32_t h = (uint32_t) lane * 0x9E3779B1u ^ (uint32_t) n * 0x85EBCA77u ^ salt * 0xC2B2AE3Du;
        h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
        return h;
    }
}

//==============================================================================
bool SongRow::owns (const Lane& l) const noexcept
{
    switch (kind)
    {
        case RowKind::drums: return l.kind == LaneKind::drum;
        case RowKind::chops: return l.kind == LaneKind::chop;
        case RowKind::bass:  return l.kind == LaneKind::bass;
        case RowKind::track: return l.kind == LaneKind::trackPad && l.trackUid == trackUid;
    }
    return false;
}

//==============================================================================
namespace
{
    bool laneInPart (const Lane& l, RowKind kind, int uid) noexcept
    {
        return instrumentOf (l.kind, l.trackUid) == Instrument { kind, kind == RowKind::track ? uid : 0 };
    }

    int laneHits (const Lane& l, int patternLength) noexcept
    {
        const int len = juce::jlimit (1, kMaxSteps, l.length > 0 ? l.length : patternLength);
        int n = 0;
        for (int i = 0; i < len; ++i) if (l.steps[(size_t) i].on) ++n;
        return n;
    }
}

Instrument instrumentOf (LaneKind kind, int trackUid) noexcept
{
    switch (kind)
    {
        case LaneKind::accent:
        case LaneKind::drum:     return { RowKind::drums };
        case LaneKind::bass:     return { RowKind::bass };
        case LaneKind::chop:     return { RowKind::chops };
        case LaneKind::trackPad: return { RowKind::track, trackUid };
    }
    return { RowKind::drums };
}

namespace
{
    std::optional<Instrument> patternInstrument (const Pattern& pattern) noexcept
    {
        if (pattern.hasCutoff()) return Instrument { RowKind::drums };
        const auto hasSteps = [] (const Lane& lane)
        {
            return ! lane.hits.empty() || std::any_of (lane.steps.begin(), lane.steps.end(), [] (const Step& step) { return step.on; });
        };
        for (const auto& lane : pattern.lanes)
            if (hasSteps (lane)) return instrumentOf (lane.kind, lane.trackUid);
        return {};
    }

    void keepInstrument (Pattern& pattern, Instrument source)
    {
        std::erase_if (pattern.lanes, [source] (const Lane& lane)
        {
            return instrumentOf (lane.kind, lane.trackUid) != source;
        });
        if (source.kind != RowKind::drums)
        {
            pattern.cutoff.fill (-1);
            pattern.drumMachine = 0;
            pattern.drumDraft = false;
        }
        if (source.kind != RowKind::bass) pattern.bassSound.reset();
    }
}

namespace
{
    bool sameDrums (const Pattern& a, const Pattern& b)
    {
        if (a.length != b.length || a.stepSize != b.stepSize || a.swing != b.swing || a.swingDivision != b.swingDivision
            || a.cutoff != b.cutoff)
            return false;
        const auto drumLanes = [] (const Pattern& p)
        {
            std::vector<const Lane*> v;
            for (const auto& l : p.lanes)
                if ((l.kind == LaneKind::drum || l.kind == LaneKind::accent)
                    && (! l.hits.empty() || std::any_of (l.steps.begin(), l.steps.end(), [] (const Step& st) { return st.on; })))
                    v.push_back (&l);
            return v;
        };
        const auto la = drumLanes (a), lb = drumLanes (b);
        if (la.size() != lb.size()) return false;
        for (size_t i = 0; i < la.size(); ++i)
        {
            const auto& x = *la[i];
            const auto& y = *lb[i];
            if (x.kind != y.kind || x.index != y.index || x.length != y.length || x.steps != y.steps || x.hits.size() != y.hits.size())
                return false;
            for (size_t h = 0; h < x.hits.size(); ++h)
                if (x.hits[h].step != y.hits[h].step || x.hits[h].phase != y.hits[h].phase || x.hits[h].velocity != y.hits[h].velocity)
                    return false;
        }
        return true;
    }
}

juce::String barsText (double bars)
{
    const double r = std::round (bars * 100.0) / 100.0;
    auto s = juce::String (r, 2);
    while (s.containsChar ('.') && (s.endsWithChar ('0') || s.endsWithChar ('.'))) s = s.dropLastCharacters (1);
    return s + (std::abs (r - 1.0) < 1.0e-9 || r < 1.0 ? " bar" : " bars");
}

std::vector<PatternPart> partsOf (const Pattern& pat, bool includeHidden)
{
    std::vector<PatternPart> parts;
    const int patLen = juce::jlimit (1, kMaxSteps, pat.length);
    auto add = [&parts] (RowKind k, int uid, int hits, int steps)
    {
        for (auto& p : parts)
            if (p.kind == k && (k != RowKind::track || p.trackUid == uid))
            {
                p.hits += hits;
                if (hits > 0) p.steps = juce::jmax (p.steps, steps);
                return;
            }
        parts.push_back ({ k, uid, hits, hits > 0 ? steps : 0 });
    };
    auto stepsOf = [patLen] (const Lane& l) { return juce::jlimit (1, kMaxSteps, l.lengthIn (patLen)); };
    const auto hitsInLane = [&](const Lane& lane)
    {
        if (! includeHidden) return laneHits (lane, pat.length);
        const int allSteps = (int) std::count_if (lane.steps.begin(), lane.steps.end(), [] (const Step& step) { return step.on; });
        return juce::jmax (allSteps, lane.hits.empty() ? 0 : 1);
    };
    // fixed order first, so the list doesn't jump around
    for (auto k : { RowKind::drums, RowKind::chops, RowKind::bass })
        for (const auto& l : pat.lanes)
            if (instrumentOf (l.kind, l.trackUid).kind == k && l.kind != LaneKind::accent) add (k, 0, hitsInLane (l), stepsOf (l));
    for (const auto& l : pat.lanes)
        if (l.kind == LaneKind::trackPad) add (RowKind::track, l.trackUid, hitsInLane (l), stepsOf (l));
    // the drums part also counts if only its accents or filter automation are set
    bool drumExtras = pat.hasCutoff();
    for (const auto& l : pat.lanes) if (l.kind == LaneKind::accent && hitsInLane (l) > 0) drumExtras = true;
    if (drumExtras) add (RowKind::drums, 0, 0, 0);
    for (auto& p : parts) if (p.steps == 0) p.steps = patLen;   // accents or automation only: the pattern's length

    parts.erase (std::remove_if (parts.begin(), parts.end(), [&] (const PatternPart& p)
                 { return p.hits == 0 && ! (p.kind == RowKind::drums && drumExtras); }), parts.end());
    return parts;
}

std::vector<bool> stepsWithHits (const Pattern& pat)
{
    const int len = juce::jlimit (1, kMaxSteps, pat.length);
    std::vector<bool> on ((size_t) len, false);
    for (const auto& l : pat.lanes)
    {
        if (l.kind == LaneKind::accent) continue;
        const int ll = juce::jlimit (1, kMaxSteps, l.length > 0 ? l.length : pat.length);
        for (int i = 0; i < len; ++i)
            if (l.steps[(size_t) (i % ll)].on) on[(size_t) i] = true;
    }
    return on;
}

bool Sequencer::patternInSong (int index) const noexcept
{
    for (const auto& r : song.rows)
        for (const auto& b : r.blocks)
            if (b.pattern == index) return true;
    return false;
}

int Sequencer::emptyPatternSlot (int preferred, int excluded) const
{
    const auto isFree = [this] (int index)
    {
        const auto& pattern = patterns[(size_t) index];
        return ! patternInSong (index) && ! pattern.hasCutoff()
            && std::none_of (pattern.lanes.begin(), pattern.lanes.end(), [] (const Lane& lane)
            {
                return ! lane.hits.empty()
                    || std::any_of (lane.steps.begin(), lane.steps.end(), [] (const Step& step) { return step.on; });
            });
    };
    if (preferred != excluded && preferred >= 0 && preferred < patternCount() && isFree (preferred)) return preferred;
    for (int index = 0; index < patternCount(); ++index)
        if (index != preferred && index != excluded && isFree (index)) return index;
    return patternCount() < kMaxPatterns ? patternCount() : -1;   // a new one
}

Pattern& Sequencer::claim (int index)
{
    jassert (index >= 0 && index <= patternCount() && index < kMaxPatterns);
    if (index >= patternCount())
    {
        Pattern fresh;
        fresh.lanes = defaultLanes();
        patterns.push_back (std::move (fresh));
        return patterns.back();
    }
    return patterns[(size_t) index];
}

void Sequencer::clearAuditionLayers() noexcept
{
    for (auto& layer : auditionLayers) layer.store (-1, std::memory_order_relaxed);
}

bool Sequencer::isLayered (int index) const noexcept
{
    return std::any_of (auditionLayers.begin(), auditionLayers.end(), [index] (const auto& layer)
    {
        return layer.load (std::memory_order_relaxed) == index;
    });
}

void Sequencer::layerPrevious (int previous, int next, std::optional<Instrument> nextInstrument) noexcept
{
    const auto oldInstrument = patternInstrument (patterns[(size_t) previous]);
    const auto newInstrument = nextInstrument ? nextInstrument : patternInstrument (patterns[(size_t) next]);
    for (auto& layer : auditionLayers)
    {
        const int index = layer.load (std::memory_order_relaxed);
        if (index == next || (index >= 0 && newInstrument && patternInstrument (patterns[(size_t) index]) == newInstrument))
            layer.store (-1, std::memory_order_relaxed);
    }
    if (! oldInstrument || oldInstrument == newInstrument || previous == next || isLayered (previous)) return;
    for (auto& layer : auditionLayers)
        if (layer.load (std::memory_order_relaxed) == -1)
        {
            layer.store (previous, std::memory_order_relaxed);
            break;
        }
}

void Sequencer::auditionAlongside (int index, int previous) noexcept
{
    index = patternIndex (index);
    if (! isInternalPlay() || playsSong() || index == previous)
    {
        auditionPlay (index);
        return;
    }
    stopTake();
    layerPrevious (patternIndex (previous), index);
    current = index;
    toolbarRoute = 0;
}

bool Sequencer::selectInstrumentPattern (Instrument source)
{
    if (drumWorkMode.load() && source.kind == RowKind::drums) return true;   // the Drums page edits its working pattern
    if (bassWorkMode.load() && source.kind == RowKind::bass) return true;     // and the Bass page its own
    if (trackWorkMode.load() && source.kind == RowKind::track && source.trackUid == trackWorkUid.load()) return true;   // and Tracks
    const int previous = patternIndex (current.load());
    auto owner = patternInstrument (patterns[(size_t) previous]);
    if (! owner)
        for (const auto& lane : patterns[(size_t) previous].lanes)
            if (lane.kind != LaneKind::accent && lane.kind != LaneKind::drum)
            {
                owner = instrumentOf (lane.kind, lane.trackUid);
                break;
            }

    if (owner && *owner != source)
    {
        const int next = emptyPatternSlot (-1, previous);
        if (next < 0) return false;
        auto fresh = emptyLike (patterns[(size_t) previous]);
        if (source.kind == RowKind::drums)
        {
            fresh.lanes = defaultLanes();
            fresh.drumDraft = true;
        }
        claim (next) = std::move (fresh);
        if (! playsSong() && getTakeState() == TakeState::idle)
        {
            layerPrevious (previous, next, source);
            if (isRunning()) toolbarRoute = 0;
        }
        current = next;
    }
    else
    {
        keepInstrument (pattern(), source);
    }
    return true;
}

void Sequencer::splitLegacyPatterns()
{
    const int originalCount = patternCount();
    for (int index = 0; index < originalCount; ++index)
    {
        const auto parts = partsOf (patterns[(size_t) index], true);
        if (parts.empty()) continue;
        if (parts.size() == 1)
        {
            keepInstrument (patterns[(size_t) index], { parts.front().kind, parts.front().trackUid });
            continue;
        }
        const Pattern original = patterns[(size_t) index];

        // Keep the first part in place. Give every other part a free slot, growing the bank
        // only for older projects that already used all their slots.
        for (size_t i = 0; i < parts.size(); ++i)
        {
            const Instrument instrument { parts[i].kind, parts[i].trackUid };
            const int slot = i == 0 ? index : emptyPatternSlot();
            if (slot < 0) break;   // the most patterns a set can have
            auto split = original;
            keepInstrument (split, instrument);
            claim (slot) = std::move (split);
            for (auto& row : song.rows)
                if (row.sameAs (instrument.kind, instrument.trackUid))
                    for (auto& block : row.blocks)
                        if (block.pattern == index) block.pattern = slot;
        }
    }
}

void Sequencer::deletePattern (int index)
{
    if (index < 0 || index >= patternCount()) return;
    for (auto& layer : auditionLayers)
        if (layer.load (std::memory_order_relaxed) == index) layer.store (-1, std::memory_order_relaxed);
    auto& p = patterns[(size_t) index];
    p = Pattern{};
    p.lanes = defaultLanes();
    for (auto& r : song.rows)
        r.blocks.erase (std::remove_if (r.blocks.begin(), r.blocks.end(), [index] (const Block& b) { return b.pattern == index; }),
                        r.blocks.end());
}

void Sequencer::deletePart (int index, RowKind kind, int trackUid)
{
    if (index < 0 || index >= patternCount()) return;
    auto& p = patterns[(size_t) index];
    if (kind == RowKind::drums)
    {
        for (auto& l : p.lanes) if (laneInPart (l, kind, trackUid)) l.clear();
        p.cutoff.fill (-1);
        p.drumDraft = false;
    }
    else
    {
        p.lanes.erase (std::remove_if (p.lanes.begin(), p.lanes.end(), [&] (const Lane& l) { return laneInPart (l, kind, trackUid); }),
                       p.lanes.end());
        if (kind == RowKind::bass) p.bassSound.reset();
    }
    if (! patternInstrument (p))
        for (auto& layer : auditionLayers)
            if (layer.load (std::memory_order_relaxed) == index) layer.store (-1, std::memory_order_relaxed);
    for (auto& r : song.rows)
        if (r.sameAs (kind, trackUid))
            r.blocks.erase (std::remove_if (r.blocks.begin(), r.blocks.end(), [index] (const Block& b) { return b.pattern == index; }),
                            r.blocks.end());
}

int SongRow::blockAt (int bar) const noexcept
{
    for (int i = 0; i < (int) blocks.size(); ++i)
        if (bar >= blocks[(size_t) i].start && bar < blocks[(size_t) i].end()) return i;
    return -1;
}

bool SongRow::fits (int start, int bars, int ignore) const noexcept
{
    if (start < 0 || bars < 1 || start + bars > kMaxSongBars) return false;
    for (int i = 0; i < (int) blocks.size(); ++i)
        if (i != ignore && start < blocks[(size_t) i].end() && blocks[(size_t) i].start < start + bars) return false;
    return true;
}

int Song::lengthBars() const noexcept
{
    int n = 0;
    for (const auto& r : rows)
        for (const auto& b : r.blocks) n = juce::jmax (n, b.end());
    return n;
}

void shiftBassNotes (Pattern& p, int semitones)
{
    if (semitones == 0) return;
    const auto moved = [semitones] (uint8_t n) { return (uint8_t) juce::jlimit (0, 127, n + semitones); };
    for (auto& lane : p.lanes)
    {
        if (lane.kind != LaneKind::bass) continue;
        for (auto& st : lane.steps) st.note = moved (st.note);
        for (auto& hit : lane.hits) hit.note = moved (hit.note);
    }
}

Pattern emptyLike (const Pattern& p)
{
    Pattern fresh;
    fresh.length = p.length;
    fresh.stepSize = p.stepSize;
    fresh.swing = p.swing;
    fresh.swingDivision = p.swingDivision;
    return fresh;
}

void resizeRepeating (Pattern& work, int steps)
{
    steps = juce::jlimit (1, kMaxSteps, steps);
    const int old = juce::jlimit (1, kMaxSteps, work.length);
    if (steps == old) return;
    if (steps > old)
    {
        // whole repeats of what's there; past the last whole repeat (a length that isn't a multiple), empty steps
        const int whole = steps % old == 0 ? steps : old;
        for (auto& lane : work.lanes)
        {
            if (lane.length > 0) continue;   // a lane with its own length repeats by itself
            for (int i = old; i < steps; ++i) lane.steps[(size_t) i] = i < whole ? lane.steps[(size_t) (i % old)] : Step{};
            std::vector<StepHit> tiled;
            for (int k = 0; k < whole / old; ++k)
                for (auto hit : lane.hits)
                    if (hit.step < old) { hit.step += k * old; tiled.push_back (hit); }
            lane.hits = std::move (tiled);
        }
        for (int i = old; i < steps; ++i) work.cutoff[(size_t) i] = i < whole ? work.cutoff[(size_t) (i % old)] : (int16_t) -1;
    }
    work.length = steps;
}

void extendToStep (Pattern& work, int step)
{
    const int old = juce::jlimit (1, kMaxSteps, work.length);
    if (step < old || step >= kMaxSteps) return;
    const int repeats = step / old + 1;
    resizeRepeating (work, repeats * old <= kMaxSteps ? repeats * old : (step / 16 + 1) * 16);
}

int patternBars (const Pattern& p) noexcept
{
    const double beats = juce::jlimit (1, kMaxSteps, p.length) * stepBeats (p.stepSize);
    return juce::jmax (1, (int) std::ceil (beats / kBeatsPerBar - 1.0e-9));
}

bool Sequencer::selectDrumWork (int machine)
{
    machine = juce::jlimit (0, 1, machine);
    if (drumWorkMachine.load() == machine) return false;
    std::swap (drumWork, drumWorkOther);
    const int from = drumWorkFrom.load();
    drumWorkFrom = drumWorkOtherFrom;
    drumWorkOtherFrom = from;
    drumWorkMachine = machine;
    return true;
}

bool Sequencer::selectTrackWork (int uid)
{
    if (trackWorkUid.load() == uid) return false;
    if (const int was = trackWorkUid.load(); was > 0)
    {
        std::erase_if (trackWorkParked, [was] (const ParkedTrackWork& w) { return w.uid == was; });
        trackWorkParked.push_back ({ was, std::move (trackWork), trackWorkFrom.load() });
    }
    trackWork = Pattern{};
    trackWorkFrom = -1;
    for (auto it = trackWorkParked.begin(); it != trackWorkParked.end(); ++it)
        if (it->uid == uid)
        {
            trackWork = std::move (it->pattern);
            trackWorkFrom = it->from;
            trackWorkParked.erase (it);
            break;
        }
    trackWorkUid = uid;
    return true;
}

int drumMachineOf (const Pattern& p) noexcept
{
    return p.drumMachine == 1 ? 1 : 0;
}

bool patternHasRow (const Pattern& p, const SongRow& row) noexcept
{
    if (row.kind == RowKind::drums && drumMachineOf (p) != row.machine) return false;
    for (const auto& l : p.lanes)
        if (row.owns (l))
            for (const auto& st : l.steps)
                if (st.on) return true;
    return false;
}

bool Sequencer::syncRows (const std::function<bool (int)>& trackExists, const std::vector<int>& trackUidsInOrder)
{
    bool changed = false;
    for (int i = (int) song.rows.size(); --i >= 0;)
        if (song.rows[(size_t) i].kind == RowKind::track && ! trackExists (song.rows[(size_t) i].trackUid))
        {
            song.rows.erase (song.rows.begin() + i);
            changed = true;
        }

    // Drums rows: one per machine, side by side (Analog first), each followed by the rows added
    // under it. The machine's own row is found or added right next to the other machine's rows.
    auto drumRow = [this] (int machine, bool add) -> SongRow*
    {
        int firstOther = -1, lastOther = -1;
        for (int i = 0; i < (int) song.rows.size(); ++i)
            if (song.rows[(size_t) i].kind == RowKind::drums)
            {
                if (song.rows[(size_t) i].machine == machine)
                {
                    if (song.rows[(size_t) i].layer == 0) return &song.rows[(size_t) i];
                    continue;
                }
                if (firstOther < 0) firstOther = i;
                lastOther = i;
            }
        if (! add) return nullptr;
        SongRow r;
        r.kind = RowKind::drums;
        r.machine = machine;
        const int at = firstOther < 0 ? (int) song.rows.size() : machine == 0 ? firstOther : lastOther + 1;
        return &*song.rows.insert (song.rows.begin() + at, std::move (r));
    };

    // A drum pattern's blocks belong on its machine's rows: move any that sit on the other's
    // (sets saved before there were two rows, or a pattern saved again on the other machine).
    for (int i = 0; i < (int) song.rows.size(); ++i)
    {
        if (song.rows[(size_t) i].kind != RowKind::drums) continue;
        const int machine = song.rows[(size_t) i].machine;
        std::vector<Block> moving;
        auto& blocks = song.rows[(size_t) i].blocks;
        for (int b = (int) blocks.size(); --b >= 0;)
            if (drumMachineOf (patterns[(size_t) patternIndex (blocks[(size_t) b].pattern)]) != machine)
            {
                moving.push_back (blocks[(size_t) b]);
                blocks.erase (blocks.begin() + b);
            }
        if (moving.empty()) continue;
        changed = true;
        const int layer = song.rows[(size_t) i].layer;
        auto* dest = drumRow (1 - machine, true);
        // the insert may have moved this row: find it again
        SongRow* row = nullptr;
        for (auto& r : song.rows)
            if (r.kind == RowKind::drums && r.machine == machine && r.layer == layer) { row = &r; break; }
        for (const auto& b : moving)
            (dest->fits (b.start, b.bars) || row == nullptr ? dest : row)->blocks.push_back (b);   // no room: it stays put
    }

    auto ensure = [&] (RowKind k, int uid)
    {
        if (k == RowKind::drums)
        {
            if (drumRow (uid, false) != nullptr) return;
            SongRow probe;
            probe.machine = uid;
            for (const auto& p : patterns)
                if (patternHasRow (p, probe))
                {
                    drumRow (uid, true);
                    changed = true;
                    return;
                }
            return;
        }
        for (const auto& r : song.rows) if (r.sameAs (k, uid)) return;
        SongRow probe;
        probe.kind = k;
        probe.trackUid = uid;
        for (const auto& p : patterns)
            if (patternHasRow (p, probe))
            {
                song.rows.push_back (probe);
                changed = true;
                return;
            }
    };
    ensure (RowKind::drums, 0);
    ensure (RowKind::drums, 1);
    ensure (RowKind::chops, 0);
    ensure (RowKind::bass, 0);
    for (const int uid : trackUidsInOrder) ensure (RowKind::track, uid);
    return changed;
}

namespace
{
    bool stackable (const SongRow& r) noexcept { return r.kind == RowKind::drums || r.kind == RowKind::bass; }
    bool sameInstrumentRow (const SongRow& a, const SongRow& b) noexcept
    {
        return a.kind == b.kind && (a.kind != RowKind::drums || a.machine == b.machine);
    }
}

bool Sequencer::canAddRow (int row) const noexcept
{
    if (row < 0 || row >= (int) song.rows.size() || ! stackable (song.rows[(size_t) row])) return false;
    if (song.rows[(size_t) row].kind != RowKind::bass) return true;
    const auto n = std::count_if (song.rows.begin(), song.rows.end(), [] (const SongRow& r) { return r.kind == RowKind::bass; });
    return n < kMaxBassRows;
}

int Sequencer::addRow (int row)
{
    if (! canAddRow (row)) return -1;
    const auto& of = song.rows[(size_t) row];
    int last = row, layer = 0;
    for (int i = 0; i < (int) song.rows.size(); ++i)
    {
        const auto& r = song.rows[(size_t) i];
        if (! sameInstrumentRow (r, of)) continue;
        last = juce::jmax (last, i);
        layer = juce::jmax (layer, r.layer);
    }
    SongRow r;
    r.kind = of.kind;
    r.machine = of.machine;
    r.layer = layer + 1;
    song.rows.insert (song.rows.begin() + last + 1, std::move (r));
    return last + 1;
}

bool Sequencer::removeAddedRow (int row)
{
    if (row < 0 || row >= (int) song.rows.size()) return false;
    const auto& r = song.rows[(size_t) row];
    if (! stackable (r) || r.layer == 0) return false;
    song.rows.erase (song.rows.begin() + row);
    return true;
}

bool Sequencer::recordCutoff (int value)
{
    if (const auto source = getRecordingSource(); source && source->kind != LaneKind::drum) return false;
    const int st = shownStep.load (std::memory_order_relaxed);
    if (getTakeState() != TakeState::recording || ! running.load (std::memory_order_relaxed) || st < 0) return false;
    auto* p = patternAt (takePattern());
    if (p == nullptr) return false;
    auto& pat = *p;
    pat.cutoff[(size_t) (st % juce::jlimit (1, kMaxSteps, pat.length))] = (int16_t) juce::jlimit (0, 255, value);
    return true;
}

namespace
{
    struct CompareHitStep
    {
        bool operator() (const StepHit& h, int step) const noexcept { return h.step < step; }
        bool operator() (int step, const StepHit& h) const noexcept { return step < h.step; }
    };
}

std::span<const StepHit> Lane::hitsAt (int step) const noexcept
{
    const auto [first, last] = std::equal_range (hits.begin(), hits.end(), step, CompareHitStep{});
    return { first, last };
}

std::span<StepHit> Lane::hitsAt (int step) noexcept
{
    const auto [first, last] = std::equal_range (hits.begin(), hits.end(), step, CompareHitStep{});
    return { first, last };
}

size_t Lane::addHit (StepHit hit)
{
    const auto [first, last] = std::equal_range (hits.begin(), hits.end(), hit.step, CompareHitStep{});
    const auto index = (size_t) (last - first);
    hits.insert (last, hit);
    return index;
}

int Sequencer::quantizePattern (int index, int division)
{
    if (index < 0 || index >= patternCount()) return 0;
    auto& pat = patterns[(size_t) index];
    const double sb = stepBeats (pat.stepSize);
    const double grid = 4.0 / juce::jlimit (1, 64, division);
    const int patLen = juce::jlimit (1, kMaxSteps, pat.length);
    int moved = 0;
    for (auto& lane : pat.lanes)
    {
        if (lane.hits.empty()) continue;
        const int len = juce::jlimit (1, kMaxSteps, lane.lengthIn (patLen));
        const bool bassLane = lane.kind == LaneKind::bass;

        // the recorded steps' settings, then those steps cleared: the hits set them again where they land
        std::vector<std::pair<int, Step>> templates;
        for (const auto& h : lane.hits)
            if (h.step >= 0 && h.step < kMaxSteps) templates.emplace_back (h.step, lane.steps[(size_t) h.step]);
        auto templateFor = [&templates] (int step)
        {
            for (const auto& [s, t] : templates) if (s == step) return t;
            return Step{};
        };

        std::vector<StepHit> snapped;
        std::vector<Step> settings;
        for (const auto& h : lane.hits)
        {
            const double pos = (h.step + h.phase) * sb;
            double q = std::round (pos / grid) * grid / sb;
            int step = (int) std::floor (q + 1.0e-9);
            double phase = juce::jmax (0.0, q - step);
            if (phase > 1.0 - 1.0e-9) { ++step; phase = 0.0; }
            if (step >= len) { step %= len; }
            if (step != h.step || std::abs (phase - h.phase) > 1.0e-9) ++moved;
            StepHit n = h;
            n.step = step;
            n.phase = phase;
            // one hit per pad (per note on the bass) on each spot: keep the louder
            auto same = std::find_if (snapped.begin(), snapped.end(), [&] (const StepHit& o)
            {
                return o.step == n.step && std::abs (o.phase - n.phase) < 1.0e-9 && (! bassLane || o.note == n.note);
            });
            if (same != snapped.end()) { if (n.velocity > same->velocity) *same = n; continue; }
            snapped.push_back (n);
            settings.push_back (templateFor (h.step));
        }
        for (const auto& [s, t] : templates) lane.steps[(size_t) s] = Step{};
        lane.hits.clear();
        for (size_t i = 0; i < snapped.size(); ++i)
        {
            const auto& n = snapped[i];
            auto& st = lane.steps[(size_t) n.step];
            if (! st.on)
            {
                st = settings[i];
                st.on = true;
            }
            if (bassLane) st.note = n.note;
            lane.addHit (n);
        }
    }
    return moved;
}

bool Sequencer::moveStep (int index, int from, int to)
{
    if (index < 0 || index >= patternCount() || from == to) return false;
    auto& pat = patterns[(size_t) index];
    const int patLen = juce::jlimit (1, kMaxSteps, pat.length);
    bool moved = false;
    for (auto& lane : pat.lanes)
    {
        if (! lane.isSound()) continue;
        const int len = juce::jlimit (1, kMaxSteps, lane.lengthIn (patLen));
        if (from < 0 || to < 0 || from >= len || to >= len || ! lane.steps[(size_t) from].on) continue;
        const Step source = lane.steps[(size_t) from];
        std::vector<StepHit> movedHits;
        std::vector<StepHit> kept;
        for (const auto& h : lane.hits)
            (h.step == from ? movedHits : kept).push_back (h);
        lane.hits = std::move (kept);
        lane.steps[(size_t) from] = Step{};
        auto& target = lane.steps[(size_t) to];
        if (! target.on) target = source;
        for (auto h : movedHits)
        {
            h.step = to;
            h.phase = 0.0;
            lane.addHit (h);
        }
        moved = true;
    }
    return moved;
}

bool Sequencer::eraseStep (const EraseRequest& e)
{
    Pattern* pat = nullptr;
    if (e.pattern == drumWorkIndex()) { if (drumWorkMode.load()) pat = &drumWork; }
    else if (e.pattern == bassWorkIndex()) { if (bassWorkMode.load()) pat = &bassWork; }
    else if (e.pattern == trackWorkIndex()) { if (trackWorkMode.load()) pat = &trackWork; }
    else if (e.pattern >= 0 && e.pattern < patternCount()) pat = &patterns[(size_t) e.pattern];
    if (pat == nullptr || e.step < 0) return false;

    const int len = juce::jlimit (1, kMaxSteps, pat->length);
    for (auto& l : pat->lanes)
        if (l.kind == e.kind && (e.kind == LaneKind::bass || (l.index == e.index && (e.kind != LaneKind::trackPad || l.trackUid == e.trackUid))))
        {
            const int step = e.step % juce::jlimit (1, kMaxSteps, l.lengthIn (len));
            const bool had = l.steps[(size_t) step].on || ! l.hitsAt (step).empty();
            l.steps[(size_t) step] = Step{};
            std::erase_if (l.hits, [step] (const StepHit& h) { return h.step == step; });
            return had;
        }
    return false;
}

void Sequencer::applyRecordedHit (const RecordedHit& h)
{
    auto& pat = h.pattern == bassWorkIndex() ? bassWork : h.pattern == trackWorkIndex() ? trackWork : patterns[(size_t) patternIndex (h.pattern)];
    if (const auto owner = patternInstrument (pat); owner && *owner != instrumentOf (h.kind, h.trackUid))
        return;
    const double sb = stepBeats (pat.stepSize);
    const int len = juce::jlimit (1, kMaxSteps, pat.length);

    if (h.kind == LaneKind::bass && h.off)
    {
        if (held.note != h.note || held.pattern != h.pattern) return;
        const int ties = juce::jlimit (1, kMaxTies, (int) std::lround ((h.beat - held.beat) / sb));
        for (auto& l : pat.lanes)
            if (l.kind == LaneKind::bass)
            {
                auto& st = l.steps[(size_t) held.step];
                const auto hits = l.hitsAt (held.step);
                if (held.hit < hits.size())
                {
                    hits[held.hit].holdBeats = juce::jlimit (0.001, kMaxTies * sb, h.beat - held.beat);
                    st.ties = (uint8_t) ties;
                }
                break;
            }
        held = {};
        return;
    }

    const double position = juce::jmax (0.0, h.beat) / sb;
    const auto n = (int64_t) std::floor (position);
    const int step = (int) (n % len);

    Lane* lane = nullptr;
    for (auto& l : pat.lanes)
        if (l.kind == h.kind && (h.kind == LaneKind::bass || (l.index == h.index && (h.kind != LaneKind::trackPad || l.trackUid == h.trackUid))))
        {
            lane = &l;
            break;
        }
    if (lane == nullptr)
    {
        if (pat.lanes.size() >= (size_t) kMaxLanes) return;
        Lane l;
        l.kind = h.kind;
        l.index = h.kind == LaneKind::bass ? 0 : h.index;
        l.trackUid = h.trackUid;
        pat.lanes.push_back (l);
        lane = &pat.lanes.back();
    }
    const int laneLen = juce::jlimit (1, kMaxSteps, lane->lengthIn (len));
    const int laneStep = step % laneLen;
    auto& st = lane->steps[(size_t) laneStep];
    st.on = true;
    const auto note = (uint8_t) juce::jlimit (0, 127, h.note);
    const auto hit = lane->addHit ({ laneStep, position - (double) n, 0.0, h.velocity, note });
    if (h.kind == LaneKind::bass)
    {
        st.note = (uint8_t) juce::jlimit (0, 127, h.note);
        st.ties = 1;
        held = { h.note, h.pattern, laneStep, hit, h.beat };
    }
}

//==============================================================================
void Sequencer::emit (const Pattern& pat, int patIndex, const SongRow* row, double origin, double lo, double hi,
                      double w0, int sampleBase, double bps, int numSamples, double bpm, Event* out, int maxEvents, int& count,
                      bool trackPreview, bool updateCutoff)
{
    if (hi <= lo) return;
    const double sb = stepBeats (pat.stepSize);
    const int patLen = juce::jlimit (1, kMaxSteps, pat.length);
    // swing moves a note up to half a swing note later: look back far enough to catch it
    const int swingLookback = pat.swing != 50 ? (int) std::ceil (0.5 * 4.0 / (pat.swingDivision == 8 ? 8 : 16) / sb) : 0;
    auto swung = [&] (double t) { return origin + swungBeat (pat, t - origin); };
    const double flamBeats = juce::jlimit (0, 24, flam.load()) * 0.002 * bpm / 60.0;
    const int chance = juce::jlimit (0, 100, probability.load());
    const double quantizeGrid = quantizeOn.load() ? 4.0 / juce::jmax (1, quantizeDivision.load()) : 0.0;
    const int quantizeLookaround = (int) std::ceil (quantizeGrid * 0.5 / sb);
    const int flamLookahead = (int) std::ceil (flamBeats / sb);

    bool anySolo = false;
    const Lane* accentLane = nullptr;
    for (const auto& l : pat.lanes)
    {
        if (l.isSound())
        {
            if (! trackPreview || row->owns (l)) anySolo = anySolo || l.solo;
        }
        else if (accentLane == nullptr && ! l.mute) accentLane = &l;
    }
    // Solo wins over mute: a soloed lane plays even if it's muted
    auto audible = [&] (const Lane& l)
    {
        return (! trackPreview || row->owns (l)) && (anySolo ? l.solo : ! l.mute);
    };

    const int64_t firstN = juce::jmax ((int64_t) 0, (int64_t) std::floor ((lo - origin) / sb) - 2 - quantizeLookaround - swingLookback);
    const int64_t lastN = (int64_t) std::floor ((hi - origin) / sb) + 1 + quantizeLookaround + flamLookahead;

    for (int64_t n = firstN; n <= lastN; ++n)
    {
        auto accentAt = [&] (int64_t step)
        {
            if (accentLane == nullptr) return false;
            const int len = juce::jlimit (1, kMaxSteps, accentLane->lengthIn (patLen));
            return accentLane->steps[(size_t) (step % len)].on;
        };
        const bool accent = accentAt (n);
        const double base = swung (origin + (double) n * sb);

        // filter automation (the drums' FX bus): the step's value, if it has one, from its start
        if (updateCutoff && (row == nullptr || row->kind == RowKind::drums) && base >= lo && base < hi)
        {
            const int c = pat.cutoff[(size_t) (n % patLen)];
            if (c >= 0) cutoffNow.store (c, std::memory_order_relaxed);
            else if (! pat.hasCutoff()) cutoffNow.store (-1, std::memory_order_relaxed);
        }

        // Rand: of the lanes with Rand on this step, one plays (the same pick for every row)
        int randPick = -1;
        {
            int candidates = 0;
            for (const auto& l : pat.lanes)
            {
                const auto& st = l.steps[(size_t) (n % juce::jlimit (1, kMaxSteps, l.lengthIn (patLen)))];
                if (l.isSound() && audible (l) && st.on && st.rand) ++candidates;
            }
            if (candidates > 0) randPick = (int) (hashStep (patIndex * kMaxLanes + 977, n, salt) % (uint32_t) candidates);
        }
        int randIndex = 0;

        for (int li = 0; li < (int) pat.lanes.size(); ++li)
        {
            const auto& lane = pat.lanes[(size_t) li];
            if (! lane.isSound() || ! audible (lane)) continue;
            const int len = juce::jlimit (1, kMaxSteps, lane.lengthIn (patLen));
            const auto& st = lane.steps[(size_t) (n % len)];
            if (! st.on) continue;
            if (st.rand && randIndex++ != randPick) continue;
            if (row != nullptr && ! row->owns (lane)) continue;
            if (st.prob && (int) (hashStep (patIndex * kMaxLanes + li, n, salt) % 100u) >= chance) continue;

            const bool bassLane = lane.kind == LaneKind::bass;
            const int reps = bassLane ? 1 : juce::jmax (1, (int) st.repeat);
            const double sub = sb / reps;
            const double holdBeats = bassLane ? juce::jlimit (1, kMaxTies, (int) st.ties) * sb * 0.95 : 0.9 * sub;
            auto hit = [&] (double t, float level, int note, double gate, float velocity, bool accented)
            {
                if (t < lo || t >= hi || count >= maxEvents) return;
                Event& e = out[count++];
                e = Event{};
                e.offset = juce::jlimit (0, numSamples - 1, sampleBase + (int) ((t - w0) / bps));
                e.lane = li;
                e.pattern = patIndex;
                e.kind = lane.kind;
                e.index = lane.index;
                e.trackUid = lane.trackUid;
                e.note = note;
                e.playedVelocity = velocity;
                if (row != nullptr && row->kind == RowKind::drums) e.machine = row->machine;
                if (row != nullptr && row->kind == RowKind::bass) e.voice = row->layer > 0 ? 1 : 0;
                else if (patIndex == drumWorkIndex()) e.machine = drumWorkMachine.load (std::memory_order_relaxed);
                e.accent = accented;
                e.level = level;
                e.lengthSamples = juce::jmax (1, (int) (gate / bps));
            };
            auto playHit = [&] (double start, int note, double gate, float velocity, bool accented)
            {
                for (int r = 0; r < reps; ++r) hit (start + r * sub, 1.0f, note, gate, velocity, accented);
                if (st.flam && flamBeats > 0.0 && ! bassLane)
                    hit (start - flamBeats, 0.5f, note, gate, velocity, accented);
            };
            const auto hits = lane.hitsAt ((int) (n % len));
            if (hits.empty())
                playHit (base, st.note, holdBeats, -1.0f, accent);
            else
            {
                for (size_t hi2 = 0; hi2 < hits.size(); ++hi2)
                {
                    const auto& recorded = hits[hi2];
                    // the bass note being recorded is still held: the key plays it, until you let go
                    // (played back now, its one-step length would cut the held key short)
                    if (bassLane && held.note >= 0 && getTakeState() == TakeState::recording
                        && patIndex == patternIndex (held.pattern)
                        && (int) (n % len) == held.step && hi2 == held.hit) continue;
                    double start = origin + ((double) n + recorded.phase) * sb;
                    bool recordedAccent = accent;
                    if (quantizeGrid > 0.0)
                    {
                        // Re-anchor the grid at each pattern repeat. Keep the end boundary at its
                        // real playback time so a late hit can land at the start of the next loop.
                        const int64_t within = n % patLen;
                        const double playedBeat = ((double) within + recorded.phase) * sb;
                        const double snapped = juce::jmin (patLen * sb, std::round (playedBeat / quantizeGrid) * quantizeGrid);
                        start = origin + (double) (n - within) * sb + snapped;
                        recordedAccent = accentAt (n - within + (int64_t) std::floor (snapped / sb + 1.0e-9));
                    }
                    start = swung (start);
                    playHit (start, recorded.note, recorded.holdBeats > 0.0 ? recorded.holdBeats : holdBeats,
                             recorded.velocity, recordedAccent);
                }
            }
        }
    }
}

int Sequencer::process (int numSamples, double sr, double bpm, bool hostPlaying, double hostPpq,
                        Event* out, int maxEvents)
{
    int count = 0;
    if (hostPlaying && ! wasHostPlaying) { ++salt; patternOrigin = 0.0; }
    else if (hostPlaying && std::abs (hostPpq - lastEnd) > 0.01)
    {
        // Live jumped (a loop, or you moved the song position). A take in progress carries on counting
        // its bars from where it was, and its pattern stays lined up with it; otherwise patterns line up
        // with bar 1 again.
        const auto st = getTakeState();
        if (st == TakeState::countIn || st == TakeState::recording)
        {
            takeShift.store (takeShift.load() + (lastEnd - hostPpq));
            patternOrigin = takeStart.load() - takeShift.load();
        }
        else patternOrigin = 0.0;
    }
    wasHostPlaying = hostPlaying;

    double start = 0.0;
    const int route = toolbarTarget();
    const bool stoppedByToolbar = route == toolbarStopped;
    if (hostPlaying && ! stoppedByToolbar)
    {
        start = hostPpq;
        hostDriven.store (true, std::memory_order_relaxed);
    }
    else if (internalPlay.load (std::memory_order_relaxed))
    {
        if (restartRequested.exchange (false))
        {
            internalPpq = playsSong() && song.loop ? song.loopStart * kBeatsPerBar : 0.0;
            patternOrigin = 0.0;
            // a take from a stop starts its count-in bars before the pattern's first step
            if (getTakeState() == TakeState::armed && takeFromStop.load())
                internalPpq = -juce::jlimit (1, 4, countInBars.load()) * kBeatsPerBar;
            // so does the Drums page's Rec
            if (overdubFromStop.exchange (false))
            {
                internalPpq = -juce::jlimit (1, 4, countInBars.load()) * kBeatsPerBar;
                overdubStart = 0.0;
            }
            ++salt;
        }
        start = internalPpq;
        hostDriven.store (false, std::memory_order_relaxed);
    }
    else
    {
        if (getTakeState() != TakeState::idle && getTakeState() != TakeState::armed) stopTake();   // stopped mid-take
        if (! overdubFromStop.load()) drumOverdub = false;   // stopped: the Drums page's Rec ends too
        numClicks = 0;
        hostDriven.store (hostPlaying, std::memory_order_relaxed);
        running.store (false, std::memory_order_relaxed);
        shownStep.store (-1, std::memory_order_relaxed);
        cutoffNow.store (-1, std::memory_order_relaxed);
        songBeat.store (-1.0, std::memory_order_relaxed);
        return 0;
    }
    running.store (true, std::memory_order_relaxed);

    if (! (bpm > 0.0)) bpm = 120.0;
    if (! (sr > 0.0)) sr = 44100.0;
    const double bps = bpm / 60.0 / sr;
    double end = start + numSamples * bps;
    blockStart = start;
    blockBeatsPerSample = bps;
    lastEnd = end;
    const bool songPlayback = playsSong();
    if (! drumWorkMode.load (std::memory_order_relaxed)) drumOverdub = false;   // left the Drums page
    if (! songPlayback && route == 0)
    {
        runTake (start, end, bps, numSamples, sr);
        if (drumOverdub.load (std::memory_order_relaxed) && getTakeState() == TakeState::idle)
            addOverdubClicks (start, end, bps, numSamples);
    }
    else
    {
        numClicks = 0;
        if (getTakeState() != TakeState::idle) stopTake();
    }

    if (! songPlayback)
    {
        if (! hostPlaying) internalPpq = end;
        songBeat.store (-1.0, std::memory_order_relaxed);
        const auto& pat = pattern();
        const auto loopOrigin = [] (const Pattern& p, double beat)
        {
            const double length = juce::jlimit (1, kMaxSteps, p.length) * stepBeats (p.stepSize);
            return beat - std::ceil (beat / length - 1.0e-9) * length;
        };
        const double org = loopOrigin (pat, patternOrigin);
        workOriginNow = org;
        const double rel = start - org;
        shownStep.store (rel < 0.0 ? -1 : (int) std::floor (rel / stepBeats (pat.stepSize)), std::memory_order_relaxed);
        if (route == toolbarGrid) { stop(); return 0; } // The arrangement was cleared during playback.

        // While a new take records into an empty slot, a pattern already playing can stay audible.
        // Its sequenced hits go straight to playback and never enter the take's input queue.
        const bool work = workPattern() != nullptr;
        const int monitor = ! work && getTakeState() != TakeState::idle ? takeMonitorPattern.load() : -1;
        const auto& audiblePattern = monitor >= 0 ? patterns[(size_t) monitor] : pat;
        const double audibleOrigin = monitor >= 0 ? loopOrigin (audiblePattern, takeMonitorOrigin) : org;
        SongRow trackRow;
        trackRow.kind = RowKind::track;
        trackRow.trackUid = monitor >= 0 ? takeMonitorTrack.load() : route;
        const bool trackPreview = trackRow.trackUid > 0;
        const int audibleIndex = work ? workIndex() : monitor >= 0 ? monitor : current.load();
        bool hasCutoff = ! trackPreview && audiblePattern.hasCutoff();
        emit (audiblePattern, audibleIndex, trackPreview ? &trackRow : nullptr,
              audibleOrigin, start, end, start, 0, bps, numSamples, bpm, out, maxEvents, count, trackPreview, hasCutoff);
        if (route == 0 && ! work)   // the working pattern plays on its own
            for (const auto& layer : auditionLayers)
            {
                const int index = layer.load (std::memory_order_relaxed);
                if (index < 0 || index == audibleIndex || index == current.load()) continue;
                const auto& other = patterns[(size_t) index];
                const bool useCutoff = ! hasCutoff && other.hasCutoff();
                emit (other, index, nullptr, loopOrigin (other, monitor >= 0 ? takeMonitorOrigin : patternOrigin),
                      start, end, start, 0, bps, numSamples, bpm, out, maxEvents, count, false, useCutoff);
                hasCutoff = hasCutoff || useCutoff;
            }
        if (! hasCutoff) cutoffNow.store (-1, std::memory_order_relaxed);
        return count;
    }

    // the song: the loop wraps it (when SliceLab plays it by itself, it stops at the end)
    const double songEnd = song.lengthBars() * kBeatsPerBar;
    const int loopA = juce::jlimit (0, kMaxSongBars - 1, song.loopStart);
    const int loopB = juce::jlimit (loopA, kMaxSongBars - 1, song.loopEnd);
    const double l0 = loopA * kBeatsPerBar, l1 = (loopB + 1) * kBeatsPerBar;
    const bool wrap = song.loop;
    if (wrap && ! hostPlaying && (start >= l1 || start < l0)) { start = l0; end = start + numSamples * bps; }
    if (wrap && hostPlaying && start >= l1)
    {
        // Live keeps counting on: from Live's position, play into the loop and round it again and
        // again (starting before the loop plays up to it first, like a loop brace in Live)
        start = l0 + std::fmod (start - l0, l1 - l0);
        end = start + numSamples * bps;
    }
    if (! hostPlaying && ! song.loop && start >= songEnd)
    {
        stop();
        songBeat.store (-1.0, std::memory_order_relaxed);
        return 0;
    }
    songBeat.store (start, std::memory_order_relaxed);

    // On the Drums page the working pattern plays along with the Grid, in place of its Drums row,
    // looping from the start of the Grid loop (or bar 1), so new steps are heard against the arrangement.
    const Pattern* workPat = workPattern();
    const bool work = workPat != nullptr, bassWorking = work && workPat == &bassWork, trackWorking = work && workPat == &trackWork;
    const int workTrack = trackWorkUid.load (std::memory_order_relaxed);
    const int workIdx = workIndex();
    const double workOrigin = song.loop ? l0 : 0.0;
    workOriginNow = workOrigin;
    if (work)
    {
        const double stepLen = stepBeats (workPat->stepSize);
        const int len = juce::jlimit (1, kMaxSteps, workPat->length);
        const int step = (int) std::floor ((start - workOrigin) / stepLen + 1.0e-9);
        shownStep.store (step < 0 ? -1 : step % len, std::memory_order_relaxed);
    }
    else
    {
        // the pattern on screen (Seq page): its step, wherever a block of it plays now
        const int cur = patternIndex (current.load (std::memory_order_relaxed));
        int step = -1;
        for (const auto& r : song.rows)
        {
            for (const auto& bk : r.blocks)
            {
                const double bs = bk.start * kBeatsPerBar, be = bk.end() * kBeatsPerBar;
                if (patternIndex (bk.pattern) != cur || start < bs || start >= be) continue;
                const auto& p = patterns[(size_t) cur];
                step = (int) std::floor ((start - bs) / stepBeats (p.stepSize) + 1.0e-9) % juce::jlimit (1, kMaxSteps, p.length);
                break;
            }
            if (step >= 0) break;
        }
        shownStep.store (step, std::memory_order_relaxed);
    }

    auto playWindow = [&] (double a, double b, int sampleBase)
    {
        bool anySolo = false;
        for (const auto& r : song.rows) anySolo = anySolo || r.solo;
        if (work)
            emit (*workPat, workIdx, nullptr, workOrigin, juce::jmax (a, workOrigin), b, a, sampleBase,
                  bps, numSamples, bpm, out, maxEvents, count);
        for (const auto& r : song.rows)
        {
            if (r.mute || (anySolo && ! r.solo)
                || (trackWorking && r.kind == RowKind::track && r.trackUid == workTrack)
                || (work && ! bassWorking && ! trackWorking && r.kind == RowKind::drums && r.layer == 0
                    && r.machine == drumWorkMachine.load (std::memory_order_relaxed))   // the rows added under it play along
                || (bassWorking && r.kind == RowKind::bass && r.layer == 0)) continue;   // Bass 2 plays along
            for (const auto& bk : r.blocks)
            {
                const double bs = bk.start * kBeatsPerBar, be = bk.end() * kBeatsPerBar;
                if (be <= a || bs >= b) continue;
                const int pi = patternIndex (bk.pattern);
                emit (patterns[(size_t) pi], pi, &r, bs, juce::jmax (a, bs), juce::jmin (b, be), a, sampleBase,
                      bps, numSamples, bpm, out, maxEvents, count);
            }
        }
    };

    if (wrap && end > l1)
    {
        const int split = juce::jlimit (0, numSamples, (int) std::ceil ((l1 - start) / bps));
        playWindow (start, l1, 0);
        const double restStart = l0;
        playWindow (restStart, restStart + (numSamples - split) * bps, split);
        if (! hostPlaying) internalPpq = restStart + (numSamples - split) * bps;
    }
    else
    {
        playWindow (start, end, 0);
        if (! hostPlaying) internalPpq = end;
    }
    return count;
}

//==============================================================================
namespace
{
    const char* const digits = "0123456789abcdefghijklmnopqrstuv";
    int repeatCode (int r) { return r >= 8 ? 3 : r >= 4 ? 2 : r >= 2 ? 1 : 0; }
}

juce::String Sequencer::encodeSteps (const Lane& l)
{
    juce::String s;
    for (const auto& st : l.steps)
    {
        const int v = (st.on ? 1 : 0) | (st.prob ? 2 : 0) | (st.flam ? 4 : 0) | (repeatCode (st.repeat) << 3);
        s += digits[v];
    }
    while (s.endsWithChar ('0')) s = s.dropLastCharacters (1);
    return s;
}

void Sequencer::decodeSteps (Lane& l, const juce::String& s)
{
    l.clear();
    for (int i = 0; i < juce::jmin (kMaxSteps, s.length()); ++i)
    {
        const int v = juce::String (digits).indexOfChar (s[i]);
        if (v < 0) continue;
        auto& st = l.steps[(size_t) i];
        st.on = (v & 1) != 0;
        st.prob = (v & 2) != 0;
        st.flam = (v & 4) != 0;
        st.repeat = (uint8_t) (1 << ((v >> 3) & 3));
    }
}

juce::ValueTree Sequencer::toTree (const std::function<int (int)>& uidToIndex) const
{
    juce::ValueTree t ("SEQUENCER");
    t.setProperty ("bassAsHeard", true, nullptr);   // bass notes are the pitches heard (the Octave dial included)
    t.setProperty ("current", current.load(), nullptr);
    t.setProperty ("prob", probability.load(), nullptr);
    t.setProperty ("flam", flam.load(), nullptr);
    t.setProperty ("countIn", countInBars.load(), nullptr);
    t.setProperty ("takeBars", takeBars.load(), nullptr);
    t.setProperty ("quantizeOn", quantizeOn.load(), nullptr);
    t.setProperty ("quantizeDivision", quantizeDivision.load(), nullptr);
    t.setProperty ("clickRec", clickWhileRecording.load(), nullptr);
    const auto patternTree = [&uidToIndex] (const Pattern& p)
    {
        juce::ValueTree pt ("PATTERN");
        pt.setProperty ("length", p.length, nullptr);
        pt.setProperty ("stepSize", p.stepSize, nullptr);
        if (p.swing != 50) pt.setProperty ("swing", p.swing, nullptr);
        if (p.swingDivision != 16) pt.setProperty ("swingDivision", p.swingDivision, nullptr);
        if (p.drumDraft) pt.setProperty ("drumDraft", true, nullptr);
        if (p.drumMachine == 1) pt.setProperty ("machine", 1, nullptr);
        if (p.bassSound) pt.appendChild (p.bassSound->toTree(), nullptr);
        if (p.hasCutoff())
        {
            juce::StringArray cs;   // "step:value"
            for (int i = 0; i < kMaxSteps; ++i)
                if (p.cutoff[(size_t) i] >= 0) cs.add (juce::String (i) + ":" + juce::String ((int) p.cutoff[(size_t) i]));
            pt.setProperty ("cutoff", cs.joinIntoString (" "), nullptr);
        }
        for (const auto& l : p.lanes)
        {
            juce::ValueTree lt ("LANE");
            lt.setProperty ("kind", (int) l.kind, nullptr);
            lt.setProperty ("index", l.index, nullptr);
            if (l.kind == LaneKind::trackPad)
            {
                const int ti = uidToIndex (l.trackUid);
                if (ti < 0) continue;   // its track is gone
                lt.setProperty ("track", ti, nullptr);
            }
            if (l.length > 0) lt.setProperty ("length", l.length, nullptr);
            if (l.mute) lt.setProperty ("mute", true, nullptr);
            if (l.solo) lt.setProperty ("solo", true, nullptr);
            lt.setProperty ("steps", encodeSteps (l), nullptr);
            {
                juce::String r;            // Rand flags, one character per step
                for (const auto& st : l.steps) r += st.rand ? '1' : '0';
                while (r.endsWithChar ('0')) r = r.dropLastCharacters (1);
                if (r.isNotEmpty()) lt.setProperty ("rand", r, nullptr);
            }
            if (l.kind == LaneKind::bass)
            {
                juce::StringArray notes;   // "step:note:ties" for each note
                for (int i = 0; i < kMaxSteps; ++i)
                    if (l.steps[(size_t) i].on)
                        notes.add (juce::String (i) + ":" + juce::String ((int) l.steps[(size_t) i].note) + ":" + juce::String ((int) l.steps[(size_t) i].ties));
                lt.setProperty ("notes", notes.joinIntoString (" "), nullptr);
            }
            for (const auto& h : l.hits)
            {
                juce::ValueTree hit ("HIT");
                hit.setProperty ("step", h.step, nullptr);
                hit.setProperty ("phase", h.phase, nullptr);
                hit.setProperty ("hold", h.holdBeats, nullptr);
                hit.setProperty ("velocity", h.velocity, nullptr);
                hit.setProperty ("note", (int) h.note, nullptr);
                lt.appendChild (hit, nullptr);
            }
            pt.appendChild (lt, nullptr);
        }
        return pt;
    };
    for (const auto& p : patterns) t.appendChild (patternTree (p), nullptr);
    {
        // the Drums page's working pattern (not one of the patterns above)
        // one per machine (the selected machine's first)
        const int machine = drumWorkMachine.load();
        for (const int m : { machine, 1 - machine })
        {
            const auto& work = m == machine ? drumWork : drumWorkOther;
            const int from = m == machine ? drumWorkFrom.load() : drumWorkOtherFrom;
            juce::ValueTree wt ("DRUM_WORK");
            wt.setProperty ("machine", m, nullptr);
            wt.setProperty ("bound", true, nullptr);   // it is that pattern (no separate save)
            if (from >= 0) wt.setProperty ("from", from, nullptr);
            wt.appendChild (patternTree (work), nullptr);
            t.appendChild (wt, nullptr);
        }
        juce::ValueTree bt ("BASS_WORK");   // the Bass page's
        if (bassWorkFrom.load() >= 0) bt.setProperty ("from", bassWorkFrom.load(), nullptr);
        bt.appendChild (patternTree (bassWork), nullptr);
        t.appendChild (bt, nullptr);
        // the Tracks page's, one per track (by track index, as the lanes are)
        auto addTrackWork = [&] (int uid, const Pattern& p, int from)
        {
            const int index = uid > 0 ? uidToIndex (uid) : -1;
            if (index < 0) return;
            juce::ValueTree tw ("TRACK_WORK");
            tw.setProperty ("track", index, nullptr);
            if (from >= 0) tw.setProperty ("from", from, nullptr);
            tw.appendChild (patternTree (p), nullptr);
            t.appendChild (tw, nullptr);
        };
        addTrackWork (trackWorkUid.load(), trackWork, trackWorkFrom.load());
        for (const auto& w : trackWorkParked) addTrackWork (w.uid, w.pattern, w.from);
    }

    juce::ValueTree st ("SONG");
    st.setProperty ("songMode", songMode.load(), nullptr);
    st.setProperty ("loop", song.loop, nullptr);
    st.setProperty ("loopStart", song.loopStart, nullptr);
    st.setProperty ("loopEnd", song.loopEnd, nullptr);
    for (const auto& r : song.rows)
    {
        juce::ValueTree rt ("ROW");
        rt.setProperty ("kind", (int) r.kind, nullptr);
        if (r.kind == RowKind::drums && r.machine != 0) rt.setProperty ("machine", r.machine, nullptr);
        if (r.layer > 0) rt.setProperty ("layer", r.layer, nullptr);
        if (r.kind == RowKind::track)
        {
            const int ti = uidToIndex (r.trackUid);
            if (ti < 0) continue;
            rt.setProperty ("track", ti, nullptr);
        }
        if (r.mute) rt.setProperty ("mute", true, nullptr);
        if (r.solo) rt.setProperty ("solo", true, nullptr);
        juce::StringArray blocks;   // "pattern:start:bars"
        for (const auto& b : r.blocks)
            blocks.add (juce::String (b.pattern) + ":" + juce::String (b.start) + ":" + juce::String (b.bars));
        rt.setProperty ("blocks", blocks.joinIntoString (" "), nullptr);
        st.appendChild (rt, nullptr);
    }
    t.appendChild (st, nullptr);
    return t;
}

void Sequencer::fromTree (const juce::ValueTree& t, const std::function<int (int)>& indexToUid)
{
    stop();
    bassNotesAsHeard = ! t.isValid() || (bool) t.getProperty ("bassAsHeard", false);
    const auto count = std::count_if (t.begin(), t.end(), [] (const auto& child) { return child.hasType ("PATTERN"); });
    patterns.clear();
    patterns.reserve ((size_t) kMaxPatterns);
    patterns.resize ((size_t) juce::jlimit (kNumPatterns, kMaxPatterns, (int) count));
    for (auto& p : patterns) p.lanes = defaultLanes();
    song = Song{};
    songMode = false;
    recording = false;
    takeState.store ((int) TakeState::idle);
    lastTake = -1;
    countInBars = 1;
    takeBars = 4;
    clickWhileRecording = true;
    quantizeOn = true;
    quantizeDivision = 16;
    held = {};
    current = 0;
    drumWork = Pattern{};
    drumWork.lanes = defaultLanes();
    drumWork.length = 64;        // the Drums page starts at 4 bars
    drumWorkFrom = -1;
    drumWorkOther = Pattern{};
    drumWorkOther.lanes = defaultLanes();
    drumWorkOther.length = 64;
    drumWorkOtherFrom = -1;
    drumWorkMachine = 0;
    bassWork = Pattern{};
    bassWorkFrom = -1;
    trackWork = Pattern{};
    trackWorkFrom = -1;
    trackWorkUid = 0;
    trackWorkParked.clear();
    probability = 50;
    flam = 8;
    if (! t.hasType ("SEQUENCER")) return;

    current = patternIndex ((int) t.getProperty ("current", 0));
    // older projects had one swing for the whole sequencer, on every second step: it becomes
    // each pattern's own
    const int legacySwing = juce::jlimit (kSwingMin, kSwingMax, (int) t.getProperty ("swing", 50));
    probability = juce::jlimit (0, 100, (int) t.getProperty ("prob", 50));
    flam = juce::jlimit (0, 24, (int) t.getProperty ("flam", 8));
    auto pick = [] (int v, std::initializer_list<int> ok, int def) { for (int o : ok) if (o == v) return v; return def; };
    countInBars = pick ((int) t.getProperty ("countIn", 1), { 1, 2, 4 }, 1);
    takeBars = pick ((int) t.getProperty ("takeBars", 4), { 1, 2, 4, 8, 16 }, 4);
    clickWhileRecording = (bool) t.getProperty ("clickRec", true);
    quantizeOn = (bool) t.getProperty ("quantizeOn", true);
    quantizeDivision = pick ((int) t.getProperty ("quantizeDivision", 16), { 4, 8, 16, 32, 64 }, 16);

    const auto readPattern = [&indexToUid, legacySwing] (Pattern& p, const juce::ValueTree& pt)
    {
        p.length = juce::jlimit (1, kMaxSteps, (int) pt.getProperty ("length", 16));
        p.stepSize = juce::jlimit (0, numStepSizes - 1, (int) pt.getProperty ("stepSize", (int) sixteenth));
        p.swing = juce::jlimit (kSwingMin, kSwingMax, (int) pt.getProperty ("swing", legacySwing));
        p.swingDivision = (int) pt.getProperty ("swingDivision", p.stepSize == eighth ? 8 : 16) == 8 ? 8 : 16;
        p.drumDraft = (bool) pt.getProperty ("drumDraft", false);
        // sets from before drum patterns played the knobs kept a copy of them: only its machine counts now
        if (const auto kit = pt.getChildWithName ("DRUM_KIT"); kit.isValid())
            p.drumMachine = DrumSynth::Kit::fromTree (kit).hybrid ? 1 : 0;
        p.drumMachine = juce::jlimit (0, 1, (int) pt.getProperty ("machine", p.drumMachine));
        p.bassSound = BassSynth::Sound::fromTree (pt.getChildWithName ("BASS_SOUND"));
        p.cutoff.fill (-1);
        for (const auto& tok : juce::StringArray::fromTokens (pt.getProperty ("cutoff").toString(), " ", {}))
        {
            const int i = tok.upToFirstOccurrenceOf (":", false, false).getIntValue();
            if (i >= 0 && i < kMaxSteps && tok.containsChar (':'))
                p.cutoff[(size_t) i] = (int16_t) juce::jlimit (0, 255, tok.fromFirstOccurrenceOf (":", false, false).getIntValue());
        }
        p.lanes.clear();
        for (const auto& lt : pt)
        {
            if (! lt.hasType ("LANE")) continue;
            if (p.lanes.size() >= (size_t) kMaxLanes) break;
            Lane l;
            l.kind = (LaneKind) juce::jlimit (0, kNumLaneKinds - 1, (int) lt.getProperty ("kind", 1));
            l.index = juce::jlimit (0, 127, (int) lt.getProperty ("index", 0));
            if (l.kind == LaneKind::drum) l.index = juce::jmin (l.index, 10);
            if (l.kind == LaneKind::trackPad)
            {
                l.trackUid = indexToUid ((int) lt.getProperty ("track", -1));
                if (l.trackUid <= 0) continue;
            }
            l.length = juce::jlimit (0, kMaxSteps, (int) lt.getProperty ("length", 0));
            l.mute = lt.getProperty ("mute", false);
            l.solo = lt.getProperty ("solo", false);
            decodeSteps (l, lt.getProperty ("steps").toString());
            {
                const auto r = lt.getProperty ("rand").toString();
                for (int i = 0; i < juce::jmin (kMaxSteps, r.length()); ++i) l.steps[(size_t) i].rand = r[i] == '1';
            }
            if (l.kind == LaneKind::bass)
            {
                l.index = 0;
                for (const auto& tok : juce::StringArray::fromTokens (lt.getProperty ("notes").toString(), " ", {}))
                {
                    const auto parts = juce::StringArray::fromTokens (tok, ":", {});
                    const int i = parts[0].getIntValue();
                    if (parts.size() != 3 || i < 0 || i >= kMaxSteps) continue;
                    l.steps[(size_t) i].note = (uint8_t) juce::jlimit (0, 127, parts[1].getIntValue());
                    l.steps[(size_t) i].ties = (uint8_t) juce::jlimit (1, kMaxTies, parts[2].getIntValue());
                }
            }
            for (const auto& hit : lt)
            {
                if (! hit.hasType ("HIT")) continue;
                const int i = (int) hit.getProperty ("step", -1);
                const double phase = (double) hit.getProperty ("phase", 0.0);
                const double hold = (double) hit.getProperty ("hold", 0.0);
                const double velocity = (double) hit.getProperty ("velocity", 1.0);
                if (i < 0 || i >= kMaxSteps || ! (phase >= 0.0 && phase < 1.0)
                    || ! std::isfinite (hold) || ! std::isfinite (velocity)) continue;
                l.addHit ({ i, phase, juce::jlimit (0.0, 16.0, hold),
                    (float) juce::jlimit (0.0, 1.0, velocity),
                    (uint8_t) juce::jlimit (0, 127, (int) hit.getProperty ("note", 36)) });
            }
            p.lanes.push_back (std::move (l));
        }
    };

    int pi = 0;
    bool hadWork = false;
    std::array<bool, 2> drumWorkBound { false, false };
    for (const auto& pt : t)
    {
        if (pt.hasType ("SONG"))
        {
            songMode = (bool) pt.getProperty ("songMode", false);
            song.loop = pt.getProperty ("loop", false);
            song.loopStart = juce::jlimit (0, kMaxSongBars - 1, (int) pt.getProperty ("loopStart", 0));
            song.loopEnd = juce::jlimit (song.loopStart, kMaxSongBars - 1, (int) pt.getProperty ("loopEnd", 3));
            for (const auto& rt : pt)
            {
                SongRow r;
                r.kind = (RowKind) juce::jlimit (0, 3, (int) rt.getProperty ("kind", 0));
                if (r.kind == RowKind::track)
                {
                    r.trackUid = indexToUid ((int) rt.getProperty ("track", -1));
                    if (r.trackUid <= 0) continue;
                }
                if (r.kind == RowKind::drums)
                {
                    r.machine = juce::jlimit (0, 1, (int) rt.getProperty ("machine", 0));
                    r.layer = juce::jlimit (0, 999, (int) rt.getProperty ("layer", 0));
                }
                if (r.kind == RowKind::bass) r.layer = juce::jlimit (0, kMaxBassRows - 1, (int) rt.getProperty ("layer", 0));
                bool dup = false;
                for (const auto& o : song.rows) dup = dup || (o.sameAs (r.kind, r.trackUid) && o.machine == r.machine && o.layer == r.layer);
                if (dup) continue;
                r.mute = rt.getProperty ("mute", false);
                r.solo = rt.getProperty ("solo", false);
                for (const auto& tok : juce::StringArray::fromTokens (rt.getProperty ("blocks").toString(), " ", {}))
                {
                    const auto parts = juce::StringArray::fromTokens (tok, ":", {});
                    if (parts.size() != 3) continue;
                    Block b { patternIndex (parts[0].getIntValue()),
                              parts[1].getIntValue(), juce::jlimit (1, kMaxSongBars, parts[2].getIntValue()) };
                    if (r.fits (b.start, b.bars)) r.blocks.push_back (b);
                }
                song.rows.push_back (std::move (r));
            }
            continue;
        }
        if (pt.hasType ("TRACK_WORK"))
        {
            // waits with the others: the processor brings the selected track's forward
            ParkedTrackWork w;
            w.uid = indexToUid ((int) pt.getProperty ("track", -1));
            w.from = juce::jlimit (-1, patternCount() - 1, (int) pt.getProperty ("from", -1));
            if (const auto p = pt.getChildWithName ("PATTERN"); p.isValid()) readPattern (w.pattern, p);
            if (w.uid > 0) trackWorkParked.push_back (std::move (w));
            continue;
        }
        if (pt.hasType ("BASS_WORK"))
        {
            if (const auto w = pt.getChildWithName ("PATTERN"); w.isValid()) readPattern (bassWork, w);
            bassWorkFrom = juce::jlimit (-1, patternCount() - 1, (int) pt.getProperty ("from", -1));
            continue;
        }
        if (pt.hasType ("DRUM_WORK"))
        {
            hadWork = true;
            // the Analog machine's goes to drumWork, the Hybrid one's waits in drumWorkOther (the
            // processor brings the selected machine's forward). A set from before there was one per
            // machine has a single one: it goes to the machine of the pattern it came from.
            const int from = juce::jlimit (-1, patternCount() - 1, (int) pt.getProperty ("from", -1));
            const int machine = pt.hasProperty ("machine") ? juce::jlimit (0, 1, (int) pt.getProperty ("machine"))
                              : from >= 0 ? drumMachineOf (patterns[(size_t) from]) : 0;
            auto& work = machine == 0 ? drumWork : drumWorkOther;
            if (const auto w = pt.getChildWithName ("PATTERN"); w.isValid()) readPattern (work, w);
            if (machine == 0) drumWorkFrom = from; else drumWorkOtherFrom = from;
            drumWorkBound[(size_t) machine] = (bool) pt.getProperty ("bound", false);
            continue;
        }
        if (! pt.hasType ("PATTERN") || pi >= patternCount()) continue;
        readPattern (patterns[(size_t) pi++], pt);
    }

    // A set saved while the Drums page's working pattern was a draft you saved by hand: if it had
    // changed since it was saved, it becomes a new pattern of its own (the saved one, maybe on the
    // Grid, stays as it was). Now the working pattern is the pattern it shows.
    for (int machine = 0; machine < 2; ++machine)
    {
        const auto& work = machine == 0 ? drumWork : drumWorkOther;
        const int from = machine == 0 ? drumWorkFrom.load() : drumWorkOtherFrom;
        if (! hadWork || drumWorkBound[(size_t) machine] || from < 0 || from >= patternCount()) continue;
        if (! sameDrums (work, patterns[(size_t) from]))
        {
            if (machine == 0) drumWorkFrom = -1; else drumWorkOtherFrom = -1;
        }
    }

    // a set saved before the working pattern: start it from the drums of the pattern that was open
    if (! hadWork)
    {
        const int open = patternIndex (current.load());
        const auto parts = partsOf (patterns[(size_t) open]);
        if (std::any_of (parts.begin(), parts.end(), [] (const PatternPart& part) { return part.kind == RowKind::drums; }))
        {
            const bool hybrid = drumMachineOf (patterns[(size_t) open]) == 1;
            auto& work = hybrid ? drumWorkOther : drumWork;
            work = patterns[(size_t) open];
            std::erase_if (work.lanes, [] (const Lane& l) { return l.kind != LaneKind::drum && l.kind != LaneKind::accent; });
            work.drumDraft = false;
            if (hybrid) drumWorkOtherFrom = open; else drumWorkFrom = open;
        }
    }
}
}
