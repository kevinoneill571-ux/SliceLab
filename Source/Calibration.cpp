#include "Calibration.h"
#include "DrumSynth.h"
#include "PluginProcessor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>

namespace calib
{
namespace
{
    constexpr int kHits = 16;                 // 8 normal, then 8 accented
    constexpr double kSpacing = 1.0;          // seconds between hits
    constexpr double kLeadIn = 1.0;           // the MIDI file's first hit
    constexpr double kWindow = 0.95;          // seconds of each hit that are measured
    const double positions[] { 0.0, 0.2, 0.8, 1.0 };   // besides 12 o'clock (0.5)

    /** The knobs the hardware has on each voice (SliceLab's extras, like the snare's Tune, are left out). */
    std::vector<juce::String> hardwareKnobs (Machine m, int v)
    {
        if (m == Machine::hybrid)
        {
            switch (v)
            {
                case HybridDrums::kick:   return { "tune", "attack", "decay" };
                case HybridDrums::snare:  return { "tune", "tone", "snappy" };
                case HybridDrums::lowTom: case HybridDrums::midTom: case HybridDrums::hiTom: return { "tune", "decay" };
                case HybridDrums::ride: case HybridDrums::crash: return { "tune" };
                case HybridDrums::openHat: case HybridDrums::closedHat: return { "decay" };   // (SliceLab's hat Tune is an extra)
                default: return {};
            }
        }
        switch (v)
        {
            case DrumSynth::kick:   return { "tune", "tone", "decay" };
            case DrumSynth::snare:  return { "tone", "snappy" };
            case DrumSynth::lowTom: case DrumSynth::midTom: case DrumSynth::hiTom: return { "tune" };
            case DrumSynth::clap:   return { "length" };
            case DrumSynth::cymbal: case DrumSynth::openHat: return { "tone", "decay" };
            case DrumSynth::closedHat: return { "tone" };
            default: return {};
        }
    }

    juce::String paramId (Machine m, int v, const juce::String& knob)
    {
        if (m == Machine::hybrid) return DrumSynth::hybridParamId (v, knob);
        if (knob == "snappy") return "drum_sd_snappy";
        if (knob == "length") return "drum_cp_length";
        return "drum_" + DrumSynth::voiceId (v) + "_" + knob;
    }

    juce::String knobLabel (Machine m, int v, const juce::String& knob)
    {
        if (m == Machine::hybrid) return knob.substring (0, 1).toUpperCase() + knob.substring (1);
        if (knob == "length") return "Offset (clap length)";
        if (knob == "tune" && v == DrumSynth::kick) return "Tuning (in the Accent section)";
        return knob.substring (0, 1).toUpperCase() + knob.substring (1);
    }

    double median (std::vector<double> x)
    {
        if (x.empty()) return 0.0;
        std::sort (x.begin(), x.end());
        return x[x.size() / 2];
    }

    /** Magnitude spectrum of `n` samples from `x` (Hann window, zero-padded to 2^order). */
    std::vector<float> spectrum (const float* x, int n, int order)
    {
        const int size = 1 << order;
        std::vector<float> buf ((size_t) size * 2, 0.0f);
        n = juce::jmin (n, size);
        for (int i = 0; i < n; ++i)
            buf[(size_t) i] = x[i] * (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / juce::jmax (1, n - 1)));
        juce::dsp::FFT fft (order);
        fft.performFrequencyOnlyForwardTransform (buf.data());
        buf.resize ((size_t) size / 2);
        return buf;
    }
}

juce::String machineName (Machine m) { return m == Machine::hybrid ? "Hybrid" : "Analog"; }

juce::String fileId (Machine m, int v)
{
    if (m == Machine::hybrid)
    {
        constexpr const char* ids[] { "bd", "sd", "lt", "mt", "ht", "rs", "cp", "rd", "cr", "oh", "ch" };
        return ids[juce::jlimit (0, (int) HybridDrums::numVoices - 1, v)];
    }
    return DrumSynth::voiceId (v);
}

juce::String voiceName (Machine m, int v)
{
    return m == Machine::hybrid ? juce::String (HybridDrums::name (v)) : DrumSynth::voiceName (v);
}

int kitNote (Machine m, int v)
{
    // The Hybrid hardware's own note map: ride and crash sit where a General MIDI map has them,
    // not on SliceLab's cowbell and cymbal notes.
    if (m == Machine::hybrid)
    {
        constexpr int notes[] { 36, 38, 43, 47, 50, 37, 39, 51, 49, 46, 42 };
        return notes[juce::jlimit (0, (int) HybridDrums::numVoices - 1, v)];
    }
    return DrumSynth::midiNote (v);
}

bool isTonal (Machine m, int v)
{
    if (m == Machine::hybrid)
        return v != HybridDrums::clap && v != HybridDrums::ride && v != HybridDrums::crash
            && v != HybridDrums::openHat && v != HybridDrums::closedHat;
    return v != DrumSynth::clap && v != DrumSynth::cymbal && v != DrumSynth::openHat && v != DrumSynth::closedHat;
}

juce::String clockPosition (double p)
{
    if (p <= 0.01) return "fully left";
    if (p >= 0.99) return "fully right";
    if (std::abs (p - 0.5) < 0.01) return "12 o'clock";
    if (std::abs (p - 0.2) < 0.01) return "9 o'clock";
    if (std::abs (p - 0.8) < 0.01) return "3 o'clock";
    return juce::String (juce::roundToInt (p * 100)) + "%";
}

std::vector<Take> takes (Machine m)
{
    std::vector<Take> t;
    for (int v = 0; v < DrumSynth::numVoices; ++v)
    {
        const auto id = fileId (m, v);
        t.push_back ({ m, v, id + "_center.wav", {} });
        for (const auto& knob : hardwareKnobs (m, v))
            for (double p : positions)
                t.push_back ({ m, v, id + "_" + knob + "_" + juce::String (juce::roundToInt (p * 100)).paddedLeft ('0', 3) + ".wav", { { knob, p } } });
    }
    return t;
}

juce::Result writeKit (const juce::File& folder, Machine m)
{
    if (! folder.createDirectory()) return juce::Result::fail ("Can't create " + folder.getFullPathName());

    for (int v = 0; v < DrumSynth::numVoices; ++v)
    {
        juce::MidiMessageSequence seq;
        constexpr int ppq = 960;
        seq.addEvent (juce::MidiMessage::tempoMetaEvent (500000), 0.0);   // 120 BPM: a beat is 0.5 s
        for (int k = 0; k < kHits; ++k)
        {
            const double t = (kLeadIn + k * kSpacing) * 2.0 * ppq;
            const auto vel = (juce::uint8) (k < kHits / 2 ? 100 : 127);
            seq.addEvent (juce::MidiMessage::noteOn (10, kitNote (m, v), vel), t);
            seq.addEvent (juce::MidiMessage::noteOff (10, kitNote (m, v)), t + 0.1 * 2.0 * ppq);
        }
        seq.updateMatchedPairs();
        juce::MidiFile mf;
        mf.setTicksPerQuarterNote (ppq);
        mf.addTrack (seq);
        auto f = folder.getChildFile (fileId (m, v) + ".mid");
        f.deleteFile();
        juce::FileOutputStream out (f);
        if (! out.openedOk() || ! mf.writeTo (out)) return juce::Result::fail ("Can't write " + f.getFullPathName());
    }

    juce::String md;
    md << "# Recording kit (" << machineName (m) << " machine)\n\n"
       << "Each take is one recording of one voice from its own output. For every take:\n\n"
       << (m == Machine::hybrid
             ? "1. Set every knob of the voice to 12 o'clock, its **Level fully right** and the **Accent** knob to 12 o'clock. "
               "Leave the voice out of the FX bus.\n"
             : "1. Set every knob of the voice to 12 o'clock, its **Level fully right**, the **Accent** knob to 12 o'clock "
               "and the toms, rim shot and clap switches to Tom, Rim and Clap. Leave the voice out of the FX bus.\n")
       << "2. Turn the knob named in the table to the position shown.\n"
       << "3. Play the voice's MIDI file (channel 10, 120 BPM) into the machine and record its output, from a "
          "little before the first hit to a second after the last. 16 hits: 8 normal, then 8 accented.\n"
       << "4. Save the recording as the file name shown (WAV or AIFF, any sample rate, mono or stereo) in one folder.\n\n"
       << (m == Machine::hybrid
             ? "The MIDI files use the notes in the table. If your machine is set to a different note map, change them to match.\n\n"
               "Then run `SliceLabCalibrate compare <that folder> hybrid`: it writes REPORT.md there. Takes you skip are left out.\n\n"
             : "Then run `SliceLabCalibrate compare <that folder>`: it writes REPORT.md there. Takes you skip are left out.\n\n")
       << "| File | Voice | MIDI file | Note | Knob | Position |\n|---|---|---|---|---|---|\n";
    for (const auto& t : takes (m))
        md << "| " << t.file << " | " << voiceName (m, t.voice) << " | " << fileId (m, t.voice) << ".mid | " << kitNote (m, t.voice) << " | "
           << (t.settings.empty() ? juce::String ("(all centred)") : knobLabel (m, t.voice, t.settings[0].knob)) << " | "
           << (t.settings.empty() ? juce::String ("12 o'clock") : clockPosition (t.settings[0].position)) << " |\n";
    if (! folder.getChildFile ("TAKES.md").replaceWithText (md)) return juce::Result::fail ("Can't write TAKES.md");
    return juce::Result::ok();
}

Hit measure (const float* x, int n, double sr, bool tonal)
{
    Hit h;
    if (n <= 0 || sr <= 0.0) return h;
    int peakAt = 0;
    for (int i = 0; i < n; ++i)
        if (std::abs (x[i]) > h.peak) { h.peak = std::abs (x[i]); peakAt = i; }
    if (h.peak <= 0.0) return h;

    // level: the loudest sample over 5 ms, every 1 ms
    const int w = juce::jmax (1, (int) (0.005 * sr)), hop = juce::jmax (1, (int) (0.001 * sr));
    int lastLoud = peakAt;
    for (int i = peakAt; i + w <= n; i += hop)
    {
        float e = 0.0f;
        for (int j = i; j < i + w; ++j) e = std::max (e, std::abs (x[j]));
        if (e >= h.peak / 10.0) lastLoud = i + w / 2;
    }
    h.decayMs = (lastLoud - peakAt) / sr * 1000.0;

    const int order = sr > 60000.0 ? 15 : 14;
    if (tonal)
    {
        const int from = juce::jmin (n - 1, peakAt + (int) (0.002 * sr));
        const auto mag = spectrum (x + from, n - from, order);
        const double binHz = sr / (1 << order);
        int best = -1;
        for (int b = juce::jmax (1, (int) (20.0 / binHz)); b < juce::jmin ((int) mag.size() - 1, (int) (2000.0 / binHz)); ++b)
            if (best < 0 || mag[(size_t) b] > mag[(size_t) best]) best = b;
        if (best > 0)
        {
            const double a = mag[(size_t) best - 1], b = mag[(size_t) best], c = mag[(size_t) best + 1];
            const double d = a - 2.0 * b + c;
            h.pitchHz = (best + (std::abs (d) > 1e-12 ? 0.5 * (a - c) / d : 0.0)) * binHz;
        }
    }

    {
        const auto mag = spectrum (x, juce::jmin (n, (int) (0.1 * sr)), order);
        const double binHz = sr / (1 << order);
        double num = 0.0, den = 0.0;
        for (int b = (int) (20.0 / binHz); b < juce::jmin ((int) mag.size(), (int) (20000.0 / binHz)); ++b)
        {
            num += b * binHz * mag[(size_t) b];
            den += mag[(size_t) b];
        }
        h.centroidHz = den > 0.0 ? num / den : 0.0;
    }
    return h;
}

bool sliceTake (const juce::AudioBuffer<float>& buf, double sr, std::vector<Hit>& normal, std::vector<Hit>& accented, bool tonal)
{
    normal.clear();
    accented.clear();
    const int n = buf.getNumSamples();
    std::vector<float> mono ((size_t) n, 0.0f);
    for (int c = 0; c < buf.getNumChannels(); ++c)
        for (int i = 0; i < n; ++i) mono[(size_t) i] += buf.getSample (c, i) / (float) buf.getNumChannels();

    float peak = 0.0f;
    for (auto s : mono) peak = std::max (peak, std::abs (s));
    if (peak <= 0.0f) return false;
    int onset = -1;
    for (int i = 0; i < n; ++i) if (std::abs (mono[(size_t) i]) > 0.05f * peak) { onset = i; break; }
    if (onset < 0) return false;
    onset = juce::jmax (0, onset - (int) (0.002 * sr));

    const int len = (int) (kWindow * sr), step = (int) std::lround (kSpacing * sr);
    if (onset + (kHits - 1) * step + len > n) return false;
    for (int k = 0; k < kHits; ++k)
        (k < kHits / 2 ? normal : accented).push_back (measure (mono.data() + onset + k * step, len, sr, tonal));
    return true;
}

juce::AudioBuffer<float> renderTake (const Take& t, double sr)
{
    SliceLabProcessor proc;
    auto set = [&] (const juce::String& id, float value)
    {
        if (auto* p = proc.apvts.getParameter (id)) p->setValueNotifyingHost (p->convertTo0to1 (value));
    };
    const bool hybrid = t.machine == Machine::hybrid;
    set ("drum_hybrid", hybrid ? 1.0f : 0.0f);
    set ("drum_accent", 50.0f);
    for (int v = 0; v < DrumSynth::numVoices; ++v)
    {
        set ("drum_" + DrumSynth::voiceId (v) + "_level", 100.0f);
        for (const auto* k : { "tune", "tone", "decay" }) set ("drum_" + DrumSynth::voiceId (v) + "_" + k, 50.0f);
        set ("drum_" + DrumSynth::voiceId (v) + "_alt", 0.0f);
        set ("drum_" + DrumSynth::voiceId (v) + "_send", 0.0f);
    }
    set ("drum_sd_snappy", 50.0f);
    set ("drum_cp_length", 50.0f);
    for (int v = 0; v < DrumSynth::numVoices; ++v)
    {
        set (DrumSynth::hybridParamId (v, "level"), 100.0f);
        for (const auto* k : { "tune", "decay" }) set (DrumSynth::hybridParamId (v, k), 50.0f);
    }
    for (const auto* k : { "attack" }) set (DrumSynth::hybridParamId (DrumSynth::kick, k), 50.0f);
    for (const auto* k : { "tone", "snappy" }) set (DrumSynth::hybridParamId (DrumSynth::snare, k), 50.0f);
    for (const auto& s : t.settings) set (paramId (t.machine, t.voice, s.knob), (float) (s.position * 100.0));

    DrumSynth ds;
    ds.attach (proc.apvts);
    ds.prepare (sr);
    const int step = (int) std::lround (kSpacing * sr), lead = (int) (0.5 * sr);
    juce::AudioBuffer<float> out (1, lead + kHits * step);
    out.clear();
    std::vector<float> r ((size_t) step);
    ds.render (out.getWritePointer (0), r.data(), lead);
    for (int k = 0; k < kHits; ++k)
    {
        ds.trigger (t.voice, k >= kHits / 2);
        ds.render (out.getWritePointer (0, lead + k * step), r.data(), step);
    }
    return out;
}

juce::String compare (const juce::File& folder, Machine m)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();

    struct Result { Take take; Hit rec, ours, recAcc, oursAcc; bool found = false; };
    std::vector<Result> results;
    for (const auto& t : takes (m))
    {
        auto f = folder.getChildFile (t.file);
        if (! f.existsAsFile()) f = f.withFileExtension ("aif");
        if (! f.existsAsFile()) f = f.withFileExtension ("aiff");
        if (! f.existsAsFile()) continue;
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (f));
        if (reader == nullptr) continue;
        juce::AudioBuffer<float> rec ((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read (&rec, 0, rec.getNumSamples(), 0, true, true);
        const double sr = reader->sampleRate;

        Result r;
        r.take = t;
        std::vector<Hit> rn, ra, on, oa;
        const bool tonal = isTonal (m, t.voice);
        if (! sliceTake (rec, sr, rn, ra, tonal)) continue;
        if (! sliceTake (renderTake (t, sr), sr, on, oa, tonal)) continue;
        auto avg = [] (const std::vector<Hit>& hs)
        {
            Hit h;
            std::vector<double> p, d, fr, c;
            for (const auto& x : hs) { p.push_back (x.peak); d.push_back (x.decayMs); fr.push_back (x.pitchHz); c.push_back (x.centroidHz); }
            h.peak = median (p); h.decayMs = median (d); h.pitchHz = median (fr); h.centroidHz = median (c);
            return h;
        };
        r.rec = avg (rn); r.recAcc = avg (ra); r.ours = avg (on); r.oursAcc = avg (oa);
        r.found = true;
        results.push_back (r);
    }

    juce::String md;
    md << "# SliceLab's " << machineName (m) << " machine against the recordings\n\n";
    if (results.empty())
    {
        md << "No takes found in " << folder.getFullPathName() << ". Name the recordings as TAKES.md lists them.\n";
        folder.getChildFile ("REPORT.md").replaceWithText (md);
        return md;
    }
    md << "Pitch, decay (to -20 dB) and brightness are medians of the 8 normal hits. Level is against the voice's "
          "centred take; Accent is how much louder the accented hits are. Differences over 5% (pitch), 15% (decay, "
          "brightness) or 1.5 dB are marked **!**.\n\n"
       << "| Take | Measure | Recording | SliceLab | Difference |\n|---|---|---|---|---|\n";

    auto centreOf = [&] (int v) -> const Result*
    {
        for (const auto& r : results) if (r.take.voice == v && r.take.settings.empty()) return &r;
        return nullptr;
    };
    int marks = 0;
    auto row = [&] (const juce::String& file, const juce::String& what, double a, double b, const juce::String& unit, bool db, double tol)
    {
        if (! (a > 0.0 || db) || ! std::isfinite (a) || ! std::isfinite (b)) return;
        const double diff = db ? b - a : (b / a - 1.0) * 100.0;
        const bool off = std::abs (diff) > tol;
        marks += off ? 1 : 0;
        auto num = [db] (double x) { return db ? juce::String (x, 1) : juce::String (juce::roundToInt (x)); };
        md << "| " << file << " | " << what << " | " << num (a) << unit << " | " << num (b) << unit
           << " | " << (diff >= 0 ? "+" : "") << juce::String (diff, 1) << (db ? " dB" : "%") << (off ? " **!**" : "") << " |\n";
    };
    for (const auto& r : results)
    {
        const auto& f = r.take.file;
        if (isTonal (m, r.take.voice)) row (f, "Pitch", r.rec.pitchHz, r.ours.pitchHz, " Hz", false, 5.0);
        row (f, "Decay", r.rec.decayMs, r.ours.decayMs, " ms", false, 15.0);
        row (f, "Brightness", r.rec.centroidHz, r.ours.centroidHz, " Hz", false, 15.0);
        row (f, "Accent", 20.0 * std::log10 (r.recAcc.peak / r.rec.peak), 20.0 * std::log10 (r.oursAcc.peak / r.ours.peak), "", true, 1.5);
        if (const auto* c = centreOf (r.take.voice); c != nullptr && c != &r)
            row (f, "Level", 20.0 * std::log10 (r.rec.peak / c->rec.peak), 20.0 * std::log10 (r.ours.peak / c->ours.peak), "", true, 1.5);
    }
    md << "\n" << (int) results.size() << " takes compared, " << marks << " measurements outside the tolerances.\n";
    folder.getChildFile ("REPORT.md").replaceWithText (md);
    return md;
}
}
