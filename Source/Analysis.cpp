#include "Analysis.h"
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cmath>

namespace slicelab
{

juce::String keyName (KeyId k)
{
    if (k < 0) return "-";
    static const char* names[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return juce::String (names[keyTonic (k)]) + (keyIsMinor (k) ? " min" : " maj");
}

namespace
{
    std::vector<float> monoMix (const juce::AudioBuffer<float>& a)
    {
        const int n = a.getNumSamples(), ch = a.getNumChannels();
        std::vector<float> m ((size_t) n, 0.0f);
        for (int c = 0; c < ch; ++c)
        {
            const auto* d = a.getReadPointer (c);
            for (int i = 0; i < n; ++i) m[(size_t) i] += d[i] / (float) ch;
        }
        return m;
    }

    double pearson (const std::array<double, 12>& x, const double* y, int rot)
    {
        double mx = 0, my = 0;
        for (int i = 0; i < 12; ++i) { mx += x[(size_t) i]; my += y[i]; }
        mx /= 12; my /= 12;
        double sxy = 0, sxx = 0, syy = 0;
        for (int i = 0; i < 12; ++i)
        {
            const double a = x[(size_t) ((i + rot) % 12)] - mx, b = y[i] - my;
            sxy += a * b; sxx += a * a; syy += b * b;
        }
        return sxx > 0 && syy > 0 ? sxy / std::sqrt (sxx * syy) : 0.0;
    }
}

//==============================================================================
KeyId detectKey (const juce::AudioBuffer<float>& audio, double sampleRate)
{
    const int n = audio.getNumSamples();
    if (n < (int) (sampleRate * 0.5) || sampleRate <= 0) return -1;

    const auto mono = monoMix (audio);
    constexpr int order = 13, size = 1 << order;   // 8192-point FFT (~5 Hz bins at 44.1 kHz)
    juce::dsp::FFT fft (order);
    std::vector<float> window ((size_t) size), buf ((size_t) size * 2);
    for (int i = 0; i < size; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * i / (size - 1));

    // pitch class of each useful bin (65 Hz - 2.1 kHz)
    std::vector<int> binClass ((size_t) size / 2, -1);
    for (int k = 1; k < size / 2; ++k)
    {
        const double f = k * sampleRate / size;
        if (f < 65.0 || f > 2100.0) continue;
        const double midi = 69.0 + 12.0 * std::log2 (f / 440.0);
        binClass[(size_t) k] = ((int) std::lround (midi) % 12 + 12) % 12;
    }

    // up to ~400 frames spread over the sample
    const int hop = juce::jmax (size / 2, (n - size) / 400);
    std::array<double, 12> chroma {};
    double totalEnergy = 0.0;
    for (int start = 0; start + size <= juce::jmax (size, n); start += hop)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        for (int i = 0; i < size && start + i < n; ++i)
            buf[(size_t) i] = mono[(size_t) (start + i)] * window[(size_t) i];
        fft.performFrequencyOnlyForwardTransform (buf.data(), true);

        std::array<double, 12> frame {};
        double sum = 0.0;
        for (int k = 1; k < size / 2; ++k)
            if (const int pc = binClass[(size_t) k]; pc >= 0)
            {
                const double m = buf[(size_t) k];
                frame[(size_t) pc] += m * m;
                sum += m * m;
            }
        if (sum < 1.0e-6) continue;     // silence
        totalEnergy += sum;
        for (int pc = 0; pc < 12; ++pc) chroma[(size_t) pc] += std::sqrt (frame[(size_t) pc] / sum);
        if (start + size >= n) break;
    }
    if (totalEnergy <= 0.0) return -1;

    static const double major[] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static const double minor[] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

    double best = -2.0, second = -2.0;
    KeyId bestKey = -1;
    for (int tonic = 0; tonic < 12; ++tonic)
        for (int minorMode = 0; minorMode < 2; ++minorMode)
        {
            const double r = pearson (chroma, minorMode ? minor : major, tonic);
            if (r > best) { second = best; best = r; bestKey = makeKey (tonic, minorMode == 1); }
            else if (r > second) second = r;
        }

    // drums and noise give flat chroma and weak, ambiguous matches
    return best >= 0.6 ? bestKey : -1;
}

//==============================================================================
double detectTempo (const juce::AudioBuffer<float>& audio, double sampleRate)
{
    const int n = audio.getNumSamples();
    const double seconds = sampleRate > 0 ? n / sampleRate : 0.0;
    if (seconds < 1.5) return 0.0;

    // onset strength: spectral flux, 1024-point frames every 256 samples (scaled to the rate)
    const auto mono = monoMix (audio);
    constexpr int order = 10, size = 1 << order;
    const int hop = juce::jmax (64, (int) std::lround (256.0 * sampleRate / 44100.0));
    juce::dsp::FFT fft (order);
    std::vector<float> window ((size_t) size), buf ((size_t) size * 2), prev ((size_t) size / 2, 0.0f);
    for (int i = 0; i < size; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * i / (size - 1));

    std::vector<double> env;
    for (int start = 0; start + size <= n; start += hop)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        for (int i = 0; i < size; ++i) buf[(size_t) i] = mono[(size_t) (start + i)] * window[(size_t) i];
        fft.performFrequencyOnlyForwardTransform (buf.data(), true);
        double flux = 0.0;
        for (int k = 1; k < size / 2; ++k)
        {
            const float m = std::log1p (100.0f * buf[(size_t) k]);
            flux += juce::jmax (0.0f, m - prev[(size_t) k]);
            prev[(size_t) k] = m;
        }
        env.push_back (flux);
    }
    const double envRate = sampleRate / hop;
    if (env.size() < 32) return 0.0;

    // remove the slow trend so only the pulses remain
    std::vector<double> e (env.size());
    const int w = (int) (envRate * 0.25);
    for (size_t i = 0; i < env.size(); ++i)
    {
        double s = 0; int c = 0;
        for (int j = (int) i - w; j <= (int) i + w; ++j)
            if (j >= 0 && j < (int) env.size()) { s += env[(size_t) j]; ++c; }
        e[i] = juce::jmax (0.0, env[i] - s / c);
    }

    auto autocorr = [&e] (double lag)
    {
        const int L = (int) lag;
        const double t = lag - L;
        double s = 0.0;
        for (size_t i = 0; i + (size_t) L + 1 < e.size(); ++i)
            s += e[i] * (e[i + (size_t) L] * (1.0 - t) + e[i + (size_t) L + 1] * t);
        return s / (double) (e.size() - (size_t) L);
    };
    double zero = 0.0;
    for (double v : e) zero += v * v;
    zero /= (double) e.size();
    if (zero <= 0.0) return 0.0;

    // score every tempo 60-200 BPM in 0.25 BPM steps; reward the half-tempo pulse too and
    // lean towards the 85-150 range most loops live in
    double bestBpm = 0.0, bestScore = 0.0;
    for (double bpm = 60.0; bpm <= 200.0; bpm += 0.25)
    {
        const double lag = 60.0 * envRate / bpm;
        if (lag * 2 >= (double) e.size() / 2) continue;
        const double s = autocorr (lag) + 0.5 * autocorr (lag * 2.0);
        const double prior = std::exp (-0.5 * std::pow (std::log2 (bpm / 115.0) / 0.5, 2.0));
        const double score = s * prior;
        if (score > bestScore) { bestScore = score; bestBpm = bpm; }
    }
    if (bestBpm <= 0.0 || autocorr (60.0 * envRate / bestBpm) < 0.15 * zero) return 0.0;   // no steady beat

    // a loop trimmed to whole bars of 4/4 gives the exact tempo
    for (int bars : { 1, 2, 4, 8, 16, 32, 64 })
    {
        const double barBpm = bars * 4.0 * 60.0 / seconds;
        for (double m : { 1.0, 2.0, 0.5 })
            if (std::abs (barBpm * m / bestBpm - 1.0) < 0.03)
            {
                const double snapped = barBpm * m;
                if (snapped >= 60.0 && snapped <= 200.0) return snapped;
            }
    }
    return bestBpm;
}

//==============================================================================
NameHints parseNameHints (const juce::String& fileName)
{
    NameHints h;
    const auto stem = juce::File::createFileWithoutCheckingPath ("/" + fileName).getFileNameWithoutExtension();

    juce::StringArray tokens;
    juce::String cur;
    for (auto c : stem)
    {
        if (juce::CharacterFunctions::isLetterOrDigit (c) || c == '#') cur += c;
        else { if (cur.isNotEmpty()) tokens.add (cur); cur.clear(); }
    }
    if (cur.isNotEmpty()) tokens.add (cur);

    // tempo: "92bpm", "bpm92", "92 bpm", else the first plain number 60-200
    double plain = 0.0;
    for (int i = 0; i < tokens.size() && h.bpm == 0.0; ++i)
    {
        const auto t = tokens[i].toLowerCase();
        auto inRange = [] (double v) { return v >= 50.0 && v <= 250.0; };
        if (t.endsWith ("bpm") && t.dropLastCharacters (3).containsOnly ("0123456789."))
        { if (const double v = t.dropLastCharacters (3).getDoubleValue(); inRange (v)) h.bpm = v; }
        else if (t.startsWith ("bpm") && t.substring (3).containsOnly ("0123456789."))
        { if (const double v = t.substring (3).getDoubleValue(); inRange (v)) h.bpm = v; }
        else if (t == "bpm" && i > 0 && tokens[i - 1].containsOnly ("0123456789"))
        { if (const double v = tokens[i - 1].getDoubleValue(); inRange (v)) h.bpm = v; }
        else if (plain == 0.0 && t.containsOnly ("0123456789") && t.length() >= 2 && t.length() <= 3)
        { if (const double v = t.getDoubleValue(); v >= 60.0 && v <= 200.0) plain = v; }
    }
    if (h.bpm == 0.0) h.bpm = plain;

    // key: "Am", "C#min", "Ebmaj", "F#", "A minor", "Key_F" (the last one found wins)
    auto modeWord = [] (const juce::String& m) -> int   // 1 = minor, 0 = major, -1 = not a mode
    {
        if (m == "m" || m == "min" || m.equalsIgnoreCase ("minor") || m.equalsIgnoreCase ("mi")) return 1;
        if (m.equalsIgnoreCase ("maj") || m.equalsIgnoreCase ("major") || m == "M") return 0;
        return -1;
    };
    static const int letterPc[] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
    for (int i = 0; i < tokens.size(); ++i)
    {
        const auto t = tokens[i];
        if (t.isEmpty() || t[0] < 'A' || t[0] > 'G') continue;
        int pc = letterPc[t[0] - 'A'];
        auto rest = t.substring (1);
        bool accidental = false;
        if (rest.startsWithChar ('#')) { ++pc; rest = rest.substring (1); accidental = true; }
        else if (rest.startsWithChar ('b') && ! rest.startsWithIgnoreCase ("bpm")) { --pc; rest = rest.substring (1); accidental = true; }

        int mode = rest.isEmpty() ? -1 : modeWord (rest);
        if (rest.isNotEmpty() && mode < 0) continue;   // an ordinary word starting with A-G
        if (mode < 0 && i + 1 < tokens.size()) mode = modeWord (tokens[i + 1]);
        const bool afterKeyWord = i > 0 && tokens[i - 1].equalsIgnoreCase ("key");
        if (mode < 0 && ! accidental && ! afterKeyWord) continue;   // a lone "A" or "C" is too ambiguous
        h.key = makeKey (pc, mode == 1);
    }
    return h;
}

} // namespace slicelab
