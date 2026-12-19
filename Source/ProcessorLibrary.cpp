// SliceLabProcessor, part 3: tracks, pulling parts from other sets, programs and the sample library,
// and saving tracks and the library to files. (See PluginProcessor.cpp and ProcessorPatterns.cpp.)
#include "PluginProcessor.h"
#include "StemExport.h"
#include "SampleOps.h"
#include "ProcessorDetail.h"
#include <cstring>
#include <cmath>
#include <unordered_set>

using namespace slicelab;
using namespace slicelab::processor_detail;

void SliceLabProcessor::setRootNote (int note)
{
    const HistoryEdit history (*this);
    rootNote.store (juce::jlimit (0, 127, note));
    ++dataVersion;
}

int SliceLabProcessor::nextFreeChannel() const
{
    for (int ch = kFirstTrackChannel; ch <= 16; ++ch)
    {
        bool used = ch == drumChannel.load() || ch == bassChannel.load();
        for (const auto& t : tracks) used |= t->midiChannel == ch;
        if (! used) return ch;
    }
    return 0;   // none left: no channel rather than one that's taken
}

juce::String SliceLabProcessor::trackChannelText (int track) const
{
    if (track < 0 || track >= (int) tracks.size()) return {};
    const int ch = tracks[(size_t) track]->midiChannel;
    return ch > 0 ? "MIDI ch " + juce::String (ch) : juce::String ("no MIDI channel");
}

juce::StringArray SliceLabProcessor::midiChannelConflicts() const
{
    juce::StringArray out;
    const int drumCh = drumChannel.load(), bassCh = bassChannel.load();
    if (drumCh > 0 && drumCh == bassCh)
        out.add ("Drums and Bass share MIDI ch " + juce::String (drumCh) + ": its notes play the bass");
    std::vector<bool> reported (tracks.size(), false);
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        const int ch = tracks[i]->midiChannel;
        const auto name = "Track " + juce::String ((int) i + 1);
        if (ch <= 0) { out.add (name + " has no MIDI channel of its own (it plays from its pads and patterns)"); continue; }
        if (! reported[i])
        {
            juce::StringArray sharing { juce::String ((int) i + 1) };
            for (size_t j = i + 1; j < tracks.size(); ++j)
                if (tracks[j]->midiChannel == ch) { sharing.add (juce::String ((int) j + 1)); reported[j] = true; }
            if (sharing.size() > 1)
                out.add ("Tracks " + sharing.joinIntoString (", ") + " share MIDI ch " + juce::String (ch) + ": its notes play them all");
        }
        if (ch == drumCh) out.add (name + " is on the Drums' MIDI ch " + juce::String (ch) + ": notes there play the track, not the drums");
        if (ch == bassCh)  out.add (name + " is on the Bass's MIDI ch " + juce::String (ch) + ": notes there play the track, not the bass");
    }
    return out;
}

juce::String SliceLabProcessor::trackChannelClash (int track) const
{
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) return {};
    const int ch = tracks[(size_t) track]->midiChannel;
    if (ch <= 0) return {};
    juce::StringArray notes, sharing;
    for (int j = 0; j < (int) tracks.size(); ++j)
        if (j != track && tracks[(size_t) j]->midiChannel == ch) sharing.add (juce::String (j + 1));
    if (! sharing.isEmpty())
        notes.add ("shared with track" + juce::String (sharing.size() > 1 ? "s " : " ") + sharing.joinIntoString (", ")
                   + ": its notes play them all");
    if (ch == drumChannel.load()) notes.add ("the Drums' channel too: notes there play the track, not the drums");
    if (ch == bassChannel.load())  notes.add ("the Bass's channel too: notes there play the track, not the bass");
    return notes.joinIntoString ("; ");
}

void SliceLabProcessor::addTrack (std::unique_ptr<Track> t)
{
    t->uid = nextTrackUid++;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        tracks.push_back (std::move (t));
    }
    currentTrack = (int) tracks.size() - 1;
    selectedTrackPad = 0;
    ++dataVersion;
}

int SliceLabProcessor::sliceToNewTrack (juce::String& error)
{
    const HistoryEdit history (*this);
    if ((int) tracks.size() >= kMaxTracks) { error = "You can have up to 16 tracks, one per MIDI channel"; return -1; }
    auto t = trackOfProgramOnScreen (error);
    if (t == nullptr) return -1;
    t->midiChannel = nextFreeChannel();
    addTrack (std::move (t));
    return currentTrack;
}

std::unique_ptr<Track> SliceLabProcessor::trackOfProgramOnScreen (juce::String& error) const
{
    if (! data.hasAudio()) { error = "Load and chop a sample first"; return nullptr; }
    if (data.slices.empty()) { error = "Chop the sample first"; return nullptr; }

    auto t = std::make_unique<Track>();
    t->sample = data;                                   // the track keeps its own copy of the audio
    if (isTuneActive())
    {
        // the track gets what you hear: the tempo / pitch is baked into its audio
        t->sample.historyAudio = juce::var{};
        t->sample.audio = (! isRenderPending() && rendered != nullptr) ? *rendered
                                                                       : renderTune (data.audio, data.sampleRate, tune);
        const double ratio = (double) t->sample.audio.getNumSamples() / juce::jmax (1, data.numSamples());
        for (auto& sl : t->sample.slices)
        {
            sl.start = (int) std::lround (sl.start * ratio);
            sl.end = (int) std::lround (sl.end * ratio);
        }
        sanitiseSlices (t->sample.slices, t->sample.numSamples());
    }
    t->name = juce::File::createFileWithoutCheckingPath ("/" + data.name).getFileNameWithoutExtension();
    if (t->name.isEmpty()) t->name = "Track";
    t->padsCut = (Track::PadsCut) juce::jlimit (0, 2, chopSettings.padsCut);   // plays as it did on the Edit page
    t->assignChopsInOrder();
    return t;
}

void SliceLabProcessor::deleteTrack (int index)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) tracks.size()) return;
    std::unique_ptr<Track> removed;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        removed = std::move (tracks[(size_t) index]);
        if (sequencer.toolbarTarget() == removed->uid) sequencer.stopFromToolbar (removed->uid);
        if (const auto source = sequencer.getRecordingSource(); source && source->trackUid == removed->uid)
            sequencer.stopTake();
        tracks.erase (tracks.begin() + index);
        killAllVoices = true;   // track indices have shifted
    }
    currentTrack = juce::jlimit (0, juce::jmax (0, (int) tracks.size() - 1), currentTrack.load());
    selectedTrackPad = 0;   // the track now shown starts on its first pad
    ++dataVersion;
    editSequencer ([] (seq::Sequencer&) {});   // drops the track's row from the song
    // `removed` (and its audio) is freed here, outside the lock
}

void SliceLabProcessor::renameTrack (int index, const juce::String& name)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) tracks.size() || name.trim().isEmpty()) return;
    tracks[(size_t) index]->name = name.trim();   // the audio thread never reads names
    ++dataVersion;
}

void SliceLabProcessor::setTrackChannel (int index, int channel)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) index]->midiChannel = channel <= 0 ? 0 : juce::jlimit (kFirstTrackChannel, 16, channel);   // 0: none
    ++dataVersion;
}

void SliceLabProcessor::setTrackPadsCut (int index, Track::PadsCut cut)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) index]->padsCut = cut;
    ++dataVersion;
}

void SliceLabProcessor::setEditorPadsCut (Track::PadsCut cut)
{
    const HistoryEdit history (*this);
    const juce::SpinLock::ScopedLockType lock (dataLock);
    chopSettings.padsCut = (int) cut;
    ++dataVersion;
}

void SliceLabProcessor::assignChopToPad (int track, int pad, int chop)
{
    const HistoryEdit history (*this);
    if (track < 0 || track >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) track]->assignChop (pad, chop);
    ++dataVersion;
}

void SliceLabProcessor::resetTrackPads (int track)
{
    const HistoryEdit history (*this);
    if (track < 0 || track >= (int) tracks.size()) return;
    const juce::SpinLock::ScopedLockType lock (dataLock);
    tracks[(size_t) track]->assignChopsInOrder();
    ++dataVersion;
}

void SliceLabProcessor::setTrackPadParams (int track, int pad, const std::function<void (Slice&)>& fn)
{
    const HistoryEdit history (*this);
    if (track < 0 || track >= (int) tracks.size() || pad < 0 || pad >= Track::numPads) return;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        fn (tracks[(size_t) track]->pads[(size_t) pad]);
    }
    ++dataVersion;
}

bool SliceLabProcessor::decodeAudio (const juce::MemoryBlock& block, SampleData& d)
{
    if (block.getSize() == 0) return false;
    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (
        std::make_unique<juce::MemoryInputStream> (block, false)));
    if (reader == nullptr) return false;
    const int len = (int) reader->lengthInSamples;
    const int nCh = (int) juce::jmin (2u, reader->numChannels);
    d.audio.setSize (nCh, len);
    reader->read (&d.audio, 0, len, 0, true, nCh > 1);
    d.sampleRate = reader->sampleRate;
    return true;
}

juce::ValueTree SliceLabProcessor::trackToTree (const Track& t, bool history) const
{
    juce::ValueTree tree ("TRACK");
    tree.setProperty ("name", t.name, nullptr);
    tree.setProperty ("channel", t.midiChannel, nullptr);
    tree.setProperty ("padsCut", (int) t.padsCut, nullptr);
    tree.setProperty ("sampleName", t.sample.name, nullptr);
    if (t.sample.sourceCredit.isNotEmpty()) tree.setProperty ("sourceCredit", t.sample.sourceCredit, nullptr);
    tree.setProperty ("sampleRate", t.sample.sampleRate, nullptr);

    if (history)
    {
        tree.setProperty ("audio", audioForHistory (t.sample), nullptr);
        tree.setProperty ("uid", t.uid, nullptr);
    }
    else
    {
        juce::MemoryBlock audioBlock;
        if (encodeAudio (t.sample, audioBlock)) tree.setProperty ("audio", juce::var (audioBlock), nullptr);
    }

    juce::ValueTree chops ("CHOPS");
    for (const auto& c : t.sample.slices) chops.appendChild (sliceToTree (c), nullptr);
    tree.appendChild (chops, nullptr);

    juce::ValueTree pads ("PADS");
    for (int i = 0; i < (int) t.pads.size(); ++i)
    {
        if (t.padChop[(size_t) i] < 0) continue;
        auto pt = sliceToTree (t.pads[(size_t) i]);
        pt.setProperty ("pad", i, nullptr);
        pt.setProperty ("chop", t.padChop[(size_t) i], nullptr);
        pads.appendChild (pt, nullptr);
    }
    tree.appendChild (pads, nullptr);
    return tree;
}

std::unique_ptr<Track> SliceLabProcessor::trackFromTree (const juce::ValueTree& tree)
{
    if (! tree.hasType ("TRACK")) return nullptr;
    auto t = std::make_unique<Track>();
    t->name = tree.getProperty ("name", "Track").toString();
    t->midiChannel = juce::jlimit (0, 16, (int) tree.getProperty ("channel", 1));   // 0: no channel of its own
    // older sets have no setting: they get the default, Any pad
    t->padsCut = (Track::PadsCut) juce::jlimit (0, 2, (int) tree.getProperty ("padsCut", (int) Track::PadsCut::anyPad));
    t->sample.name = tree.getProperty ("sampleName").toString();
    t->sample.sourceCredit = tree.getProperty ("sourceCredit").toString();
    t->sample.sampleRate = tree.getProperty ("sampleRate", 44100.0);

    readTreeAudio (tree.getProperty ("audio"), t->sample);
    if (! t->sample.hasAudio()) return nullptr;

    for (const auto& c : tree.getChildWithName ("CHOPS"))
        t->sample.slices.push_back (sliceFromTree (c));
    sanitiseSlices (t->sample.slices, t->sample.numSamples());

    t->pads.assign ((size_t) Track::numPads, Slice{});
    t->padChop.assign ((size_t) Track::numPads, -1);
    for (const auto& pt : tree.getChildWithName ("PADS"))
    {
        const int pad = pt.getProperty ("pad", -1);
        const int chop = pt.getProperty ("chop", -1);
        if (pad < 0 || pad >= Track::numPads || chop < 0 || chop >= (int) t->sample.slices.size()) continue;
        auto s = sliceFromTree (pt);
        s.start = juce::jlimit (0, t->sample.numSamples(), s.start);
        s.end = juce::jlimit (s.start, t->sample.numSamples(), s.end);
        t->pads[(size_t) pad] = s;
        t->padChop[(size_t) pad] = chop;
    }
    return t;
}

bool SliceLabProcessor::saveTrackToFile (int index, const juce::File& file, juce::String& error)
{
    if (index < 0 || index >= (int) tracks.size()) { error = "No track to save"; return false; }
    juce::ValueTree root ("SLICELAB_TRACK");
    root.setProperty ("version", 1, nullptr);
    root.appendChild (trackToTree (*tracks[(size_t) index]), nullptr);

    juce::TemporaryFile temp (file);
    {
        juce::FileOutputStream out (temp.getFile());
        if (out.failedToOpen()) { error = "Couldn't write " + file.getFileName(); return false; }
        root.writeToStream (out);
    }
    if (! temp.overwriteTargetFileWithTemporary()) { error = "Couldn't write " + file.getFileName(); return false; }
    return true;
}

int SliceLabProcessor::loadTrackFromFile (const juce::File& file, juce::String& error)
{
    const HistoryEdit history (*this);
    if ((int) tracks.size() >= kMaxTracks) { error = "You can have up to 16 tracks, one per MIDI channel"; return -1; }
    juce::FileInputStream in (file);
    if (in.failedToOpen()) { error = "Couldn't open " + file.getFileName(); return -1; }
    const auto root = juce::ValueTree::readFromStream (in);
    auto t = root.hasType ("SLICELAB_TRACK") ? trackFromTree (root.getChild (0)) : nullptr;
    if (t == nullptr) { error = file.getFileName() + " isn't a SliceLab track"; return -1; }
    t->midiChannel = nextFreeChannel();
    addTrack (std::move (t));
    return currentTrack;
}

//==============================================================================
// Pull from project
//==============================================================================
namespace
{
    // pullSource's numbers for the pages' working patterns (slots are 0..15)
    constexpr int kPullDrumWork = 100, kPullDrumWorkOther = 101, kPullBassWork = 102, kPullTrackWork = 103,
                  kPullTrackParked = 200;

    /** Same audio, chops and pads: a pulled track that sounds like one already here. */
    bool sameSound (const Track& a, const Track& b)
    {
        const auto& x = a.sample;
        const auto& y = b.sample;
        if (x.numSamples() != y.numSamples() || x.audio.getNumChannels() != y.audio.getNumChannels()
            || ! juce::exactlyEqual (x.sampleRate, y.sampleRate) || x.slices.size() != y.slices.size() || a.padChop != b.padChop)
            return false;
        for (int ch = 0; ch < x.audio.getNumChannels(); ++ch)
            if (std::memcmp (x.audio.getReadPointer (ch), y.audio.getReadPointer (ch), sizeof (float) * (size_t) x.numSamples()) != 0)
                return false;
        for (size_t i = 0; i < x.slices.size(); ++i)
            if (x.slices[i].start != y.slices[i].start || x.slices[i].end != y.slices[i].end) return false;
        for (size_t i = 0; i < a.pads.size() && i < b.pads.size(); ++i)
            if (a.padChop[i] >= 0 && ! sliceToTree (a.pads[i]).isEquivalentTo (sliceToTree (b.pads[i]))) return false;
        return true;
    }
}

const seq::Pattern* SliceLabProcessor::pullSource (int pattern, juce::String* name, int* machine) const
{
    const auto& sq = sequencer;
    const seq::Pattern* p = nullptr;
    juce::String n;
    int m = -1;
    if (pattern >= 0 && pattern < sq.patternCount()) { p = &sq.patterns[(size_t) pattern]; n = "Pattern " + juce::String (pattern + 1); }
    else if (pattern == kPullDrumWork)      { p = &sq.drumWork;      n = "Drums page"; m = sq.drumWorkMachine.load(); }
    else if (pattern == kPullDrumWorkOther) { p = &sq.drumWorkOther; n = "Drums page"; m = 1 - sq.drumWorkMachine.load(); }
    else if (pattern == kPullBassWork)      { p = &sq.bassWork;      n = "Bass page"; }
    else if (pattern == kPullTrackWork)     { p = &sq.trackWork;     n = "Tracks page"; }
    else if (const int i = pattern - kPullTrackParked; i >= 0 && i < (int) sq.trackWorkParked.size())
    {
        p = &sq.trackWorkParked[(size_t) i].pattern;
        n = "Tracks page";
    }
    if (p == nullptr) return nullptr;
    if (name != nullptr) *name = n;
    if (machine != nullptr) *machine = m >= 0 ? m : seq::drumMachineOf (*p);
    return p;
}

std::vector<SliceLabProcessor::PullablePart> SliceLabProcessor::pullableParts() const
{
    std::vector<int> sources;
    for (int i = 0; i < sequencer.patternCount(); ++i) sources.push_back (i);
    for (int w : { kPullDrumWork, kPullDrumWorkOther, kPullBassWork, kPullTrackWork }) sources.push_back (w);
    for (int i = 0; i < (int) sequencer.trackWorkParked.size(); ++i) sources.push_back (kPullTrackParked + i);

    const auto programName = currentProgram >= 0 && currentProgram < (int) library.size()
                                 ? library[(size_t) currentProgram]->name : juce::String();
    std::vector<PullablePart> parts;
    for (const int source : sources)
    {
        juce::String from;
        int machine = 0;
        const auto* p = pullSource (source, &from, &machine);
        if (p == nullptr) continue;
        for (const auto& part : seq::partsOf (*p))
        {
            PullablePart pp;
            pp.pattern = source;
            pp.kind = part.kind;
            pp.from = from;
            pp.hits = part.hits;
            const double beats = part.steps * seq::stepBeats (p->stepSize);
            pp.bars = juce::jmax (1, (int) std::ceil (beats / seq::kBeatsPerBar - 1.0e-9));
            switch (part.kind)
            {
                case seq::RowKind::drums:
                    pp.machine = machine;
                    pp.instrument = machine == 1 ? "Drums (Hybrid)" : "Drums (Analog)";
                    break;
                case seq::RowKind::bass:
                    pp.instrument = "Bass";
                    break;
                case seq::RowKind::chops:
                    if (! data.hasAudio() || data.slices.empty()) continue;   // nothing to play them with
                    pp.instrument = "Chops: " + (programName.isNotEmpty() ? programName : juce::String ("Program"));
                    break;
                case seq::RowKind::track:
                {
                    const int t = trackIndexForUid (part.trackUid);
                    if (t < 0) continue;
                    pp.trackUid = part.trackUid;
                    const auto& name = tracks[(size_t) t]->name;
                    pp.instrument = "Track: " + (name.isNotEmpty() ? name : "Track " + juce::String (t + 1));
                    break;
                }
            }
            parts.push_back (pp);
        }
    }
    return parts;
}

int SliceLabProcessor::pullPart (const SliceLabProcessor& source, const PullablePart& part, juce::String& error)
{
    int machine = 0;
    const auto* from = source.pullSource (part.pattern, nullptr, &machine);
    if (from == nullptr) { error = "That pattern isn't there any more"; return -1; }

    // just this instrument's lanes
    seq::Pattern p = *from;
    const seq::Instrument wanted { part.kind, part.kind == seq::RowKind::track ? part.trackUid : 0 };
    std::erase_if (p.lanes, [wanted] (const seq::Lane& l) { return seq::instrumentOf (l.kind, l.trackUid) != wanted; });
    p.drumDraft = false;
    if (part.kind == seq::RowKind::drums)
    {
        p.drumMachine = machine;   // on the same machine as there; it plays this set's knobs
    }
    else
    {
        p.cutoff.fill (-1);
        p.drumMachine = 0;
    }
    if (part.kind == seq::RowKind::bass)
    {
        if (! p.bassSound) p.bassSound = BassSynth::captureSound (source.apvts, source.bassPresetName);   // the sound it played there
    }
    else p.bassSound.reset();
    if (seq::partsOf (p).empty()) { error = "That part has no steps"; return -1; }

    const int slot = sequencer.emptyPatternSlot();
    if (slot < 0) { error = "This set has the most patterns it can hold (" + juce::String (seq::kMaxPatterns) + "). Delete one first."; return -1; }

    // a track or chops part brings the sound it plays
    std::unique_ptr<Track> sound;
    if (part.kind == seq::RowKind::track)
    {
        const int t = source.trackIndexForUid (part.trackUid);
        if (t < 0) { error = "That track isn't there any more"; return -1; }
        sound = std::make_unique<Track> (*source.tracks[(size_t) t]);
        sound->sample.historyAudio = juce::var{};
    }
    else if (part.kind == seq::RowKind::chops)
    {
        sound = source.trackOfProgramOnScreen (error);
        if (sound == nullptr) return -1;
    }

    const HistoryEdit history (*this);
    int uid = 0;
    if (sound != nullptr)
    {
        for (const auto& t : tracks)
            if (sameSound (*t, *sound)) { uid = t->uid; break; }
        if (uid == 0)
        {
            if ((int) tracks.size() >= kMaxTracks) { error = "You can have up to 16 tracks, one per MIDI channel"; return -1; }
            sound->midiChannel = nextFreeChannel();
            const int shown = currentTrack.load(), pad = selectedTrackPad;
            addTrack (std::move (sound));
            uid = tracks.back()->uid;
            if (tracks.size() > 1) { currentTrack = shown; selectedTrackPad = pad; }   // the Tracks page stays as it was
        }
        for (auto& l : p.lanes)   // chops become the new track's pads: chop n is pad n
        {
            l.kind = seq::LaneKind::trackPad;
            l.trackUid = uid;
        }
    }

    const auto rowKind = uid != 0 ? seq::RowKind::track : part.kind;
    editSequencer ([&p, slot] (seq::Sequencer& s) { s.claim (slot) = std::move (p); }, false);
    // the row is there now: the block goes after the last one on it
    editSequencer ([slot, rowKind, uid] (seq::Sequencer& s)
    {
        const auto& pat = s.patterns[(size_t) slot];
        for (auto& row : s.song.rows)
        {
            const bool mine = rowKind == seq::RowKind::drums ? row.kind == seq::RowKind::drums && row.layer == 0 && row.machine == seq::drumMachineOf (pat)
                                                             : row.sameAs (rowKind, uid) && row.layer == 0;
            if (! mine) continue;
            int start = 0;
            for (const auto& b : row.blocks) start = juce::jmax (start, b.end());
            const int bars = seq::patternBars (pat);
            if (start + bars <= seq::kMaxSongBars) row.blocks.push_back ({ slot, start, bars });
            break;
        }
    }, false);
    return slot;
}

int SliceLabProcessor::trackOfSampleOnScreen (juce::String& error)
{
    auto sound = trackOfProgramOnScreen (error);
    if (sound == nullptr) return -1;
    for (int t = 0; t < (int) tracks.size(); ++t)
        if (sameSound (*tracks[(size_t) t], *sound)) return t;
    const HistoryEdit history (*this);
    if ((int) tracks.size() >= kMaxTracks) { error = "You can have up to 16 tracks, one per MIDI channel"; return -1; }
    sound->midiChannel = nextFreeChannel();
    addTrack (std::move (sound));
    return currentTrack;
}

void SliceLabProcessor::chopsToTrack()
{
    bool any = false;
    for (const auto& p : sequencer.patterns)
        for (const auto& l : p.lanes) any = any || l.kind == seq::LaneKind::chop;
    if (! any || (int) tracks.size() >= kMaxTracks) return;
    juce::String error;
    auto sound = trackOfProgramOnScreen (error);
    if (sound == nullptr) return;
    sound->midiChannel = nextFreeChannel();
    const int shown = currentTrack.load(), pad = selectedTrackPad;
    addTrack (std::move (sound));
    const int uid = tracks.back()->uid;
    if (tracks.size() > 1) { currentTrack = shown; selectedTrackPad = pad; }   // the Tracks page stays as it was
    editSequencer ([uid] (seq::Sequencer& s)
    {
        for (auto& p : s.patterns)
            for (auto& l : p.lanes)
                if (l.kind == seq::LaneKind::chop) { l.kind = seq::LaneKind::trackPad; l.trackUid = uid; }   // chop n is pad n
        for (auto& row : s.song.rows)
            if (row.kind == seq::RowKind::chops) { row.kind = seq::RowKind::track; row.trackUid = uid; }   // same place, same blocks
    }, false);
    syncTrackWork();
}

//==============================================================================
// Sample library
//==============================================================================
SliceLabProcessor::ProgramInfo SliceLabProcessor::getProgramInfo (int index) const
{
    ProgramInfo info;
    if (index < 0 || index >= (int) library.size()) return info;
    const auto& slot = *library[(size_t) index];
    const bool live = index == currentProgram;
    const auto& d = live ? data : slot.data;
    const auto& t = live ? tune : slot.tune;
    info.name = slot.name;
    info.key = t.originalKey;
    info.bpm = t.originalBpm;
    info.hasAudio = d.hasAudio();
    info.chops = d.hasAudio() ? (int) d.slices.size() : 0;
    info.seconds = d.hasAudio() ? d.numSamples() / d.sampleRate : 0.0;
    return info;
}

void SliceLabProcessor::timerCallback()
{
    // 2.2b: how long since a callback last published, in ticks (a display hint: see TransportSnapshot)
    refreshAudioSeen();
    if (audioSeen.callback() != audioSeenAtTick) { audioSeenAtTick = audioSeen.callback(); audioTicksUnchanged = 0; }
    else if (audioTicksUnchanged < std::numeric_limits<uint32_t>::max()) ++audioTicksUnchanged;
    std::unique_lock<std::recursive_mutex> stateLock (recordingQueues, std::try_to_lock);
    if (! stateLock.owns_lock()) return;
    addLearnedRootToHistory();
    applyPendingProgramChange();
    syncDrumWorkMachine();
    syncTrackWork();
    serviceRecording();   // the queues of recorded input, editor or not (see serviceRecording)
    if (stemRecording != nullptr && stemRecording->getState() == StemCapture::finished)
    {
        stemRecordingResult = std::make_unique<stems::Result> (stemRecording->finish());
        stemRecording.reset();
        ++stemRecordingResults;
    }
}

void SliceLabProcessor::applyPendingProgramChange()
{
    const int p = pendingProgramChange.exchange (-1, std::memory_order_relaxed);
    if (p >= 0 && p < (int) library.size()) selectProgram (p);
}

void SliceLabProcessor::selectProgram (int index)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    if (index < 0 || index >= (int) library.size() || index == currentProgram) return;
    switchProgram (index);
}

void SliceLabProcessor::switchProgram (int index)
{
    auto& out = *library[(size_t) currentProgram];
    auto& in = *library[(size_t) index];
    const bool wasRendering = isRenderPending();
    const int gen = ++renderGen;   // a render still running for the old program is dropped

    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        // notes from the program we leave keep playing from its stored copy; notes from the one
        // we come back to play from the live fields again
        for (auto& v : voices)
        {
            if (! v.active || v.source != kEditorSource) continue;
            if (v.program < 0) v.program = currentProgram;
            else if (v.program == index) v.program = -1;
        }
        out.data = std::move (data);
        data = std::move (in.data);
        in.data = SampleData{};
        out.rendered = std::move (rendered);
        rendered = std::move (in.rendered);
        out.renderedRatio = renderedRatio;
        renderedRatio = rendered != nullptr ? in.renderedRatio : 1.0;
        renderDone = gen;
        currentProgram = index;
    }

    out.tune = tune;
    tune = in.tune;
    out.chop = chopSettings;
    chopSettings = in.chop;
    out.selectedSlice = selectedSlice;
    selectedSlice = juce::jlimit (0, juce::jmax (0, (int) data.slices.size() - 1), in.selectedSlice);
    out.renderStale = wasRendering;
    out.encoded.reset();             // it may have been edited since it was last saved

    if (in.renderStale || (isTuneActive() && rendered == nullptr))
    {
        in.renderStale = false;
        requestRender (false);
    }
    ++programSwitches;
    ++audioRevision;
    ++dataVersion;
}

int SliceLabProcessor::addEmptyProgram()
{
    const HistoryEdit history (*this);
    if ((int) library.size() >= kMaxLibraryPrograms) return -1;
    auto slot = std::make_unique<ProgramSlot>();
    slot->name = "Program " + juce::String (library.size() + 1);
    slot->chop = chopSettings;   // new programs start with the chop settings you're using
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        library.push_back (std::move (slot));
    }
    switchProgram ((int) library.size() - 1);
    return currentProgram;
}

int SliceLabProcessor::addProgramsFromFiles (const juce::Array<juce::File>& files, juce::StringArray& errors)
{
    const HistoryEdit history (*this);
    int loaded = 0, firstAdded = -1;
    for (const auto& f : files)
    {
        const bool useCurrent = ! data.hasAudio() && loaded == 0;
        const int before = currentProgram;
        if (! useCurrent && addEmptyProgram() < 0)
        {
            errors.add ("The library is full (" + juce::String (kMaxLibraryPrograms) + " programs)");
            break;
        }
        juce::String error;
        if (loadFile (f, error))
        {
            if (firstAdded < 0) firstAdded = currentProgram;
            ++loaded;
        }
        else
        {
            errors.add (error.isNotEmpty() ? error : "Couldn't load " + f.getFileName());
            if (! useCurrent)
            {
                deleteProgram (currentProgram);
                if (before < (int) library.size()) selectProgram (before);
            }
        }
    }
    if (firstAdded >= 0) selectProgram (firstAdded);
    return loaded;
}

int SliceLabProcessor::duplicateProgram (int index)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) library.size() || (int) library.size() >= kMaxLibraryPrograms) return -1;
    const auto& src = *library[(size_t) index];
    const bool live = index == currentProgram;
    auto copy = std::make_unique<ProgramSlot>();
    copy->name = src.name + " copy";
    copy->data = live ? data : src.data;
    copy->tune = live ? tune : src.tune;
    copy->chop = live ? chopSettings : src.chop;
    copy->selectedSlice = live ? selectedSlice : src.selectedSlice;
    const bool pending = live ? isRenderPending() : src.renderStale;
    const auto* r = live ? rendered.get() : src.rendered.get();
    if (r != nullptr && ! pending)
    {
        copy->rendered = std::make_unique<juce::AudioBuffer<float>> (*r);
        copy->renderedRatio = live ? renderedRatio : src.renderedRatio;
    }
    else
    {
        copy->renderStale = pending;
    }

    const int at = index + 1;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        for (auto& v : voices)
            if (v.active && v.program >= at) ++v.program;
        library.insert (library.begin() + at, std::move (copy));
        if (currentProgram >= at) ++currentProgram;
    }
    switchProgram (at);
    return at;
}

void SliceLabProcessor::clearCurrentProgram()
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    library[(size_t) currentProgram]->name = "Program " + juce::String (currentProgram + 1);
    tune = {};
    selectedSlice = 0;
    ++programSwitches;
    publish (SampleData{}, true);
    requestRender (true);
}

void SliceLabProcessor::deleteProgram (int index)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) library.size()) return;
    if (library.size() == 1) { clearCurrentProgram(); return; }
    if (index == currentProgram) switchProgram (index > 0 ? index - 1 : index + 1);

    std::unique_ptr<ProgramSlot> dead;
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        for (auto& v : voices)
        {
            if (! v.active || v.source != kEditorSource) continue;
            if (v.program == index) v.active = false;
            else if (v.program > index) --v.program;
        }
        dead = std::move (library[(size_t) index]);
        library.erase (library.begin() + index);
        if (currentProgram > index) --currentProgram;
    }
    ++dataVersion;
    // `dead` is freed here, outside the lock
}

void SliceLabProcessor::renameProgram (int index, const juce::String& name)
{
    const HistoryEdit history (*this);
    if (index < 0 || index >= (int) library.size()) return;
    const auto n = name.trim();
    if (n.isNotEmpty()) library[(size_t) index]->name = n.substring (0, 64);
    ++dataVersion;
}

juce::ValueTree SliceLabProcessor::tuneToTree (const Tune& t)
{
    juce::ValueTree tree ("TUNE");
    tree.setProperty ("originalBpm", t.originalBpm, nullptr);
    tree.setProperty ("originalKey", t.originalKey, nullptr);
    tree.setProperty ("targetBpm", t.targetBpm, nullptr);
    tree.setProperty ("semitones", t.semitones, nullptr);
    tree.setProperty ("preserveKey", t.preserveKey, nullptr);
    return tree;
}

SliceLabProcessor::Tune SliceLabProcessor::tuneFromTree (const juce::ValueTree& tt)
{
    Tune t;
    if (! tt.isValid()) return t;
    t.originalBpm = tt.getProperty ("originalBpm", 0.0);
    t.originalKey = juce::jlimit (-1, 23, (int) tt.getProperty ("originalKey", -1));
    t.targetBpm = tt.getProperty ("targetBpm", t.originalBpm);
    t.semitones = juce::jlimit (-kMaxSemitones, kMaxSemitones, (int) tt.getProperty ("semitones", 0));
    t.preserveKey = tt.getProperty ("preserveKey", true);
    return t;
}

juce::ValueTree SliceLabProcessor::chopToTree (const ChopSettings& c)
{
    juce::ValueTree tree ("CHOP");
    tree.setProperty ("mode", (int) c.mode, nullptr);
    tree.setProperty ("sensitivity", c.sensitivity, nullptr);
    tree.setProperty ("minSliceMs", c.minSliceMs, nullptr);
    tree.setProperty ("regions", c.regions, nullptr);
    tree.setProperty ("bpm", c.bpm, nullptr);
    tree.setProperty ("beatsPerSlice", c.beatsPerSlice, nullptr);
    tree.setProperty ("snap", c.snapToZero, nullptr);
    tree.setProperty ("padsCut", c.padsCut, nullptr);
    return tree;
}

ChopSettings SliceLabProcessor::chopFromTree (const juce::ValueTree& c)
{
    ChopSettings s;
    if (! c.isValid()) return s;
    s.mode          = (ChopMode) (int) c.getProperty ("mode", (int) ChopMode::regions);
    s.sensitivity   = c.getProperty ("sensitivity", 50.0f);
    s.minSliceMs    = c.getProperty ("minSliceMs", 60.0f);
    s.regions       = c.getProperty ("regions", 16);
    s.bpm           = c.getProperty ("bpm", 90.0);
    s.beatsPerSlice = c.getProperty ("beatsPerSlice", 1.0);
    s.snapToZero    = c.getProperty ("snap", true);
    s.padsCut       = juce::jlimit (0, 2, (int) c.getProperty ("padsCut", 2));
    return s;
}

juce::ValueTree SliceLabProcessor::programToTree (const juce::String& name, const SampleData& d, const Tune& t,
                                                  const ChopSettings& c, int selected, juce::MemoryBlock* audioCache, bool history) const
{
    juce::ValueTree tree ("PROGRAM");
    tree.setProperty ("name", name, nullptr);
    tree.setProperty ("sampleName", d.name, nullptr);
    if (d.sourceCredit.isNotEmpty()) tree.setProperty ("sourceCredit", d.sourceCredit, nullptr);
    tree.setProperty ("sampleRate", d.sampleRate, nullptr);
    tree.setProperty ("selected", selected, nullptr);
    tree.appendChild (tuneToTree (t), nullptr);
    tree.appendChild (chopToTree (c), nullptr);
    juce::ValueTree slicesTree ("SLICES");
    for (const auto& s : d.slices) slicesTree.appendChild (sliceToTree (s), nullptr);
    tree.appendChild (slicesTree, nullptr);

    if (history)
        tree.setProperty ("audio", audioForHistory (d), nullptr);
    else if (d.hasAudio())
    {
        juce::MemoryBlock local;
        auto& block = audioCache != nullptr ? *audioCache : local;
        if (block.getSize() > 0 || encodeAudio (d, block))
            tree.setProperty ("audio", juce::var (block), nullptr);
    }
    return tree;
}

std::unique_ptr<SliceLabProcessor::ProgramSlot> SliceLabProcessor::programFromTree (const juce::ValueTree& tree)
{
    if (! tree.hasType ("PROGRAM")) return nullptr;
    auto slot = std::make_unique<ProgramSlot>();
    slot->name = tree.getProperty ("name", "Program").toString();
    slot->data.name = tree.getProperty ("sampleName").toString();
    slot->data.sourceCredit = tree.getProperty ("sourceCredit").toString();
    slot->data.sampleRate = tree.getProperty ("sampleRate", 44100.0);
    const auto audio = tree.getProperty ("audio");
    if (readTreeAudio (audio, slot->data))
        if (const auto* block = audio.getBinaryData()) slot->encoded = *block;
    for (const auto& st : tree.getChildWithName ("SLICES"))
        slot->data.slices.push_back (sliceFromTree (st));
    sanitiseSlices (slot->data.slices, slot->data.numSamples());
    slot->tune = tuneFromTree (tree.getChildWithName ("TUNE"));
    slot->chop = chopFromTree (tree.getChildWithName ("CHOP"));
    slot->selectedSlice = tree.getProperty ("selected", 0);
    // a tempo / pitch change is rendered again when the program is first shown
    slot->renderStale = slot->data.hasAudio()
                        && (slot->tune.semitones != 0
                            || (slot->tune.originalBpm > 0.0 && std::abs (slot->tune.targetBpm - slot->tune.originalBpm) > 1.0e-6));
    return slot;
}

bool SliceLabProcessor::saveLibraryToFile (const juce::File& file, juce::String& error)
{
    const std::lock_guard<std::recursive_mutex> stateLock (recordingQueues);
    juce::ValueTree root ("SLICELAB_LIBRARY");
    root.setProperty ("version", 1, nullptr);
    for (int i = 0; i < (int) library.size(); ++i)
    {
        auto& slot = *library[(size_t) i];
        if (i == currentProgram)
            root.appendChild (programToTree (slot.name, data, tune, chopSettings, selectedSlice, nullptr), nullptr);
        else
            root.appendChild (programToTree (slot.name, slot.data, slot.tune, slot.chop, slot.selectedSlice, &slot.encoded), nullptr);
    }

    juce::TemporaryFile temp (file);
    {
        juce::FileOutputStream out (temp.getFile());
        if (out.failedToOpen()) { error = "Couldn't write " + file.getFileName(); return false; }
        root.writeToStream (out);
    }
    if (! temp.overwriteTargetFileWithTemporary()) { error = "Couldn't write " + file.getFileName(); return false; }
    return true;
}

int SliceLabProcessor::loadLibraryFromFile (const juce::File& file, juce::String& error)
{
    const HistoryEdit history (*this);
    juce::FileInputStream in (file);
    if (in.failedToOpen()) { error = "Couldn't open " + file.getFileName(); return 0; }
    const auto root = juce::ValueTree::readFromStream (in);
    if (! root.hasType ("SLICELAB_LIBRARY")) { error = file.getFileName() + " isn't a SliceLab library"; return 0; }

    std::vector<std::unique_ptr<ProgramSlot>> loaded;
    for (const auto& pt : root)
        if (auto slot = programFromTree (pt)) loaded.push_back (std::move (slot));
    if (loaded.empty()) { error = file.getFileName() + " has no programs"; return 0; }

    // an empty program on screen is replaced by the first one loaded
    const bool replaceEmpty = ! data.hasAudio();
    const int room = kMaxLibraryPrograms - (int) library.size() + (replaceEmpty ? 1 : 0);
    if ((int) loaded.size() > room)
    {
        error = "Only " + juce::String (juce::jmax (0, room)) + " of " + juce::String (loaded.size())
                + " programs fit (the library holds " + juce::String (kMaxLibraryPrograms) + ")";
        loaded.resize ((size_t) juce::jmax (0, room));
    }
    if (loaded.empty()) return 0;

    const int count = (int) loaded.size();
    const int first = (int) library.size();
    {
        const juce::SpinLock::ScopedLockType lock (dataLock);
        for (auto& sl : loaded) library.push_back (std::move (sl));
    }
    const int emptyIndex = currentProgram;
    switchProgram (first);
    if (replaceEmpty) deleteProgram (emptyIndex);
    return count;
}
