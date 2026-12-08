#include "HybridDrums.h"
#include <cmath>

// Parts values are from the TR-909 service notes (first edition, June 1984), voicing board
// schematic (page 11), using the production values where "Change information" (page 7) lists one.

namespace
{
    constexpr double pi = juce::MathConstants<double>::pi;
    constexpr double twoPi = juce::MathConstants<double>::twoPi;

    constexpr const char* names[] { "Kick", "Snare", "Low tom", "Mid tom", "Hi tom", "Rim shot", "Clap", "Ride",
                                    "Crash", "Open hat", "Closed hat" };

    // Each voice scaled so a normal hit with the knobs at their defaults peaks where the analog
    // machine's does (measured; see the tests).
    constexpr double outScale[] { 0.686, 0.205, 0.454, 0.451, 0.433, 0.777, 0.989, 0.457, 0.458, 0.625, 0.496 };

    inline double perSample (double tau, double fs) { return std::exp (-1.0 / std::max (1.0, tau * fs)); }

    /** Audio-taper ("A") pot: 15% of its resistance at the middle of its travel. */
    inline double taperA (double k) { return (std::exp (3.47 * k) - 1.0) / (std::exp (3.47) - 1.0); }

    inline double frac (double x) { return x - std::floor (x); }
    /** The VCOs: an integrator and a Schmitt trigger, i.e. a triangle (phase 0 = bottom). */
    inline double tri (double ph) { return 1.0 - 4.0 * std::abs (frac (ph) - 0.5); }
    /** The diode / transistor shapers that round the triangles into (near) sines. */
    inline double shape (double x) { static const double n = 1.0 / std::tanh (1.8); return std::tanh (1.8 * x) * n; }

    inline double blep (double t, double dt)
    {
        if (t < dt)       { t /= dt;            return t + t - t * t - 1.0; }
        if (t > 1.0 - dt) { t = (t - 1.0) / dt; return t * t + t + t + 1.0; }
        return 0.0;
    }
    inline double square (double ph, double dt)
    {
        const double p = frac (ph);
        double p2 = p + 0.5;
        if (p2 >= 1.0) p2 -= 1.0;
        return (p < 0.5 ? 1.0 : -1.0) + blep (p, dt) - blep (p2, dt);
    }

    using Bq = HybridDrums::Bq;
    void lowPass2 (Bq& f, double hz, double q, double fs)  { const double w = twoPi * hz; f.design (w * w, 0, 0, w * w, w / q, 1, fs, hz); }
    void highPass2 (Bq& f, double hz, double q, double fs) { const double w = twoPi * hz; f.design (0, 0, 1, w * w, w / q, 1, fs, hz); }
    void bandPass2 (Bq& f, double hz, double q, double fs) { const double w = twoPi * hz; f.design (0, w / q, 0, w * w, w / q, 1, fs, hz); }
    void highPass1 (Bq& f, double hz, double fs)           { const double w = twoPi * hz; f.design (0, 1, 0, w, 1, 0, fs, hz); }
    void lowPass1 (Bq& f, double hz, double fs)            { const double w = twoPi * hz; f.design (w, 0, 0, w, 1, 0, fs, hz); }

    /** Unity-gain Sallen-Key low-pass: R1, R2 in series, C1 from their join to the output, C2 to ground. */
    void sallenKeyLow (Bq& f, double R1, double R2, double C1, double C2, double fs)
    {
        const double w = 1.0 / std::sqrt (R1 * R2 * C1 * C2);
        const double q = std::sqrt (R1 * R2 * C1 * C2) / (C2 * (R1 + R2));
        lowPass2 (f, w / twoPi, q, fs);
    }
    /** Unity-gain Sallen-Key high-pass: two equal capacitors C, R1 from their join to the output, R2 to ground. */
    void sallenKeyHigh (Bq& f, double C, double R1, double R2, double fs)
    {
        highPass2 (f, 1.0 / (twoPi * C * std::sqrt (R1 * R2)), 0.5 * std::sqrt (R2 / R1), fs);
    }
    /** Multiple-feedback band-pass: R1 in, R2 feedback, R3 to ground, two equal capacitors C. */
    void mfbBandPass (Bq& f, double R1, double R2, double R3, double C, double fs)
    {
        const double Rp = R1 * R3 / (R1 + R3);
        const double f0 = 1.0 / (twoPi * C * std::sqrt (R2 * Rp));
        bandPass2 (f, f0, 0.5 * std::sqrt (R2 / Rp), fs);
    }

    //==============================================================================
    // The ROM samples. The originals were recordings, compressed before they were cut to 6 bits
    // (page 5) so the envelope circuits can put the decay back; these are synthesised the same way.
    struct Rng
    {
        uint32_t s;
        double next() { s = s * 1664525u + 1013904223u; return (s >> 8) * (1.0 / 16777216.0); }
    };

    struct Metal
    {
        int partials;          // inharmonic partials, log-spread between lo and hi
        double lo, hi;
        double noise;          // plus this much noise above noiseHp
        double noiseHp;
        double decay;          // the recording's own decay (seconds), before compression
        double squash;         // 0 = as recorded, 1 = flat
        double endFade;        // fraction at the end that fades out
        std::vector<std::pair<double, double>> bell;   // fixed partials (Hz, level)
    };

    void synthMetal (int8_t* out, int len, double fs, const Metal& m, uint32_t seed)
    {
        Rng rng { seed };
        std::vector<double> x ((size_t) len, 0.0);
        auto addPartial = [&] (double hz, double amp, double tau)
        {
            const double w = twoPi * hz / fs, cw = std::cos (w), sw = std::sin (w);
            const double p0 = twoPi * rng.next();
            double c = std::cos (p0), s = std::sin (p0), a = amp;
            const double k = std::exp (-1.0 / (tau * fs));
            for (int i = 0; i < len; ++i)
            {
                x[(size_t) i] += s * a;
                const double c2 = c * cw - s * sw;
                s = s * cw + c * sw;
                c = c2;
                a *= k;
                if ((i & 1023) == 1023) { const double r = 1.0 / std::sqrt (c * c + s * s); c *= r; s *= r; }
            }
        };
        for (int p = 0; p < m.partials; ++p)
        {
            const double hz = m.lo * std::pow (m.hi / m.lo, rng.next());
            addPartial (hz, (0.4 + 0.6 * rng.next()) / std::sqrt (hz / 1000.0), m.decay * (0.6 + 0.8 * rng.next()));
        }
        for (const auto& [hz, amp] : m.bell) addPartial (hz, amp, m.decay * 1.5);
        // noise through a one-pole high-pass
        const double a = std::exp (-twoPi * m.noiseHp / fs);
        double prev = 0.0, hp = 0.0, env = 1.0;
        const double k = std::exp (-1.0 / (m.decay * fs));
        const double nScale = m.noise * std::sqrt ((double) m.partials) * 0.2;
        for (int i = 0; i < len; ++i)
        {
            const double w = rng.next() * 2.0 - 1.0;
            hp = a * (hp + w - prev);
            prev = w;
            x[(size_t) i] += hp * nScale * env;
            env *= k;
        }
        // compress: divide by the running level to the power `squash`
        double ms = 0.0;
        const double km = std::exp (-1.0 / (0.004 * fs));
        for (int i = 0; i < len; ++i) ms = km * ms + (1.0 - km) * x[(size_t) i] * x[(size_t) i];   // settle on the start
        ms = 0.0;
        double peak = 1.0e-9;
        for (int i = 0; i < len; ++i)
        {
            ms = km * ms + (1.0 - km) * x[(size_t) i] * x[(size_t) i];
            const double rms = std::sqrt (ms) + 1.0e-6;
            x[(size_t) i] /= std::pow (rms, m.squash);
            const double fadeStart = len * (1.0 - m.endFade);
            if (i > fadeStart) x[(size_t) i] *= std::pow (1.0 - (i - fadeStart) / (len - fadeStart), 2.0);
            peak = std::max (peak, std::abs (x[(size_t) i]));
        }
        // 6 bits: -32 .. 31
        for (int i = 0; i < len; ++i)
            out[i] = (int8_t) juce::jlimit (-32, 31, (int) std::lround (x[(size_t) i] / peak * 31.0));
    }

    std::vector<int8_t> makeRom (int which)
    {
        std::vector<int8_t> r (32768, 0);
        if (which == 0)
        {
            // HN61256P C43: the open hat runs from address 0 to 110 0000 0000 0000 (24576), the
            // closed hat from there to the end (page 5's address table). Played at ~30 kHz.
            synthMetal (r.data(), 24576, 30000.0, { 48, 2600.0, 14000.0, 0.8, 5000.0, 0.45, 0.85, 0.25, {} }, 909u);
            synthMetal (r.data() + 24576, 8192, 30000.0, { 48, 3200.0, 14500.0, 0.9, 6000.0, 0.10, 0.80, 0.10, {} }, 2u);
        }
        else if (which == 1)
        {
            // C42, crash: dense and noisy
            synthMetal (r.data(), 32768, 32000.0, { 160, 340.0, 13000.0, 0.7, 2500.0, 0.9, 0.92, 0.05, {} }, 42u);
        }
        else
        {
            // C44, ride: a bell over a quieter wash
            synthMetal (r.data(), 32768, 32000.0,
                        { 110, 1900.0, 13000.0, 0.35, 4000.0, 1.1, 0.80, 0.05,
                          { { 523.0, 1.6 }, { 1271.0, 1.3 }, { 1887.0, 0.9 }, { 2436.0, 1.0 }, { 3150.0, 0.7 }, { 4410.0, 0.6 } } }, 44u);
        }
        return r;
    }
}

//==============================================================================
void HybridDrums::Bq::design (double n0, double n1, double n2, double d0, double d1, double d2, double fs, double warpHz) noexcept
{
    const double K = warpHz > 0.0 && warpHz < fs * 0.45 ? twoPi * warpHz / std::tan (pi * warpHz / fs) : 2.0 * fs;
    if (n2 == 0.0 && d2 == 0.0)
    {
        const double a0 = d0 + d1 * K;
        b0 = (n0 + n1 * K) / a0;
        b1 = (n0 - n1 * K) / a0;
        a1 = (d0 - d1 * K) / a0;
        b2 = a2 = 0.0;
        return;
    }
    const double K2 = K * K;
    const double a0 = d0 + d1 * K + d2 * K2;
    b0 = (n0 + n1 * K + n2 * K2) / a0;
    b1 = (2.0 * n0 - 2.0 * n2 * K2) / a0;
    b2 = (n0 - n1 * K + n2 * K2) / a0;
    a1 = (2.0 * d0 - 2.0 * d2 * K2) / a0;
    a2 = (d0 - d1 * K + d2 * K2) / a0;
}

const char* HybridDrums::name (int v) noexcept { return names[juce::jlimit (0, (int) numVoices - 1, v)]; }

const std::vector<int8_t>& HybridDrums::rom (int which)
{
    static const std::vector<int8_t> roms[3] { makeRom (0), makeRom (1), makeRom (2) };
    return roms[juce::jlimit (0, 2, which)];
}

void HybridDrums::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 44100.0;
    over = std::max (1, (int) std::ceil (176400.0 / sr));
    lfsrStep = 1.0 / (2.2 * 33.0e3 * 100.0e-12) / sr;     // the 4070 RC oscillator, ~138 kHz
    rom (0);                                              // build the samples now, not on the audio thread
    reset();
}

void HybridDrums::reset()
{
    for (auto& v : vs) v = V{};
    lfsr = 0x1u;
    lfsrPhase = 0.0;
    noiseNow = 0.0;
}

bool HybridDrums::anyActive() const noexcept
{
    for (const auto& v : vs) if (v.active) return true;
    return false;
}

void HybridDrums::tick() noexcept
{
    // x^32 + x^22 + x^2 + x + 1: a maximal 32-stage register, read as the average over the sample
    lfsrPhase += lfsrStep;
    int n = 0, ones = 0;
    while (lfsrPhase >= 1.0)
    {
        lfsrPhase -= 1.0;
        lfsr = (lfsr >> 1) ^ ((0u - (lfsr & 1u)) & 0x80200003u);
        ones += (int) (lfsr & 1u);
        ++n;
    }
    noiseNow = n == 0 ? ((lfsr & 1u) ? 1.0 : -1.0) : (2.0 * ones / n - 1.0) * std::sqrt ((double) n);
}

//==============================================================================
void HybridDrums::trigger (int v, bool accent, double accentAmount, float gain, const Knobs& kn)
{
    if (v < 0 || v >= numVoices) return;
    auto& s = vs[(size_t) v];
    // ACCENT: the latch's D/A voltage. A normal hit sits at half of what Accent can add on top.
    const double acc = 1.0 + (accent ? 2.0 * juce::jlimit (0.0, 1.0, accentAmount) : 0.0);
    if (v >= ride) { startRom (v, s, accent, accentAmount, kn); s.gain = gain * outScale[v]; return; }

    s = V{};
    s.active = true;
    s.acc = acc;
    s.gain = gain * outScale[v];
    highPass1 (s.hp, 20.0, sr);

    switch (v)
    {
        case kick:
        {
            // VCO (IC12/IC13) reset to the start of its triangle and shaped by Q11 into a sine.
            // Pitch: ENV3 = C9 .33u, charged through D7 / R21 2.2k by the accented trigger (Q1),
            // falls through R57 22k + VR2 TUNE 100k(A): the Tune knob sets how fast the pitch drops.
            s.f[0] = 52.0;
            s.ph[0] = 0.25;
            s.bendDepth = 1.3 * acc;
            s.env[1] = 1.0;
            s.k[1] = perSample (0.33e-6 * (22.0e3 + 100.0e3 * taperA (kn.tune)), sr);
            // Amplitude: ENV1 = C8 .33u through R36 47k + VR5 DECAY 1M(A), into the VCA (Q12).
            s.tauLong = 0.33e-6 * (47.0e3 + 1.0e6 * taperA (kn.decay));
            s.env[0] = 1.0;
            s.k[0] = perSample (s.tauLong, sr);
            // Attack (VR3 500 ohm): the pulse generator (Q8 / Q9, C2 .0033 into R7 100k) plus
            // noise low-passed and gated by ENV2 (C12 .033 / R41 22k).
            s.env[2] = 1.0;
            s.k[2] = perSample (0.033e-6 * 22.0e3 * 2.0, sr);
            s.env[3] = kn.attack;
            lowPass1 (s.b[0], 1.0 / (twoPi * 12.0e3 * 0.0047e-6), sr);
            break;
        }
        case snare:
        {
            // VCO-1 (IC37, C69 .01) and VCO-2 (IC38, C71 .0068): the same circuit, so VCO-2 runs
            // C69/C71 = 1.47x higher. Both restart on the trigger (page 6, a-b). TUNE VR6 10k(B).
            const double tm = std::pow (2.0, (kn.tune - 0.5) * 0.6);
            s.f[0] = 180.0 * tm;
            s.f[1] = s.f[0] * (0.01 / 0.0068);
            s.ph[0] = s.ph[1] = 0.25;
            // IC35 bends both up for ~20 ms (page 6, d), more on accented hits.
            s.bendDepth = 0.12 * acc;
            s.env[1] = 1.0;
            s.k[1] = perSample (0.006, sr);
            // VCA Q50 (VCO-1) follows ENV3: C83 .1u / R291 220k; VCA Q51 (VCO-2) ENV2: C82 .047u / R295 220k.
            s.env[0] = 1.0; s.k[0] = perSample (0.1e-6 * 220.0e3, sr);
            s.env[2] = 1.0; s.k[2] = perSample (0.047e-6 * 220.0e3, sr);
            // Noise: Sallen-Key low-pass on IC40a (R301 = R300 22k, C81 .0033, C84 220p: ~8.5 kHz,
            // Q 1.9), then the Sallen-Key high-pass on IC39a (C76 = C75 .0022, R277 47k, R276 6.8k:
            // ~4 kHz) for the Snappy (VR9) path. TONE (VR7 500k(B)) sets ENV4, the noise decay.
            sallenKeyLow (s.b[0], 22.0e3, 22.0e3, 0.0033e-6, 220.0e-12, sr);
            sallenKeyHigh (s.b[1], 0.0022e-6, 6.8e3, 47.0e3, sr);
            s.tauLong = 0.016 * std::pow (2.0, kn.tone * 2.3);
            s.env[3] = 1.0; s.k[3] = perSample (s.tauLong, sr);
            s.curve = kn.snappy;
            highPass1 (s.hp, 30.0, sr);
            break;
        }
        case lowTom: case midTom: case hiTom:
        {
            // Three VCOs per tom, 47k into an integrator: VCO-1 (triangle and square), VCO-2 (the
            // body, shaped to a sine) and VCO-3 (shaped). f = 1 / C here, 0.033u = 100 Hz.
            struct Parts { double c1, c2, c3, e1, e2, e3; };
            static constexpr Parts parts[]
            {
                { 0.022e-6, 0.033e-6,  0.012e-6,  0.22e-6, 0.68e-6, 0.056e-6 },   // LT: C18 C19 C20; C22 C23 C25
                { 0.016e-6, 0.027e-6,  0.010e-6,  0.15e-6, 0.47e-6, 0.056e-6 },   // MT: C32 C33 C34; C36 C37 C39
                { 0.010e-6, 0.022e-6,  0.0082e-6, 0.15e-6, 0.47e-6, 0.047e-6 },   // HT: C97 C102 C103; C99 C98 C106
            };
            const auto& q = parts[v - lowTom];
            const double tm = std::pow (2.0, (kn.tune - 0.5) * 1.0);   // TUNE VR10 / VR13 / VR16 10k(B)
            const double k = 3.3e-6;
            s.f[0] = k / q.c1 * tm;
            s.f[1] = k / q.c2 * tm;
            s.f[2] = k / q.c3 * tm;
            s.ph[0] = s.ph[1] = s.ph[2] = 0.25;
            // ENV4 (C16 .1u / R61 470k): the pitch falls after the hit, more when accented.
            s.bendDepth = 0.12 * acc;
            s.bend = 1.0;
            s.bendK = perSample (0.1e-6 * 470.0e3, sr);
            // ENV1 (VCO-1) and ENV3 (VCO-3) discharge through 220k; ENV2 (VCO-2) through R111 56k
            // + DECAY 500k(B). The VCAs follow the voltage exponentially, so the sound falls
            // faster than the RC (0.3x, set against page 9's waveforms: LT ~2.5 divisions at 50 ms).
            constexpr double vca = 0.3;
            s.env[0] = 1.0; s.k[0] = perSample (vca * q.e1 * 220.0e3, sr);
            s.env[1] = 1.0; s.k[1] = perSample (vca * q.e2 * (56.0e3 + 500.0e3 * kn.decay), sr);
            s.env[2] = 1.0; s.k[2] = perSample (vca * q.e3 * 220.0e3, sr);
            // Tom noise (Q33): band-passed noise gated by C54 .0047 / R194 100k (production values).
            s.env[3] = 1.0; s.k[3] = perSample (0.0047e-6 * 100.0e3 * 4.0, sr);
            mfbBandPass (s.b[0], 22.0e3, 220.0e3, 22.0e3, 0.0047e-6, sr);
            break;
        }
        case rim:
        {
            // Three multiple-feedback band-passes rung by the ENV pulse (Q63 / Q64):
            //   F1 IC48a: C113 = C112 .01,    R407 470k, R394 2.2k  (~495 Hz)
            //   F2 IC49a: C116 = C115 .027,   R414 330k, R411 2.2k  (~219 Hz)
            //   F3 IC49b: C118 = C117 .0047,  R416 470k, R404 2.2k  (~1.05 kHz)
            auto mfb = [this] (Bq& f, double C, double Rbig, double Rsmall)
            {
                bandPass2 (f, 1.0 / (twoPi * C * std::sqrt (Rbig * Rsmall)), 0.5 * std::sqrt (Rbig / Rsmall), sr);
            };
            mfb (s.b[0], 0.01e-6, 470.0e3, 2.2e3);
            mfb (s.b[1], 0.027e-6, 330.0e3, 2.2e3);
            mfb (s.b[2], 0.0047e-6, 470.0e3, 2.2e3);
            // Summed through R408 / R423 / R415 12k, clipped by D91 / D92, through the VCA (Q65,
            // R417 3.3k production), then the Sallen-Key high-pass on IC50b (C121 = C122 .01,
            // R419 4.7k, R420 220k) and IC50a (C120 220p).
            sallenKeyHigh (s.b[3], 0.01e-6, 4.7e3, 220.0e3, sr);
            lowPass1 (s.lp1, 1.0 / (twoPi * 100.0e3 * 220.0e-12), sr);
            s.env[0] = 1.0; s.k[0] = perSample (0.0025, sr);
            break;
        }
        case clap:
        {
            // Noise into the multiple-feedback band-pass on IC26b (R208 47k in, R207 150k,
            // R209 10k, C42 = C43 .0047: ~960 Hz, Q 2.1), then two VCAs: IC30 (BA662) follows the
            // sawtooth from IC29 (three quick claps), Q37 the reverb envelope (C55 / C57 .47u).
            mfbBandPass (s.b[0], 47.0e3, 150.0e3, 10.0e3, 0.0047e-6, sr);
            highPass1 (s.b[1], 1.0 / (twoPi * 39.0e3 * 0.022e-6), sr);   // C56 .022 / R202 39k
            s.tauLong = 0.024;
            break;
        }
        default: break;
    }
}

void HybridDrums::startRom (int v, V& s, bool accent, double accentAmount, const Knobs& kn)
{
    const bool hat = v == openHat || v == closedHat;
    // The open and closed hat are one circuit: each stops the other.
    if (hat)
    {
        auto& other = vs[(size_t) (v == openHat ? closedHat : openHat)];
        if (other.active && ! other.stopping) { other.stopping = true; other.fadeK = perSample (0.001, sr * over); }
    }

    const double fsO = sr * over;
    s = V{};
    s.active = true;
    s.acc = 1.0 + (accent ? 2.0 * juce::jlimit (0.0, 1.0, accentAmount) : 0.0);
    s.data = rom (hat ? 0 : v == crash ? 1 : 2).data();
    s.fade = 1.0;
    if (hat)
    {
        // Address counters IC70 / IC71 clocked at ~60 kHz / 2 (IC72c-d, IC73), page 5.
        s.start = v == openHat ? 0.0 : 24576.0;
        s.end = v == openHat ? 24576.0 : 32768.0;
        // The original's hat clock is fixed. Tune is an addition (like the usual clock mod): it
        // scales the clock an octave either way, so the hat plays higher or lower and its sample
        // runs shorter or longer; the decay envelope stays as set. 12 o'clock is the original.
        s.inc = 30000.0 * std::pow (2.0, 2.0 * (kn.tune - 0.5)) / fsO;
        // Decay: C135 charged through R451 10k + CH DECAY VR21 100k(B), or R452 100k + OH DECAY
        // VR23 1M(A); its voltage closes the VCA (Q85) through the anti-log pair (Q84).
        const double R = v == openHat ? 100.0e3 + 1.0e6 * taperA (kn.decay) : 10.0e3 + 100.0e3 * kn.decay;
        s.vcK = perSample (4.7e-6 * R, fsO);
        // Out: IC67b, two Sallen-Key low-pass stages (Q80: 5.6k, 5.6k, 2200p, 1200p; Q81: 5.6k,
        // 5.6k, 2700p, 1500p) and C134 .01 / R444 22k (~720 Hz high-pass, production value).
        sallenKeyLow (s.lp1, 5.6e3, 5.6e3, 2200.0e-12, 1200.0e-12, fsO);
        sallenKeyLow (s.lp2, 5.6e3, 5.6e3, 2700.0e-12, 1500.0e-12, fsO);
        highPass1 (s.hp, 1.0 / (twoPi * 22.0e3 * 0.01e-6), sr);
    }
    else
    {
        // Crash / ride: TUNE (VR27 / VR25 10k(B) with 6.8k, C130 / C131 470p) sets the clock;
        // the counters' top bits drive RA11 / RA13 and the anti-log pair (Q70 / Q68), so the
        // decay is a fixed curve over the sample, stretched with the clock.
        s.start = 0.0;
        s.end = 32768.0;
        const double clock = 32000.0 * 11.8e3 / (6.8e3 + 10.0e3 * (1.0 - kn.tune));
        s.inc = clock / fsO;
        s.curve = v == crash ? 3.6 : 5.2;
        // Q75 / Q76 (Q77 / Q78 for the ride): 5.6k, 5.6k, 1200p, 1000p; 5.6k, 5.6k, 2700p, 390p.
        sallenKeyLow (s.lp1, 5.6e3, 5.6e3, 1200.0e-12, 1000.0e-12, fsO);
        sallenKeyLow (s.lp2, 5.6e3, 5.6e3, 2700.0e-12, 390.0e-12, fsO);
        highPass1 (s.hp, 20.0, sr);
    }
    s.addr = s.start;
    // down to the host rate: 4th-order Butterworth at 20 kHz
    lowPass2 (s.dec1, 20000.0, 0.5412, fsO);
    lowPass2 (s.dec2, 20000.0, 1.3066, fsO);
}

//==============================================================================
float HybridDrums::render (int v) noexcept
{
    auto& s = vs[(size_t) v];
    if (! s.active) return 0.0f;
    double y = 0.0;
    switch (v)
    {
        case kick:  y = renderKick (s); break;
        case snare: y = renderSnare (s); break;
        case lowTom: case midTom: case hiTom: y = renderTom (s); break;
        case rim:   y = renderRim (s); break;
        case clap:  y = renderClap (s); break;
        default:    y = renderRom (v, s); break;
    }
    return (float) (y * s.gain);
}

double HybridDrums::renderKick (V& s) noexcept
{
    const double f = s.f[0] * (1.0 + s.bendDepth * s.env[1]);
    s.ph[0] += f / sr;
    const double body = shape (tri (s.ph[0])) * s.env[0];
    // the attack click: the pulse (negative going, ~0.8 ms) and a short burst of noise
    const double pulse = s.t < 0.0008 ? -1.0 : -std::exp (-(s.t - 0.0008) / 0.0003);
    const double nz = s.b[0].process (noiseNow) * s.env[2];
    const double click = s.env[3] * (0.9 * pulse + 0.35 * nz);
    const double y = s.hp.process ((body + click) * s.acc);
    s.env[0] *= s.k[0];
    s.env[1] *= s.k[1];
    s.env[2] *= s.k[2];
    s.t += 1.0 / sr;
    if (s.t > 0.1 && s.t > 10.0 * s.tauLong) s.active = false;
    return y;
}

double HybridDrums::renderSnare (V& s) noexcept
{
    const double bend = 1.0 + s.bendDepth * s.env[1];
    s.ph[0] += s.f[0] * bend / sr;
    s.ph[1] += s.f[1] * bend / sr;
    const double drum = shape (tri (s.ph[0])) * s.env[0] + 0.75 * shape (tri (s.ph[1])) * s.env[2];
    const double lp = s.b[0].process (noiseNow);
    const double hp = s.b[1].process (lp);
    const double nz = s.env[3] * (0.35 * lp + 1.4 * s.curve * hp);
    const double y = s.hp.process ((drum + nz) * s.acc);
    for (int i = 0; i < 4; ++i) s.env[i] *= s.k[i];
    s.t += 1.0 / sr;
    if (s.t > 0.05 && s.env[3] < 1.0e-4 && s.env[0] < 1.0e-4) s.active = false;
    return y;
}

double HybridDrums::renderTom (V& s) noexcept
{
    const double bend = 1.0 + s.bendDepth * s.bend;
    double o[3];
    for (int i = 0; i < 3; ++i)
    {
        const double inc = s.f[i] * bend / sr;
        s.ph[i] += inc;
        o[i] = i == 0 ? 0.5 * (tri (s.ph[i]) + square (s.ph[i] - 0.25, inc)) : shape (tri (s.ph[i]));
    }
    const double nz = s.b[0].process (noiseNow) * s.env[3];
    const double y = s.hp.process ((0.45 * o[0] * s.env[0] + o[1] * s.env[1] + 0.5 * o[2] * s.env[2] + 0.5 * nz) * s.acc);
    for (int i = 0; i < 4; ++i) s.env[i] *= s.k[i];
    s.bend *= s.bendK;
    s.t += 1.0 / sr;
    if (s.t > 0.05 && s.env[1] < 1.0e-4) s.active = false;
    return y;
}

double HybridDrums::renderRim (V& s) noexcept
{
    const double x = (s.t < 0.0002 ? 1.0 : std::exp (-(s.t - 0.0002) / 0.0004)) * s.acc;
    const double r = 4.0 * (s.b[0].process (x) + s.b[1].process (x) + s.b[2].process (x));
    const double clipped = 0.6 * std::tanh (r / 0.6);
    double y = clipped * s.env[0];
    y = s.lp1.process (s.b[3].process (y));
    s.env[0] *= s.k[0];
    s.t += 1.0 / sr;
    if (s.t > 0.06) s.active = false;
    return s.hp.process (y);
}

double HybridDrums::renderClap (V& s) noexcept
{
    constexpr double period = 0.0095;          // the sawtooth: three claps ~10 ms apart
    double env;
    if (s.t < 3.0 * period) env = std::exp (-std::fmod (s.t, period) / 0.0028);
    else                    env = std::exp (-(s.t - 3.0 * period) / s.tauLong);
    const double y = s.b[1].process (s.b[0].process (noiseNow) * env * s.acc);
    s.t += 1.0 / sr;
    if (s.t > 3.0 * period + 12.0 * s.tauLong) s.active = false;
    return s.hp.process (y);
}

double HybridDrums::renderRom (int v, V& s) noexcept
{
    const bool hat = v == openHat || v == closedHat;
    const double span = s.end - s.start;
    double x = 0.0;
    for (int o = 0; o < over; ++o)
    {
        double dac = 0.0;
        if (s.addr < s.end)
        {
            dac = s.data[(int) s.addr] * (1.0 / 32.0);     // RA9 / RA10 / RA12 ladder (6 bits)
            s.addr += s.inc;
            if (s.addr >= s.end) s.tail = (int) (0.01 * sr);
        }
        const double g = hat ? std::exp (-6.9 * s.vc) : std::exp (-s.curve * (s.addr - s.start) / span);
        s.vc += (1.0 - s.vc) * (1.0 - s.vcK);
        if (s.stopping) s.fade *= s.fadeK;
        x = s.dec2.process (s.dec1.process (s.lp2.process (s.lp1.process (dac * g * s.fade))));
    }
    const double y = s.hp.process (x * s.acc);
    if ((s.addr >= s.end && --s.tail <= 0) || s.fade < 1.0e-4) s.active = false;
    return y;
}
