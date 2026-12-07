#include "Sequencer.h"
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

Sequencer::Sequencer()
{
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

void Sequencer::stop() noexcept
{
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

int Sequencer::process (int numSamples, double sr, double bpm, bool hostPlaying, double hostPpq,
                        Event* out, int maxEvents)
{
    int count = 0;
    if (hostPlaying && ! wasHostPlaying) ++salt;
    wasHostPlaying = hostPlaying;

    double start = 0.0;
    if (hostPlaying)
    {
        start = hostPpq;
        hostDriven.store (true, std::memory_order_relaxed);
    }
    else if (internalPlay.load (std::memory_order_relaxed))
    {
        if (restartRequested.exchange (false)) { internalPpq = 0.0; ++salt; }
        start = internalPpq;
        hostDriven.store (false, std::memory_order_relaxed);
    }
    else
    {
        running.store (false, std::memory_order_relaxed);
        shownStep.store (-1, std::memory_order_relaxed);
        return 0;
    }
    running.store (true, std::memory_order_relaxed);

    if (! (bpm > 0.0)) bpm = 120.0;
    if (! (sr > 0.0)) sr = 44100.0;
    const double beatsPerSample = bpm / 60.0 / sr;
    const double end = start + numSamples * beatsPerSample;
    if (! hostPlaying) internalPpq = end;

    const auto& pat = pattern();
    const double sb = stepBeats (pat.stepSize);
    const int patLen = juce::jlimit (1, kMaxSteps, pat.length);
    const double swingOff = (2.0 * juce::jlimit (25, 75, swing.load()) / 100.0 - 1.0) * sb;
    const double flamBeats = juce::jlimit (0, 24, flam.load()) * 0.002 * bpm / 60.0;
    const int chance = juce::jlimit (0, 100, probability.load());

    shownStep.store (juce::jmax (0, (int) std::floor (start / sb)), std::memory_order_relaxed);

    bool anySolo = false;
    const Lane* accentLane = nullptr;
    for (const auto& l : pat.lanes)
    {
        if (l.isSound()) anySolo = anySolo || l.solo;
        else if (accentLane == nullptr && ! l.mute) accentLane = &l;
    }

    const int64_t firstN = juce::jmax ((int64_t) 0, (int64_t) std::floor (start / sb) - 1);
    const int64_t lastN = (int64_t) std::floor (end / sb) + 1;

    for (int64_t n = firstN; n <= lastN; ++n)
    {
        bool accent = false;
        if (accentLane != nullptr)
        {
            const int len = juce::jlimit (1, kMaxSteps, accentLane->lengthIn (patLen));
            accent = accentLane->steps[(size_t) (n % len)].on;
        }
        const double base = (double) n * sb + ((n & 1) != 0 ? swingOff : 0.0);

        for (int li = 0; li < (int) pat.lanes.size(); ++li)
        {
            const auto& lane = pat.lanes[(size_t) li];
            if (! lane.isSound() || lane.mute || (anySolo && ! lane.solo)) continue;
            const int len = juce::jlimit (1, kMaxSteps, lane.lengthIn (patLen));
            const auto& st = lane.steps[(size_t) (n % len)];
            if (! st.on) continue;
            if (st.prob && (int) (hashStep (li, n, salt) % 100u) >= chance) continue;

            const int reps = juce::jmax (1, (int) st.repeat);
            const double sub = sb / reps;
            auto hit = [&] (double t, float level)
            {
                if (t < start || t >= end || count >= maxEvents) return;
                Event& e = out[count++];
                e = Event{};
                e.offset = juce::jlimit (0, numSamples - 1, (int) ((t - start) / beatsPerSample));
                e.lane = li;
                e.kind = lane.kind;
                e.index = lane.index;
                e.trackUid = lane.trackUid;
                e.accent = accent;
                e.level = level;
                e.lengthSamples = juce::jmax (1, (int) (0.9 * sub / beatsPerSample));
            };
            for (int r = 0; r < reps; ++r) hit (base + r * sub, 1.0f);
            if (st.flam && flamBeats > 0.0) hit (base - flamBeats, 0.5f);
        }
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
    t.setProperty ("current", current.load(), nullptr);
    t.setProperty ("swing", swing.load(), nullptr);
    t.setProperty ("prob", probability.load(), nullptr);
    t.setProperty ("flam", flam.load(), nullptr);
    for (const auto& p : patterns)
    {
        juce::ValueTree pt ("PATTERN");
        pt.setProperty ("length", p.length, nullptr);
        pt.setProperty ("stepSize", p.stepSize, nullptr);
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
            pt.appendChild (lt, nullptr);
        }
        t.appendChild (pt, nullptr);
    }
    return t;
}

void Sequencer::fromTree (const juce::ValueTree& t, const std::function<int (int)>& indexToUid)
{
    stop();
    for (auto& p : patterns) { p = Pattern{}; p.lanes = defaultLanes(); }
    current = 0;
    swing = 50;
    probability = 50;
    flam = 8;
    if (! t.hasType ("SEQUENCER")) return;

    current = juce::jlimit (0, kNumPatterns - 1, (int) t.getProperty ("current", 0));
    swing = juce::jlimit (25, 75, (int) t.getProperty ("swing", 50));
    probability = juce::jlimit (0, 100, (int) t.getProperty ("prob", 50));
    flam = juce::jlimit (0, 24, (int) t.getProperty ("flam", 8));

    int pi = 0;
    for (const auto& pt : t)
    {
        if (! pt.hasType ("PATTERN") || pi >= kNumPatterns) continue;
        auto& p = patterns[(size_t) pi++];
        p.length = juce::jlimit (1, kMaxSteps, (int) pt.getProperty ("length", 16));
        p.stepSize = juce::jlimit (0, numStepSizes - 1, (int) pt.getProperty ("stepSize", (int) sixteenth));
        p.lanes.clear();
        for (const auto& lt : pt)
        {
            if (p.lanes.size() >= (size_t) kMaxLanes) break;
            Lane l;
            l.kind = (LaneKind) juce::jlimit (0, 3, (int) lt.getProperty ("kind", 1));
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
            p.lanes.push_back (l);
        }
    }
}
}
