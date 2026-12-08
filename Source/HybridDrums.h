#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <cstdint>
#include <vector>

/** The Drums page's second machine ("Hybrid"): analog drums with digital hi-hats and cymbals.

    A model of the TR-909's voicing board, built from the parts values in its service notes
    (first edition, June 1984): the circuit descriptions on pages 5-6, the voicing board schematic
    on page 11 and the reference waveforms on page 9 (taken at the multi outs, knobs centred).

    - Kick, snare, toms, rim shot and clap are analog: triangle VCOs reset by the trigger and
      rounded into sines, RC envelopes, the shared 32-stage shift-register noise source, and the
      filters worked out from their resistors and capacitors.
    - Hi-hats, crash and ride are 6-bit samples played from ROM by an address counter, through a
      resistor-ladder DAC, an envelope VCA and two Sallen-Key low-pass stages. The manual doesn't
      contain the ROM data, so the four samples here are synthesised once at start-up (metallic
      partials and noise, compressed as the originals were, then cut to 6 bits); everything from
      the address counter on follows the schematic.

    It uses DrumSynth's voice slots so patterns, MIDI notes, stems and the FX bus carry over:
    kick, snare, low / mid / hi tom, rim shot, clap, ride (the cowbell slot), crash (the cymbal
    slot), open hat and closed hat. Audio thread only. */
class HybridDrums
{
public:
    enum Voice { kick, snare, lowTom, midTom, hiTom, rim, clap, ride, crash, openHat, closedHat, numVoices };

    /** Knob positions for one hit, 0..1 (Level is applied by the caller). */
    struct Knobs { double tune = 0.5, decay = 0.5, tone = 0.5, snappy = 0.5, attack = 0.5; };

    void prepare (double sampleRate);
    void reset();

    /** `accentAmount` is the Accent knob (0..1); `gain` scales the hit (level, flams). */
    void trigger (int voice, bool accent, double accentAmount, float gain, const Knobs&);

    /** Advances the shared noise source; call once per sample before render(). */
    void tick() noexcept;
    /** One sample of a voice (0 when it's silent). */
    float render (int voice) noexcept;
    bool isActive (int voice) const noexcept { return vs[(size_t) voice].active; }
    bool anyActive() const noexcept;

    /** Names as shown on the Drums page. */
    static const char* name (int voice) noexcept;

    /** Sample data, for tests: the four ROMs (0 hi-hat, 1 crash, 2 ride) as 6-bit values. */
    static const std::vector<int8_t>& rom (int which);

    // Biquad from an analog prototype (bilinear transform, warped at `warpHz`). Public for tests.
    struct Bq
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void design (double n0, double n1, double n2, double d0, double d1, double d2, double fs, double warpHz) noexcept;
        double process (double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void clear() noexcept { z1 = z2 = 0.0; }
    };

private:
    struct V
    {
        bool active = false;
        double t = 0.0;                        // seconds since the hit
        double acc = 1.0;                      // accent: the ACCENT D/A voltage relative to a normal hit
        double gain = 1.0;
        double ph[3] {}, f[3] {};              // VCO phases and base frequencies
        double env[4] {}, k[4] {};             // envelopes and their per-sample decay
        double bendDepth = 0.0, bendK = 0.0, bend = 0.0;
        double tauLong = 0.0;
        Bq b[4];                               // the voice's filters
        Bq hp;                                 // output coupling
        // ROM voices
        double addr = 0.0, end = 0.0, inc = 0.0, start = 0.0;
        double vc = 0.0, vcK = 0.0, curve = 0.0, fadeK = 1.0, fade = 1.0;
        bool stopping = false;
        int tail = 0;
        Bq lp1, lp2, dec1, dec2;
        const int8_t* data = nullptr;
    };

    double renderKick (V&) noexcept;
    double renderSnare (V&) noexcept;
    double renderTom (V&) noexcept;
    double renderRim (V&) noexcept;
    double renderClap (V&) noexcept;
    double renderRom (int v, V&) noexcept;
    void startRom (int v, V&, bool accent, double accentAmount, const Knobs&);

    double sr = 44100.0;
    int over = 4;                              // the ROM voices run at sr * over
    std::array<V, numVoices> vs;

    // The noise generator (IC31-33): two 4006s in cascade (32 stages) with exclusive-OR feedback,
    // clocked at ~140 kHz by the 4070 oscillator (R185 33k, C47 100p).
    uint32_t lfsr = 0x1u;
    double lfsrPhase = 0.0, lfsrStep = 0.0;
    double noiseNow = 0.0;
};
