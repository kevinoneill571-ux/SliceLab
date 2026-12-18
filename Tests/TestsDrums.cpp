#include "TestCommon.h"

// Hi-hat decays, the drum machine and the sequencer
void testDrums()
{
    std::cout << "Hi-hat decay controls\n";
    {
        SliceLabProcessor p;
        constexpr double rate = 48000.0;
        auto renderHat = [&] (int voice)
        {
            // Use a fresh circuit so the free-running filter state matches across hits.
            DrumSynth drums;
            drums.attach (p.apvts);
            drums.prepare (rate);
            std::vector<float> left ((size_t) (rate * 0.12)), right (left.size());
            drums.trigger (voice, false);
            drums.render (left.data(), right.data(), (int) left.size());
            return left;
        };
        auto tailLevel = [] (const std::vector<float>& samples)
        {
            double squares = 0.0;
            for (size_t i = (size_t) (rate * 0.012); i < (size_t) (rate * 0.075); ++i)
                squares += samples[i] * samples[i];
            return std::sqrt (squares);
        };
        for (const bool hybrid : { false, true })
        {
            const auto machine = std::string (hybrid ? "Hybrid " : "Analog ");
            p.apvts.getParameter ("drum_hybrid")->setValueNotifyingHost (hybrid ? 1.0f : 0.0f);
            p.viewMode = SliceLabProcessor::kDrumPage;
            std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
            auto countVisibleDecay = [] (auto&& self, juce::Component& parent) -> int
            {
                int count = 0;
                for (auto* child : parent.getChildren())
                {
                    if (! child->isVisible()) continue;
                    if (auto* knob = dynamic_cast<ParamKnob*> (child);
                        knob && knob->getTooltip().startsWith ("Hi-hat decay:")) ++count;
                    count += self (self, *child);
                }
                return count;
            };
            CHECK (countVisibleDecay (countVisibleDecay, *editor) == 2, machine + "shows both hat Decay knobs");
            for (const int voice : { DrumSynth::openHat, DrumSynth::closedHat })
            {
                const int other = voice == DrumSynth::openHat ? DrumSynth::closedHat : DrumSynth::openHat;
                auto* decay = p.apvts.getParameter (DrumSynth::hatDecayParamId (voice, hybrid));
                const auto label = machine + DrumSynth::voiceName (voice).toStdString();
                CHECK (decay != nullptr && juce::approximatelyEqual (decay->getValue(), 1.0f), label + " defaults to 100%");
                if (decay == nullptr) continue;
                const auto full = renderHat (voice);
                const auto otherFull = renderHat (other);
                decay->setValueNotifyingHost (0.5f);
                const auto middle = renderHat (voice);
                decay->setValueNotifyingHost (0.0f);
                const auto shortHit = renderHat (voice);
                const auto attackEnd = shortHit.begin() + (int) (rate * 0.002);
                CHECK (std::equal (shortHit.begin(), attackEnd, full.begin())
                       && tailLevel (shortHit) < 0.07 * tailLevel (full)
                       && tailLevel (shortHit) < tailLevel (middle)
                       && tailLevel (middle) < tailLevel (full),
                       label + " retains the attack and shortens the tail");
                CHECK (renderHat (other) == otherFull, label + " decay leaves the other hat alone");
                decay->setValueNotifyingHost (1.0f);
                CHECK (renderHat (voice) == full, label + " returns to the original sound at 100%");
            }
        }
    }

    std::cout << "Drums and sequencer\n";
    {
        struct TestHead : juce::AudioPlayHead
        {
            double ppq = 0.0, bpm = 120.0;
            bool playing = true;
            juce::Optional<PositionInfo> getPosition() const override
            {
                PositionInfo i;
                i.setBpm (bpm);
                i.setPpqPosition (ppq);
                i.setIsPlaying (playing);
                return i;
            }
        };
        auto setParam = [] (SliceLabProcessor& p, const juce::String& id, float v)
        {
            auto* param = p.apvts.getParameter (id);
            param->setValueNotifyingHost (param->convertTo0to1 (v));
        };
        auto fresh = [] (SliceLabProcessor& p)
        {
            p.setPlayConfigDetails (0, 2, SR, 512);
            auto layout = p.getBusesLayout();
            layout.inputBuses.getReference (0) = juce::AudioChannelSet::disabled();
            layout.inputBuses.getReference (1) = juce::AudioChannelSet::disabled();
            p.setBusesLayout (layout);
            p.prepareToPlay (SR, 512);
        };
        // runs blocks; head (if any) advances with the audio
        auto run = [] (SliceLabProcessor& p, int blocks, std::function<void (int, juce::MidiBuffer&)> events, TestHead* head = nullptr)
        {
            juce::AudioBuffer<float> out (2, 512), all (2, 512 * blocks);
            for (int k = 0; k < blocks; ++k)
            {
                out.clear();
                juce::MidiBuffer m;
                if (events) events (k, m);
                p.processBlock (out, m);
                if (head != nullptr && head->playing) head->ppq += 512.0 / SR * head->bpm / 60.0;
                for (int c = 0; c < 2; ++c) all.copyFrom (c, k * 512, out, c, 0, 512);
            }
            return all;
        };
        auto firstSound = [] (const juce::AudioBuffer<float>& b, int from = 0)
        {
            for (int i = from; i < b.getNumSamples(); ++i)
                if (std::abs (b.getSample (0, i)) > 1.0e-3f) return i;
            return -1;
        };
        auto hitsOf = [] (SliceLabProcessor& p, int v) { return (int) p.getDrumHitCount (v); };
        auto clearPattern = [] (SliceLabProcessor& p)
        {
            p.editSequencer ([] (seq::Sequencer& s) { for (auto& l : s.pattern().lanes) l.clear(); });
        };
        auto setStep = [] (SliceLabProcessor& p, int lane, int step, std::function<void (seq::Step&)> fn = nullptr)
        {
            p.editSequencer ([=] (seq::Sequencer& s)
            {
                auto& st = s.pattern().lanes[(size_t) lane].steps[(size_t) step];
                st.on = true;
                if (fn) fn (st);
            });
        };
        constexpr int bdLane = 1, sdLane = 2, accentLane = 0;   // default lanes: Accent, then BD, SD ...
        const int stepLen = (int) std::lround (0.25 * 60.0 / 120.0 * SR);   // a 1/16 at 120 BPM

        // The voices against the TR-808 service manual's voice checking table (p.14): pitch,
        // decay (to 1/10 of the peak, as the manual measures it) and normal / accent heights.
        {
            SliceLabProcessor p;
            DrumSynth ds;
            ds.attach (p.apvts);
            constexpr double fs = 48000.0;
            ds.prepare (fs);
            auto play = [&] (int v, bool accent, double seconds)
            {
                ds.reset();
                const int n = (int) (seconds * fs);
                std::vector<float> l ((size_t) n), r ((size_t) n);
                ds.trigger (v, accent);
                ds.render (l.data(), r.data(), n);
                return l;
            };
            auto peakOf = [] (const std::vector<float>& x) { float m = 0; for (auto s : x) m = std::max (m, std::abs (s)); return m; };
            auto decayOf = [&] (const std::vector<float>& x)   // from the loudest moment until the level (peak over 25 ms) last reaches 1/10 of it
            {
                const size_t w = (size_t) (0.025 * fs), hop = (size_t) (0.001 * fs);
                std::vector<float> env;
                for (size_t i = 0; i + w <= x.size(); i += hop)
                {
                    float e = 0.0f;
                    for (size_t j = i; j < i + w; ++j) e = std::max (e, std::abs (x[j]));
                    env.push_back (e);
                }
                size_t at = 0;
                for (size_t i = 0; i < env.size(); ++i) if (env[i] > env[at]) at = i;
                size_t last = at;
                for (size_t i = at; i < env.size(); ++i) if (env[i] >= 0.1f * env[at]) last = i;
                return (double) (last - at) * (double) hop / fs;
            };
            auto pitchOf = [&] (const std::vector<float>& x, double from, double to, double lo, double hi)
            {
                const int a = (int) (from * fs), b = std::min ((int) x.size(), (int) (to * fs));
                double best = 0.0, bestF = 0.0;
                for (double f = lo; f < hi; f *= 1.002)
                {
                    const double w = juce::MathConstants<double>::twoPi * f / fs;
                    double cr = 1, ci = 0, re = 0, im = 0;
                    const double rr = std::cos (w), ri = std::sin (w);
                    for (int i = a; i < b; ++i)
                    {
                        const double win = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (i - a) / (b - a));
                        re += x[(size_t) i] * win * cr; im += x[(size_t) i] * win * ci;
                        const double t = cr * rr - ci * ri; ci = cr * ri + ci * rr; cr = t;
                    }
                    if (re * re + im * im > best) { best = re * re + im * im; bestF = f; }
                }
                return bestF;
            };
            auto setP = [&] (const juce::String& id, float v) { auto* q = p.apvts.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };

            // Hats: Tune (an addition) raises the pitch; zero crossings per second over the first 40 ms
            {
                auto zcr = [&] (const std::vector<float>& x)
                {
                    int z = 0;
                    for (size_t i = 1; i < (size_t) (0.04 * fs); ++i) if ((x[i - 1] < 0) != (x[i] < 0)) ++z;
                    return z / 0.04;
                };
                if (auto dump = juce::SystemStats::getEnvironmentVariable ("SLICELAB_HATDUMP", {}); dump.isNotEmpty())
                    for (int v : { (int) DrumSynth::openHat, (int) DrumSynth::closedHat })
                    {
                        DrumSynth fresh;
                        fresh.attach (p.apvts);
                        fresh.prepare (fs);
                        std::vector<float> l ((size_t) (0.5 * fs)), r (l.size());
                        fresh.trigger (v, false);
                        fresh.render (l.data(), r.data(), (int) l.size());
                        juce::File (dump + "_" + DrumSynth::voiceId (v)).replaceWithData (l.data(), l.size() * sizeof (float));
                    }
                for (int v : { (int) DrumSynth::openHat, (int) DrumSynth::closedHat })
                {
                    const juce::String id = "drum_" + DrumSynth::voiceId (v) + "_tune";
                    CHECK (p.apvts.getParameter (id) != nullptr, "hats have a Tune knob");
                    if (p.apvts.getParameter (id) == nullptr) continue;
                    setP (id, 0.0f);
                    const double lo = zcr (play (v, false, 0.1));
                    setP (id, 50.0f);
                    const double mid = zcr (play (v, false, 0.1));
                    setP (id, 100.0f);
                    const double hi = zcr (play (v, false, 0.1));
                    setP (id, 50.0f);
                    CHECK (lo < 0.85 * mid && mid < 0.85 * hi, DrumSynth::voiceName (v, false).toStdString() + ": Tune raises the pitch ("
                           + std::to_string ((int) lo) + " / " + std::to_string ((int) mid) + " / " + std::to_string ((int) hi) + " crossings/s)");
                }
            }

            // The manual's figures (mid settings; pitch 0 = not listed). The snare is built with the
            // production parts the schematic marks as changed; the table's 238 / 476 Hz are the early
            // parts, so it's checked at the production pitch (173 Hz) instead. The rim shot lists
            // 1667 and 455 Hz: the louder one here is the 455.
            struct Row { const char* name; int v; bool alt; double pitch, decayMs, vpp, vppAccent, fLo, fHi, from, to; };
            const Row rows[]
            {
                { "BD", DrumSynth::kick,      false, 56,   300, 3.5, 10, 30, 200, 0.03, 0.15 },
                { "SD", DrumSynth::snare,     false, 173,  60,  3.0, 10, 100, 600, 0.005, 0.06 },
                { "LT", DrumSynth::lowTom,    false, 90,   200, 3.5, 12, 50, 300, 0.01, 0.15 },
                { "LC", DrumSynth::lowTom,    true,  185,  180, 3.5, 12, 80, 400, 0.01, 0.15 },
                { "MT", DrumSynth::midTom,    false, 135,  130, 3.0, 11, 60, 400, 0.01, 0.12 },
                { "MC", DrumSynth::midTom,    true,  280,  100, 3.0, 10, 100, 600, 0.01, 0.1 },
                { "HT", DrumSynth::hiTom,     false, 185,  100, 3.5, 12, 80, 500, 0.01, 0.1 },
                { "HC", DrumSynth::hiTom,     true,  400,  80,  3.5, 12, 150, 900, 0.005, 0.08 },
                { "RS", DrumSynth::rim,       false, 455,  10,  3.0, 10, 200, 4000, 0.0005, 0.008 },
                { "CL", DrumSynth::rim,       true,  2500, 25,  2.5, 8,  1000, 5000, 0.001, 0.03 },
                { "CP", DrumSynth::clap,      false, 0,    100, 2.0, 6,  0, 0, 0, 0 },
                { "MA", DrumSynth::clap,      true,  0,    30,  3.0, 5,  0, 0, 0, 0 },
                { "CB", DrumSynth::cowbell,   false, 800,  50,  3.5, 12, 300, 1500, 0.005, 0.06 },
                { "CY", DrumSynth::cymbal,    false, 0,    800, 3.5, 7,  0, 0, 0, 0 },
                { "OH", DrumSynth::openHat,   false, 0,    450, 3.5, 7,  0, 0, 0, 0 },
                { "CH", DrumSynth::closedHat, false, 0,    50,  3.0, 6,  0, 0, 0, 0 },
            };
            std::ostringstream rep;
            rep.setf (std::ios::fixed);
            bool pitchOk = true, decayOk = true, levelOk = true, accentOk = true;
            setP ("drum_accent", 100.0f);
            setP ("drum_cy_decay", 50.0f);
            setP ("drum_oh_decay", 50.0f);
            const double bdPeak = peakOf (play (DrumSynth::kick, false, 1.0));   // 3.5 Vpp in the table
            for (const auto& r : rows)
            {
                if (DrumSynth::hasAltSound (r.v)) setP ("drum_" + DrumSynth::voiceId (r.v) + "_alt", r.alt ? 1.0f : 0.0f);
                const auto n = play (r.v, false, 2.5), a = play (r.v, true, 2.5);
                // noise voices vary hit to hit: level from the average of a few
                double peak = 0.0, peakAccent = 0.0;
                for (int k = 0; k < 8; ++k) peak += peakOf (play (r.v, false, 0.5)) / 8.0;
                for (int k = 0; k < 8; ++k) peakAccent += peakOf (play (r.v, true, 0.5)) / 8.0;
                const double accentX = peakAccent / std::max (1.0e-9, peak), decay = 1000.0 * decayOf (n);
                const double pitch = r.pitch > 0 ? pitchOf (n, r.from, r.to, r.fLo, r.fHi) : 0.0;
                rep << "    " << r.name << std::setprecision (0) << "  pitch " << pitch << " Hz (" << r.pitch << ")  decay " << decay << " ms (" << r.decayMs
                    << ")  level " << std::setprecision (3) << peak / bdPeak * 3.5 << std::setprecision (2) << " Vpp (" << r.vpp << ")  accent x" << accentX << " (" << r.vppAccent / r.vpp << ")\n";
                pitchOk = pitchOk && (r.pitch == 0 || std::abs (pitch / r.pitch - 1.0) < 0.08 || (r.v == DrumSynth::kick && pitch > 45.0 && pitch < 58.0));
                decayOk = decayOk && std::abs (decay / r.decayMs - 1.0) < 0.3;
                // (noise voices vary from hit to hit: 10%)
                levelOk = levelOk && std::abs (peak / bdPeak * 3.5 / r.vpp - 1.0) < (r.v == DrumSynth::clap ? 0.1 : 0.05);
                accentOk = accentOk && std::abs (accentX / (r.vppAccent / r.vpp) - 1.0) < 0.3;
                if (DrumSynth::hasAltSound (r.v)) setP ("drum_" + DrumSynth::voiceId (r.v) + "_alt", 0.0f);
            }
            setP ("drum_accent", 50.0f);
            // the three decay knobs: short / mid / long
            auto knobOk = [&] (const char* id, int v, std::array<double, 3> want)
            {
                bool ok = true;
                rep << "    " << id << " decay";
                for (int k = 0; k < 3; ++k)
                {
                    setP (juce::String ("drum_") + id + "_decay", 50.0f * (float) k);
                    const double d = 1000.0 * decayOf (play (v, false, 4.0));
                    rep << "  " << d << " ms (" << want[(size_t) k] << ")";
                    ok = ok && std::abs (d / want[(size_t) k] - 1.0) < 0.2;
                }
                rep << "\n";
                return ok;
            };
            const bool knobs = knobOk ("bd", DrumSynth::kick, { 50, 300, 800 }) && knobOk ("cy", DrumSynth::cymbal, { 350, 800, 1200 })
                               && knobOk ("oh", DrumSynth::openHat, { 90, 450, 600 });
            setP ("drum_bd_decay", 50.0f);
            setP ("drum_cy_decay", 40.0f);
            setP ("drum_oh_decay", 40.0f);
            std::cout << "  voice table (model, manual in brackets):\n" << rep.str();
            CHECK (pitchOk, "every voice's pitch is within 8% of the manual's (the kick: between its circuit's 49.5 Hz and the table's 56)");
            CHECK (decayOk && knobs, "every voice decays as the manual says (within 30%; the decay knobs' ends and middle within 20%)");
            CHECK (levelOk, "every voice's level matches the manual's heights");
            CHECK (accentOk, "accent at max makes each voice as much louder as the manual says (within 30%)");

            // the same at other sample rates: every voice stays finite and close to its level at 48 kHz
            {
                // the noisy voices (snare, clap, hats) vary from hit to hit, so each is the sum of 24 hits
                constexpr int takes = 24;
                std::array<double, DrumSynth::numVoices> ref {};
                for (int v = 0; v < DrumSynth::numVoices; ++v) { double pk = 0; for (int k = 0; k < takes; ++k) pk += peakOf (play (v, false, 0.4)); ref[(size_t) v] = pk; }
                bool sane = true;
                std::string bad;
                for (double rate : { 44100.0, 96000.0, 192000.0 })
                {
                    DrumSynth other;
                    other.attach (p.apvts);
                    other.prepare (rate);
                    for (int v = 0; v < DrumSynth::numVoices; ++v)
                    {
                        double total = 0;
                        for (int k = 0; k < takes; ++k)
                        {
                            other.reset();
                            const int n = (int) (0.4 * rate);
                            std::vector<float> l ((size_t) n), r ((size_t) n);
                            other.trigger (v, false);
                            other.render (l.data(), r.data(), n);
                            float m = 0;
                            for (auto x : l) { if (! std::isfinite (x)) sane = false; m = std::max (m, std::abs (x)); }
                            total += m;
                        }
                        const double db = 20.0 * std::log10 (total / ref[(size_t) v]);
                        if (std::abs (db) > 1.5) { sane = false; bad += " " + DrumSynth::voiceId (v).toStdString() + "@" + std::to_string ((int) rate) + " " + std::to_string (db) + "dB"; }
                    }
                }
                CHECK (sane, "the voices sound the same at 44.1, 96 and 192 kHz (within 1.5 dB)" + bad);
            }

            // light on the CPU: every voice on every 1/16 at 120 BPM, 10 seconds at 48 kHz
            {
                ds.reset();
                std::vector<float> l (512), r (512);
                const auto start = juce::Time::getMillisecondCounterHiRes();
                const int blocks = (int) (10.0 * fs / 512.0), every = (int) (0.125 * fs / 512.0);
                for (int k = 0; k < blocks; ++k)
                {
                    if (k % every == 0) for (int v = 0; v < DrumSynth::numVoices; ++v) ds.trigger (v, (k / every) % 4 == 0);
                    std::fill (l.begin(), l.end(), 0.0f);
                    ds.render (l.data(), r.data(), 512);
                }
                const double ms = juce::Time::getMillisecondCounterHiRes() - start;
                CHECK (ms < 500.0, "all 11 voices playing take " + std::to_string (ms / 100.0) + "% of one core");
            }

            // the kick's pitch: up more than an octave for the first ~6 ms on a loud hit, settling
            // just under 50 Hz, a touch higher early on (the sigh)
            setP ("drum_accent", 100.0f);
            const auto loud = play (DrumSynth::kick, true, 1.0);
            setP ("drum_accent", 50.0f);
            const double attack = pitchOf (loud, 0.0, 0.006, 40, 400), early = pitchOf (loud, 0.01, 0.06, 30, 150), late = pitchOf (loud, 0.2, 0.4, 30, 150);
            CHECK (attack > 1.8 * late && early >= late && late > 45.0 && late < 56.0,
                   "the kick jumps up on the attack and sighs down (" + std::to_string (attack) + " / " + std::to_string (early) + " / " + std::to_string (late) + " Hz)");
        }

        {
            constexpr int noteOffset = 173;
            struct Result { int kickHits; int snareHits; int onset; float peak; };
            const auto playNote = [&] (int channel, int note, juce::uint8 velocity)
            {
                SliceLabProcessor p;
                fresh (p);
                p.drumChannel.store (4);
                const auto audio = run (p, 20, [&] (int block, juce::MidiBuffer& midi)
                {
                    if (block == 0)
                        midi.addEvent (juce::MidiMessage::noteOn (channel, note, velocity), noteOffset);
                });
                return Result { hitsOf (p, DrumSynth::kick), hitsOf (p, DrumSynth::snare),
                                firstSound (audio), audio.getMagnitude (0, 0, audio.getNumSamples()) };
            };

            const auto rejected = playNote (1, 36, 100);
            const auto normal = playNote (4, 36, 100);
            const auto snare = playNote (4, 40, 100);
            const auto accented = playNote (4, 36, 127);
            CHECK (rejected.kickHits == 0 && rejected.snareHits == 0 && rejected.peak <= 0.0f,
                   "a kick on the wrong MIDI channel leaves the drum engine silent");
            CHECK (normal.kickHits == 1 && normal.snareHits == 0 && normal.onset == noteOffset,
                   "an accepted MIDI note starts exactly one kick at its host sample offset");
            CHECK (snare.kickHits == 0 && snare.snareHits == 1 && snare.onset >= noteOffset,
                   "the snare control hits its own voice");
            CHECK (accented.kickHits == 1 && accented.snareHits == 0 && accented.onset == noteOffset
                       && accented.peak > normal.peak * 1.5f,
                   "an accented kick preserves its sample offset and increases peak level");
        }

        {
            SliceLabProcessor p;
            fresh (p);
            CHECK (p.drumChannel.load() == 10 && p.apvts.getParameter ("drum_bd_decay") != nullptr && p.apvts.getParameter ("drum_flt_cutoff") != nullptr,
                   "drum parameters exist; drums listen on MIDI ch 10");
            const auto silent = run (p, 10, nullptr);
            CHECK (silent.getMagnitude (0, 0, silent.getNumSamples()) == 0.0f, "drums are silent until hit");

            bool allSane = true;
            juce::String report;
            for (int v = 0; v < DrumSynth::numVoices; ++v)
            {
                const auto out = run (p, 400, [v] (int k, juce::MidiBuffer& m)
                {
                    if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, DrumSynth::midiNote (v), (juce::uint8) 100), 0);
                });
                const float peak = out.getMagnitude (0, 0, 40 * 512);
                const float tail = out.getMagnitude (0, 350 * 512, 50 * 512);
                report << DrumSynth::voiceId (v) << " " << juce::String (peak, 2) << "  ";
                allSane = allSane && peak > 0.05f && peak < 2.5f && tail < 1.0e-3f;
            }
            CHECK (allSane, "every voice plays from its drum-map note on ch 10 and dies away (" + report.toStdString() + ")");

            {
                SliceLabProcessor gm;
                fresh (gm);
                setParam (gm, "drum_hybrid", 1.0f);
                auto playNotes = [&] (std::initializer_list<int> notes)
                {
                    return run (gm, 1, [&] (int, juce::MidiBuffer& midi)
                    {
                        for (int note : notes)
                            midi.addEvent (juce::MidiMessage::noteOn (10, note, (juce::uint8) 100), 32);
                    });
                };
                playNotes ({ 38, 49, 51 });
                CHECK (hitsOf (gm, DrumSynth::snare) == 0 && hitsOf (gm, DrumSynth::cowbell) == 0
                       && hitsOf (gm, DrumSynth::cymbal) == 1, "Hybrid defaults to the existing MIDI map");
                setParam (gm, "drum_gm_midi_map", 1.0f);
                const auto mapped = playNotes ({ 38, 45, 49, 51 });
                CHECK (hitsOf (gm, DrumSynth::snare) == 1 && hitsOf (gm, DrumSynth::lowTom) == 1
                       && hitsOf (gm, DrumSynth::cowbell) == 1 && hitsOf (gm, DrumSynth::cymbal) == 2
                       && mapped.getMagnitude (0, 32, 480) > 0.05f,
                       "the GM MIDI map routes snare, low tom, crash, and ride to Hybrid audio");
                setParam (gm, "drum_hybrid", 0.0f);
                playNotes ({ 38, 40, 56 });
                CHECK (hitsOf (gm, DrumSynth::snare) == 2 && hitsOf (gm, DrumSynth::cowbell) == 2,
                       "Analog uses the existing MIDI map even when the GM map is selected");
            }

            const auto quiet = run (p, 20, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), 0); });
            run (p, 300, nullptr);
            const auto loud = run (p, 20, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127), 0); });
            run (p, 300, nullptr);
            const float ratio = loud.getRMSLevel (0, 0, 20 * 512) / quiet.getRMSLevel (0, 0, 20 * 512);
            // accent makes the trigger pulse taller (4 V -> 9 V at the default Accent), as on the hardware
            CHECK (ratio > 1.8f && ratio < 3.0f, "velocity 110+ is an accented hit (" + std::to_string (ratio) + "x)");

            // every Tone knob makes an audible difference: brightness (how fast the wave moves) changes a lot
            {
                auto brightness = [&] (int v, float tone)
                {
                    setParam (p, "drum_" + DrumSynth::voiceId (v) + "_tone", tone);
                    const auto o = run (p, 3, [v] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, DrumSynth::midiNote (v), (juce::uint8) 100), 0); });
                    run (p, 400, nullptr);
                    // what each Tone does, as on the hardware: the kick's low-pass (share above 1 kHz), the
                    // snare's upper drum (share around 336 Hz), the cymbal's sizzle (share around 10 kHz);
                    // on the hats (no Tone on the original) it moves the filters (share above 12 kHz)
                    juce::IIRFilter hp;
                    hp.setCoefficients (v == DrumSynth::snare    ? juce::IIRCoefficients::makeBandPass (SR, 336.0, 4.0)
                                      : v == DrumSynth::cymbal   ? juce::IIRCoefficients::makeBandPass (SR, 10000.0, 8.0)
                                      : v >= DrumSynth::openHat  ? juce::IIRCoefficients::makeHighPass (SR, 12000.0)
                                                                 : juce::IIRCoefficients::makeHighPass (SR, 1000.0));
                    // the cymbal's sizzle is measured against its main ring (around 7 kHz) rather than the whole
                    juce::IIRFilter ref;
                    ref.setCoefficients (juce::IIRCoefficients::makeBandPass (SR, 7000.0, 8.0));
                    double high = 0.0, sum = 0.0;
                    for (int i = 0; i < o.getNumSamples(); ++i)
                    {
                        const double x = o.getSample (0, i), h = hp.processSingleSampleRaw ((float) x);
                        const double r = v == DrumSynth::cymbal ? (double) ref.processSingleSampleRaw ((float) x) : x;
                        high += h * h;
                        sum += r * r;
                    }
                    setParam (p, "drum_" + DrumSynth::voiceId (v) + "_tone", 50.0f);
                    return high / juce::jmax (1.0e-12, sum);
                };
                juce::String report;
                bool allClear = true;
                for (int v : { (int) DrumSynth::kick, (int) DrumSynth::snare, (int) DrumSynth::cymbal, (int) DrumSynth::openHat, (int) DrumSynth::closedHat })
                {
                    const double dark = brightness (v, 0.0f), bright = brightness (v, 100.0f);
                    const double db = 10.0 * std::log10 (bright / juce::jmax (1.0e-12, dark));
                    report << DrumSynth::voiceId (v) << " +" << juce::String (db, 1) << " dB (" << juce::String (100.0 * dark, 1)
                           << "% -> " << juce::String (100.0 * bright, 1) << "%)  ";
                    // at least 6 dB more top end (the cymbal: 3 dB more sizzle; on the circuit its Tone
                    // mostly trades the sizzle path against the longer-ringing ones)
                    allClear = allClear && db > (v == DrumSynth::cymbal ? 3.0 : 6.0);
                }
                CHECK (allClear, "every Tone knob changes the sound clearly (" + report.toStdString() + ")");
            }

            // closed hat cuts the open hat
            const auto openAlone = run (p, 40, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 46, (juce::uint8) 100), 0); });
            run (p, 300, nullptr);
            const auto choked = run (p, 40, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 46, (juce::uint8) 100), 0);
                if (k == 5) m.addEvent (juce::MidiMessage::noteOn (10, 42, (juce::uint8) 100), 0);
            });
            run (p, 300, nullptr);
            CHECK (choked.getRMSLevel (0, 20 * 512, 20 * 512) < 0.2f * openAlone.getRMSLevel (0, 20 * 512, 20 * 512),
                   "the closed hat chokes the open hat");

            // A closed hat can also interrupt the open hat while its trigger gate is high.
            auto openStem = [&] (bool withChoke)
            {
                SliceLabProcessor hats;
                fresh (hats);
                hats.drumChannel.store (4);
                hats.setStemTap (true, 512);
                run (hats, 1, [=] (int, juce::MidiBuffer& m)
                {
                    m.addEvent (juce::MidiMessage::noteOn (4, 46, (juce::uint8) 100), 0);
                    if (withChoke)
                        m.addEvent (juce::MidiMessage::noteOn (4, 42, (juce::uint8) 100), 25);
                });
                juce::AudioBuffer<float> stem (1, 512);
                stem.copyFrom (0, 0, hats.getStemBlock(),
                               2 * (SliceLabProcessor::stemDrumVoice0 + DrumSynth::openHat), 0, 512);
                return stem;
            };
            const auto ringingHat = openStem (false);
            const auto interruptedHat = openStem (true);
            CHECK (std::equal (ringingHat.getReadPointer (0), ringingHat.getReadPointer (0) + 25,
                               interruptedHat.getReadPointer (0))
                   && interruptedHat.getRMSLevel (0, 25, 19) < 0.95f * ringingHat.getRMSLevel (0, 25, 19)
                   && interruptedHat.getRMSLevel (0, 250, 262) < 0.05f * ringingHat.getRMSLevel (0, 250, 262),
                   "closed-hat MIDI starts choking the open stem before the open trigger gate falls");

            // alt sounds
            setParam (p, "drum_lt_alt", 1.0f);
            CHECK (p.isDrumAlt (DrumSynth::lowTom) && DrumSynth::voiceName (DrumSynth::lowTom, true) == "Low conga"
                   && ! DrumSynth::hasAltSound (DrumSynth::kick), "toms switch to congas");
            const auto conga = run (p, 100, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 45, (juce::uint8) 100), 0); });
            CHECK (conga.getMagnitude (0, 0, 20 * 512) > 0.05f && conga.getMagnitude (0, 60 * 512, 40 * 512) < 1.0e-3f, "the conga is short");

            // FX bus: a sent hat through a low-pass at 300 Hz is much quieter; unsent it's not filtered
            auto hatPeak = [&] ()
            {
                const auto o = run (p, 20, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 42, (juce::uint8) 100), 0); });
                run (p, 100, nullptr);
                return o.getRMSLevel (0, 0, o.getNumSamples());
            };
            const float dry = hatPeak();
            setParam (p, "drum_flt_on", 1.0f);
            setParam (p, "drum_flt_cutoff", 300.0f);
            const float notSent = hatPeak();
            setParam (p, "drum_ch_send", 1.0f);
            run (p, 200, nullptr);   // let the cutoff glide down
            const float sent = hatPeak();
            CHECK (std::abs (notSent - dry) < 0.15f * dry && sent < 0.2f * dry, "Send puts a voice through the FX filter; others go straight out (" + std::to_string (dry) + " " + std::to_string (notSent) + " " + std::to_string (sent) + ")");
            setParam (p, "drum_wd_attack", 100.0f);
            setParam (p, "drum_wd_sustain", -100.0f);
            setParam (p, "drum_flt_on", 0.0f);
            setParam (p, "drum_sd_send", 1.0f);
            const auto shaped = run (p, 40, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (10, 40, (juce::uint8) 100), 0); });
            bool finite = true;
            for (int i = 0; i < shaped.getNumSamples(); ++i) finite = finite && std::isfinite (shaped.getSample (0, i));
            CHECK (finite && shaped.getMagnitude (0, 0, shaped.getNumSamples()) < 10.0f, "the Wave Designer at its extremes stays sane");
        }

        // page routing
        {
            SliceLabProcessor p;
            fresh (p);
            const int root = p.getRootNote();
            const auto onEdit = run (p, 10, [root] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, root + 1, 1.0f), 0); });
            p.viewMode = SliceLabProcessor::kDrumPage;
            const int before = hitsOf (p, DrumSynth::snare);
            const auto onDrums = run (p, 10, [root] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, root + 1, 1.0f), 0); });
            CHECK (onEdit.getMagnitude (0, 0, onEdit.getNumSamples()) == 0.0f && hitsOf (p, DrumSynth::snare) == before + 1
                   && onDrums.getMagnitude (0, 0, onDrums.getNumSamples()) > 0.05f, "on the Drums page pad 2 plays the snare");
            p.drumUiHit (DrumSynth::cowbell);
            run (p, 2, nullptr);
            CHECK (hitsOf (p, DrumSynth::cowbell) == 1, "clicking a voice on the page plays it");
        }

        // sequencer, its own Play (Live stopped)
        {
            SliceLabProcessor p;
            fresh (p);
            clearPattern (p);
            for (int s : { 0, 4, 8, 12 }) setStep (p, bdLane, s);
            run (p, 4, nullptr);
            CHECK (hitsOf (p, DrumSynth::kick) == 0 && ! p.getSequencer().isRunning(), "the sequencer waits for Play");
            p.getSequencerUnlocked().setInternalPlay (true);
            const auto out = run (p, (int) std::ceil (16.0 * stepLen / 512.0) - 1, nullptr);
            CHECK (hitsOf (p, DrumSynth::kick) == 4 && firstSound (out) == 0, "Play runs a bar of four kicks from step 1");
            p.getSequencerUnlocked().setInternalPlay (false);
            run (p, 40, nullptr);
            const int afterStop = hitsOf (p, DrumSynth::kick);
            run (p, 200, nullptr);
            CHECK (hitsOf (p, DrumSynth::kick) == afterStop, "Stop stops it");
        }

        // synced to Live, swing, repeat, flam, probability, accent, polymeter, mute / solo
        {
            SliceLabProcessor p;
            fresh (p);
            TestHead head;
            p.setPlayHead (&head);
            clearPattern (p);
            setStep (p, sdLane, 1);
            head.ppq = 0.0;
            auto out = run (p, 30, nullptr, &head);
            CHECK (std::abs (firstSound (out) - stepLen) <= 1, "steps lock to Live's song position (step 2 at " + std::to_string (firstSound (out)) + ")");

            p.getSequencerUnlocked().pattern().swing = 75;
            head.ppq = 0.0;
            run (p, 100, nullptr);   // (from where it was) let the snare die
            head.ppq = 0.0;
            out = run (p, 30, nullptr, &head);
            CHECK (std::abs (firstSound (out) - (int) (stepLen * 1.5)) <= 2, "swing 75% pushes the off-beat step half a step late");

            // a recorded (played) hit swings too, after Quantize: played a little early on step 2
            // it snaps to step 2, then swing moves it
            clearPattern (p);
            p.editSequencer ([] (seq::Sequencer& s)
            {
                auto& lane = s.pattern().lanes[(size_t) sdLane];
                lane.steps[0].on = true;
                lane.addHit ({ 0, 0.9, 0.0, 1.0f, 36 });
            });
            head.ppq = 0.0;
            run (p, 100, nullptr);
            head.ppq = 0.0;
            out = run (p, 30, nullptr, &head);
            CHECK (std::abs (firstSound (out) - (int) (stepLen * 1.5)) <= 2,
                   "a recorded hit swings after Quantize (at " + std::to_string (firstSound (out)) + ")");
            p.getSequencerUnlocked().pattern().swing = 50;
            head.ppq = 0.0;
            run (p, 100, nullptr);
            head.ppq = 0.0;
            out = run (p, 30, nullptr, &head);
            CHECK (std::abs (firstSound (out) - stepLen) <= 2, "swing 50% plays it straight again: the recording isn't changed");
            clearPattern (p);
            setStep (p, sdLane, 1);

            // starting mid-bar, a step already passed doesn't play
            run (p, 100, nullptr);
            head.ppq = 0.3;
            out = run (p, 30, nullptr, &head);
            CHECK (firstSound (out) == -1 || firstSound (out) > 3 * stepLen, "jumping in after a step skips it");

            clearPattern (p);
            setStep (p, bdLane, 0, [] (seq::Step& s) { s.repeat = 4; });
            head.playing = false;
            run (p, 2, nullptr, &head);
            head.playing = true;
            head.ppq = 0.0;
            int k0 = hitsOf (p, DrumSynth::kick);
            run (p, (int) (stepLen / 512) + 1, nullptr, &head);
            CHECK (hitsOf (p, DrumSynth::kick) - k0 == 4, "repeat 4 plays four hits in the step");

            clearPattern (p);
            setStep (p, bdLane, 2, [] (seq::Step& s) { s.flam = true; });
            run (p, 300, nullptr);
            head.ppq = 0.0;
            k0 = hitsOf (p, DrumSynth::kick);
            out = run (p, 25, nullptr, &head);
            const int flamAt = 2 * stepLen - (int) (8 * 0.002 * SR);
            CHECK (hitsOf (p, DrumSynth::kick) - k0 == 2 && std::abs (firstSound (out) - flamAt) <= 2, "flam adds a grace hit 16 ms before (" + std::to_string (hitsOf (p, DrumSynth::kick) - k0) + " hits, first at " + std::to_string (firstSound (out)) + " vs " + std::to_string (flamAt) + ")");

            clearPattern (p);
            for (int s = 0; s < 16; ++s) setStep (p, bdLane, s, [] (seq::Step& st) { st.prob = true; });
            auto barOfHits = [&]
            {
                head.ppq = 0.0;
                const int h0 = hitsOf (p, DrumSynth::kick);
                run (p, (int) (16 * stepLen / 512), nullptr, &head);
                return hitsOf (p, DrumSynth::kick) - h0;
            };
            p.getSequencerUnlocked().probability = 0;
            const int none = barOfHits();
            p.getSequencerUnlocked().probability = 100;
            const int every = barOfHits();
            p.getSequencerUnlocked().probability = 50;
            int some = 0;
            for (int i = 0; i < 4; ++i) some += barOfHits();
            CHECK (none == 0 && every == 16 && some > 12 && some < 52, "Prob steps play by chance (0%, 100%, 50% -> " + std::to_string (some) + "/64)");

            // Rand: of the voices with Rand on a step, exactly one plays, and the pick varies
            {
                clearPattern (p);
                constexpr int sdL = sdLane, bdL = bdLane;
                for (int st = 0; st < 16; ++st)
                {
                    setStep (p, bdL, st, [] (seq::Step& x) { x.rand = true; });
                    setStep (p, sdL, st, [] (seq::Step& x) { x.rand = true; });
                }
                head.ppq = 0.0;
                const int b0 = hitsOf (p, DrumSynth::kick), s0 = hitsOf (p, DrumSynth::snare);
                run (p, (int) (32 * stepLen / 512), nullptr, &head);
                const int kicks = hitsOf (p, DrumSynth::kick) - b0, snares = hitsOf (p, DrumSynth::snare) - s0;
                CHECK (kicks + snares >= 31 && kicks + snares <= 33 && kicks > 4 && snares > 4,
                       "Rand: one voice per step, picked at random (" + std::to_string (kicks) + " kicks, " + std::to_string (snares) + " snares in 32 steps)");

                // saved and loaded
                auto& sqr = p.getSequencerUnlocked();
                const auto tree = sqr.toTree ([] (int u) { return u; });
                seq::Sequencer copy;
                copy.fromTree (tree, [] (int i) { return i; });
                CHECK (copy.patterns[(size_t) sqr.current.load()].lanes[(size_t) bdL].steps[5].rand
                       && ! copy.patterns[(size_t) sqr.current.load()].lanes[0].steps[5].rand, "Rand flags are saved");
            }

            // Filter automation: the pattern's cutoff values drive the drum filter; Rec writes them
            {
                clearPattern (p);
                for (int st = 0; st < 16; ++st) setStep (p, sdLane, st);
                setParam (p, "drum_sd_send", 1.0f);
                setParam (p, "drum_flt_on", 1.0f);
                setParam (p, "drum_flt_hp", 0.0f);
                setParam (p, "drum_flt_auto", 1.0f);
                p.editSequencer ([] (seq::Sequencer& sq) { auto& c = sq.pattern().cutoff; c.fill (-1); c[0] = 10; c[8] = 250; });
                head.ppq = 0.0;
                auto& sqr = p.getSequencerUnlocked();
                run (p, (int) (2 * stepLen / 512), nullptr, &head);
                const int early = sqr.cutoffNow.load();
                const auto dark = run (p, (int) (4 * stepLen / 512), nullptr, &head);      // steps 2-5: still 10
                run (p, (int) (4 * stepLen / 512), nullptr, &head);                       // to step 9
                const int late = sqr.cutoffNow.load();
                const auto bright = run (p, (int) (4 * stepLen / 512), nullptr, &head);    // steps 10-13: 250
                // the snare's high end: difference between neighbouring samples
                auto edge = [] (const juce::AudioBuffer<float>& b) { double e = 0; auto* x = b.getReadPointer (0); for (int i = 1; i < b.getNumSamples(); ++i) e += std::abs (x[i] - x[i - 1]); return e; };
                CHECK (early == 10 && late == 250 && edge (bright) > 3.0 * edge (dark),
                       "filter automation follows the steps (" + std::to_string (early) + " -> " + std::to_string (late) + ", brightness x"
                       + juce::String (edge (bright) / juce::jmax (1.0e-9, edge (dark)), 1).toStdString() + ")");

                setParam (p, "drum_flt_auto", 0.0f);
                run (p, 4, nullptr, &head);
                const auto knob = run (p, (int) (4 * stepLen / 512), nullptr, &head);
                CHECK (edge (knob) < 0.5 * edge (bright), "Auto off: the Cutoff knob (2 kHz) plays instead of the automation");
                setParam (p, "drum_flt_auto", 1.0f);

                // Rec writes the value at the step playing (once the take's count-in is over)
                sqr.countInBars = 1;
                sqr.takeBars = 4;
                sqr.startTake (sqr.current.load());
                run (p, (int) (2 * 16 * stepLen / 512) + 2, nullptr, &head);   // to the next bar line, then a bar's count-in
                bool wrote = false;
                p.editSequencer ([&wrote] (seq::Sequencer& sq) { wrote = sq.recordCutoff (77); });
                const int at = sqr.getStep() % 16;
                sqr.stopTake();
                bool idle = true;
                p.editSequencer ([&idle] (seq::Sequencer& sq) { idle = ! sq.recordCutoff (5); });
                CHECK (wrote && idle && sqr.pattern().cutoff[(size_t) at] == 77, "Rec writes the cutoff into the step playing (not without Rec)");

                const auto tree = sqr.toTree ([] (int u) { return u; });
                seq::Sequencer copy;
                copy.fromTree (tree, [] (int i) { return i; });
                const auto& cp = copy.patterns[(size_t) sqr.current.load()].cutoff;
                CHECK (cp[0] == 10 && cp[8] == 250 && cp[(size_t) at] == 77 && cp[3] == -1, "filter automation is saved");

                p.editSequencer ([] (seq::Sequencer& sq) { sq.pattern().cutoff.fill (-1); });
                setParam (p, "drum_sd_send", 0.0f);
                setParam (p, "drum_flt_on", 0.0f);
            }

            // Solo wins over mute (a soloed voice plays even when muted)
            {
                clearPattern (p);
                setStep (p, bdLane, 0);
                setStep (p, sdLane, 0);
                auto& pat = p.getSequencerUnlocked().pattern();
                pat.lanes[(size_t) bdLane].mute = true;
                pat.lanes[(size_t) bdLane].solo = true;
                head.ppq = 0.0;
                const int b0 = hitsOf (p, DrumSynth::kick), s0 = hitsOf (p, DrumSynth::snare);
                run (p, (int) (stepLen / 512) + 2, nullptr, &head);
                CHECK (hitsOf (p, DrumSynth::kick) - b0 == 1 && hitsOf (p, DrumSynth::snare) - s0 == 0, "solo wins over mute");
                pat.lanes[(size_t) bdLane].mute = false;
                pat.lanes[(size_t) bdLane].solo = false;
            }

            // accent lane
            clearPattern (p);
            setStep (p, bdLane, 0);
            head.ppq = 0.0;
            const auto plain = run (p, 20, nullptr, &head);
            run (p, 300, nullptr);
            setStep (p, accentLane, 0);
            head.ppq = 0.0;
            const auto accented = run (p, 20, nullptr, &head);
            run (p, 300, nullptr);
            CHECK (accented.getMagnitude (0, 0, 20 * 512) > 1.2f * plain.getMagnitude (0, 0, 20 * 512), "the Accent lane accents its steps");

            // polymeter: a 3-step lane against 16
            clearPattern (p);
            p.editSequencer ([] (seq::Sequencer& s) { s.pattern().lanes[bdLane].length = 3; });
            setStep (p, bdLane, 0);
            const int poly = barOfHits();
            CHECK (poly == 6, "a lane of 3 steps plays every 3rd step (" + std::to_string (poly) + " in a bar)");

            // mute / solo
            p.editSequencer ([] (seq::Sequencer& s) { s.pattern().lanes[bdLane].mute = true; });
            CHECK (barOfHits() == 0, "a muted lane is silent");
            p.editSequencer ([] (seq::Sequencer& s)
            {
                auto& l = s.pattern().lanes;
                l[bdLane].mute = false;
                l[sdLane].solo = true;
            });
            CHECK (barOfHits() == 0, "solo on another lane silences the rest");
            p.editSequencer ([] (seq::Sequencer& s) { s.pattern().lanes[sdLane].solo = false; s.pattern().lanes[bdLane].length = 0; });

            // step size
            p.editSequencer ([] (seq::Sequencer& s) { s.pattern().stepSize = seq::eighth; });
            CHECK (barOfHits() == 1, "at 1/8 steps a 16-step bar takes twice as long");
            p.setPlayHead (nullptr);
        }

        // lanes for chops and track pads, and saving
        {
            SliceLabProcessor p;
            fresh (p);
            SampleData d;
            d.sampleRate = SR;
            d.audio = makeSine (440.0, (int) SR);
            p.addProgramFromAudio (d, "tone");
            p.setSliceParams (0, [] (Slice& s) { s.mode = TriggerMode::noteOn; });
            juce::String err;
            const int ti = p.sliceToNewTrack (err);
            p.editSequencer ([&] (seq::Sequencer& s)
            {
                auto& lanes = s.pattern().lanes;
                for (auto& l : lanes) l.clear();
                seq::Lane chop;
                chop.kind = seq::LaneKind::chop;
                chop.index = 0;
                chop.steps[0].on = true;
                lanes.push_back (chop);
                seq::Lane pad;
                pad.kind = seq::LaneKind::trackPad;
                pad.trackUid = p.getTrack (ti).uid;
                pad.index = 0;
                pad.steps[8].on = true;
                pad.steps[9] = { true, true, false, 2 };
                lanes.push_back (pad);
                s.current = 3;
                s.pattern().lanes = lanes;   // pattern 4 too
            });
            p.editSequencer ([] (seq::Sequencer& s) { s.current = 0; });
            const uint32_t chop0 = p.getTriggerCount (SliceLabProcessor::kEditorSource, 0);
            p.getSequencerUnlocked().setInternalPlay (true);
            const auto out = run (p, (int) (6 * stepLen / 512), nullptr);
            CHECK (p.getTriggerCount (SliceLabProcessor::kEditorSource, 0) == chop0 + 1 && out.getRMSLevel (0, 0, stepLen / 2) > 0.05f,
                   "a chop lane plays the program's chop");
            CHECK (out.getMagnitude (0, (int) (0.85 * stepLen), stepLen / 20) > 0.1f && out.getMagnitude (0, (int) (1.5 * stepLen), 3 * stepLen) == 0.0f,
                   "and lets it go near the end of the step (Note on mode)");
            run (p, (int) (4 * stepLen / 512), nullptr);
            CHECK (p.getTriggerCount (ti, 0) >= 1, "a track-pad lane plays the track's pad");
            p.getSequencerUnlocked().setInternalPlay (false);
            p.getSequencerUnlocked().patterns[3].swing = 61;
            p.getSequencerUnlocked().patterns[3].swingDivision = 8;

            juce::MemoryBlock state;
            p.getStateInformation (state);
            SliceLabProcessor q;
            fresh (q);
            q.setStateInformation (state.getData(), (int) state.getSize());
            const auto& s = q.getSequencer();
            const auto& chops = s.patterns[3].lanes;
            const int firstUid = q.getNumTracks() > 0 ? q.getTrack (0).uid : -1;
            const auto track = std::find_if (s.patterns.begin(), s.patterns.end(), [firstUid] (const auto& pattern)
            {
                return pattern.lanes.size() == 1 && pattern.lanes.front().kind == seq::LaneKind::trackPad
                    && pattern.lanes.front().trackUid == firstUid;
            });
            CHECK (s.patterns[3].swing == 61 && s.patterns[3].swingDivision == 8 && s.patterns[0].swing == 50 && track != s.patterns.end()
                   && (track->lanes[0].steps[9] == seq::Step { true, true, false, 2 })
                   && chops.size() == 1 && chops[0].steps[0].on && s.patterns[5].lanes.size() == 12,
                   "old projects restore each instrument's lanes and steps in its own pattern");
            // chops played whatever sample was on the Edit page: they open as a new track of that sample
            CHECK (q.getNumTracks() == 2 && chops[0].kind == seq::LaneKind::trackPad && chops[0].trackUid == q.getTrack (1).uid
                   && chops[0].index == 0 && q.getTrack (1).sample.slices.size() == q.getData().slices.size(),
                   "an old set's chop lanes become a new track of the sample on screen, chop n on pad n");
            {
                bool chopsRow = false, trackRow = false;
                for (const auto& row : s.song.rows)
                {
                    chopsRow = chopsRow || row.kind == seq::RowKind::chops;
                    trackRow = trackRow || row.sameAs (seq::RowKind::track, q.getTrack (1).uid);
                }
                CHECK (! chopsRow && trackRow, "the Grid has no Chops row: the new track has a row of its own");
            }

            seq::Lane l;
            l.steps[0] = { true, false, true, 8 };
            l.steps[63] = { true, true, true, 1 };
            seq::Lane back;
            seq::Sequencer::decodeSteps (back, seq::Sequencer::encodeSteps (l));
            CHECK (back.steps == l.steps, "step codes round-trip");
        }

        // the pages with a full set, and the Export panel's Grid tracks (snapshots with SLICELAB_SNAPSHOT;
        // the checks run every time)
        {
            const auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {});
            SliceLabProcessor sp;
            fresh (sp);
            SampleData d;
            d.sampleRate = SR;
            d.audio = makeSine (220.0, (int) SR);
            sp.addProgramFromAudio (d, "Break");
            sp.editSequencer ([] (seq::Sequencer& s)
            {
                auto& l = s.pattern().lanes;
                for (int st : { 0, 6, 10 }) l[1].steps[(size_t) st].on = true;
                for (int st : { 4, 12 }) l[2].steps[(size_t) st].on = true;
                l[2].steps[15] = { true, true, false, 1 };
                for (int st = 0; st < 16; st += 2) l[11].steps[(size_t) st].on = true;
                l[11].steps[14].repeat = 4;
                l[11].steps[7] = { true, false, true, 1 };
                l[0].steps[0].on = l[0].steps[8].on = true;
                l[10].steps[2].on = true;
                l[7].length = 3;
                l[7].steps[0].on = true;
                seq::Lane chop;
                chop.kind = seq::LaneKind::chop;
                chop.index = 0;
                chop.steps[0].on = chop.steps[9].on = true;
                l.push_back (chop);
                seq::Lane bassLane;
                bassLane.kind = seq::LaneKind::bass;
                for (auto [st, n, t] : { std::tuple { 0, 36, 3 }, { 4, 43, 1 }, { 6, 41, 2 }, { 10, 36, 4 } })
                {
                    bassLane.steps[(size_t) st].on = true;
                    bassLane.steps[(size_t) st].note = (uint8_t) n;
                    bassLane.steps[(size_t) st].ties = (uint8_t) t;
                }
                l.push_back (bassLane);
                s.pattern().swing = 58;
            });
            sp.viewMode = SliceLabProcessor::kDrumPage;
            std::unique_ptr<juce::AudioProcessorEditor> ed (sp.createEditor());
            ed->setSize (1100, 880);
            auto snap = [&] (const juce::String& suffix)
            {
                if (snapshotPath.isEmpty()) return;
                const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
                juce::File f (snapshotPath + suffix + ".png");
                f.deleteFile();
                juce::FileOutputStream fos (f);
                juce::PNGImageFormat().writeImageToStream (img, fos);
                std::cout << "  wrote snapshot " << f.getFullPathName() << "\n";
            };
            snap ("_drums");
            ed->setSize (1000, 800);
            snap ("_drums_small");
            {
                // the Hybrid machine's knobs
                auto* hy = sp.apvts.getParameter ("drum_hybrid");
                hy->setValueNotifyingHost (1.0f);
                ed.reset (sp.createEditor());
                ed->setSize (1100, 880);
                snap ("_drums_hybrid");
                hy->setValueNotifyingHost (0.0f);
                ed.reset (sp.createEditor());
                ed->setSize (1100, 880);
            }
            ed->setSize (1100, 880);
            sp.viewMode = SliceLabProcessor::kSeqPage;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            snap ("_seq");
            for (auto* c : ed->getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == "Export" && b->onClick)
                    b->onClick();
            snap ("_export");
            ed->setSize (1000, 800);
            snap ("_export_small");

            // the Grid page with a song
            sp.editSequencer ([] (seq::Sequencer& s)
            {
                auto& p2 = s.patterns[1];
                for (auto& ln : p2.lanes) ln.clear();
                for (int st = 0; st < 16; st += 4) p2.lanes[1].steps[(size_t) st].on = true;
                for (int st = 0; st < 16; st += 2) p2.lanes[11].steps[(size_t) st].on = true;
                p2.lanes[2].steps[4].on = p2.lanes[2].steps[12].on = true;
                s.syncRows ([] (int) { return true; }, {});
                for (auto& r : s.song.rows)
                {
                    if (r.kind == seq::RowKind::drums)
                        for (int b = 0; b < 12; ++b) r.blocks.push_back ({ b < 2 ? 1 : 0, b, 1 });
                    if (r.kind == seq::RowKind::chops) r.blocks = { { 0, 0, 1 }, { 0, 4, 1 }, { 0, 5, 1 }, { 0, 8, 1 } };
                    if (r.kind == seq::RowKind::bass) r.blocks = { { 0, 2, 1 }, { 0, 3, 1 }, { 0, 6, 1 }, { 0, 7, 1 }, { 0, 8, 1 }, { 0, 9, 1 } };
                }
                for (int i = 0; i < (int) s.song.rows.size(); ++i)
                    if (s.song.rows[(size_t) i].kind == seq::RowKind::drums)
                    {
                        if (const int a = s.addRow (i); a >= 0) s.song.rows[(size_t) a].blocks = { { 1, 4, 1 }, { 1, 5, 1 } };   // a second drum row
                        break;
                    }
                for (int i = 0; i < (int) s.song.rows.size(); ++i)
                    if (s.song.rows[(size_t) i].kind == seq::RowKind::bass)
                    {
                        if (const int a = s.addRow (i); a >= 0) s.song.rows[(size_t) a].blocks = { { 0, 8, 1 }, { 0, 9, 1 } };   // Bass 2
                        break;
                    }
                s.song.loop = true;
                s.song.loopStart = 4;
                s.song.loopEnd = 7;
            });
            sp.viewMode = SliceLabProcessor::kGridPage;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            snap ("_grid");
            sp.viewMode = SliceLabProcessor::kSeqPage;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            snap ("_seq_song");   // the song strip over the steps, the on-screen pattern's blocks lit
            sp.editSequencer ([] (seq::Sequencer& s) { s.patterns[1].swing = 62; });
            sp.viewMode = SliceLabProcessor::kPatternsPage;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            snap ("_patterns");
            sp.viewMode = SliceLabProcessor::kGridPage;
            ed.reset (sp.createEditor());
            ed->setSize (1100, 880);
            for (auto* c : ed->getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == "Export" && b->onClick)
                    b->onClick();
            snap ("_export_grid");
            ed->setSize (1000, 800);
            snap ("_export_grid_small");
            for (auto* c : ed->getChildren())
                if (auto* panel = dynamic_cast<ExportPanel*> (c))
                {
                    CHECK (panel->getView() == ExportPanel::gridView, "Export opens on the Grid tracks");
                    std::vector<juce::ToggleButton*> ticks;
                    juce::TextButton* goButton = nullptr;
                    const auto find = [&] (auto&& self, juce::Component& comp) -> void
                    {
                        for (auto* ch : comp.getChildren())
                        {
                            if (auto* t = dynamic_cast<juce::ToggleButton*> (ch); t && t->getTooltip().startsWith ("Export this row")) ticks.push_back (t);
                            if (auto* b = dynamic_cast<juce::TextButton*> (ch); b && b->getButtonText().startsWith ("Export ")) goButton = b;
                            self (self, *ch);
                        }
                    };
                    find (find, *panel);
                    CHECK (ticks.size() == 5 && goButton != nullptr && goButton->getButtonText() == "Export 3 files",
                           "it lists the Grid's five rows (two Drums rows, two Bass rows), all ticked: three files, since a "
                           "row added with + plays in its instrument's file (" + std::to_string (ticks.size()) + ", "
                           + (goButton != nullptr ? goButton->getButtonText().toStdString() : std::string()) + ")");
                    if (ticks.size() == 5 && goButton != nullptr)
                    {
                        int sharing = 0;
                        juce::ToggleButton* alone = nullptr;   // the Chops row, in a file of its own
                        for (auto* t : ticks)
                            if (auto* gr = dynamic_cast<ExportPanel::GridRow*> (t->getParentComponent()))
                            {
                                if (gr->sharesFileWith.isEmpty()) alone = t;
                                else ++sharing;
                            }
                        CHECK (sharing == 4 && alone != nullptr, "the four layered rows say whose file they share (" + std::to_string (sharing) + ")");
                        if (alone != nullptr)
                        {
                            alone->setToggleState (false, juce::dontSendNotification);
                            alone->onClick();
                        }
                        CHECK (goButton->getButtonText() == "Export 2 files", "unticking a row updates the Export button ("
                               + goButton->getButtonText().toStdString() + ")");
                        if (alone != nullptr)
                        {
                            alone->setToggleState (true, juce::dontSendNotification);
                            alone->onClick();
                        }

                        // One file per voice: every Drums row's toggle says the same, and the count
                        // follows at once (the drum voices that play in the bars exported)
                        std::vector<juce::ToggleButton*> splits;
                        const auto findSplits = [&] (auto&& self, juce::Component& comp) -> void
                        {
                            for (auto* ch : comp.getChildren())
                            {
                                if (auto* t = dynamic_cast<juce::ToggleButton*> (ch); t && t->getButtonText() == "One file per voice") splits.push_back (t);
                                self (self, *ch);
                            }
                        };
                        findSplits (findSplits, *panel);
                        CHECK (splits.size() == 2 && goButton->getButtonText() == "Export 3 files",
                               "two Drums rows, each with the split toggle; three files (" + goButton->getButtonText().toStdString() + ")");
                        if (splits.size() == 2)
                        {
                            splits[1]->setToggleState (true, juce::dontSendNotification);
                            splits[1]->onClick();
                            const auto text = goButton->getButtonText();
                            CHECK (splits[0]->getToggleState() && splits[1]->getToggleState(), "both Drums rows' toggles turn on together");
                            // what the export writes: the Grid loop (bars 5-8), each ticked row, drums per voice
                            stems::Settings st;
                            st.song = true;
                            st.songStartBar = 4;
                            st.songBars = 4;
                            st.drumsPerVoice = true;
                            st.sampleRate = 48000.0;
                            st.folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("SliceLabExportCount");
                            st.folder.deleteRecursively();
                            st.skip.fill (true);
                            for (auto* t : ticks)
                                if (auto* gr = dynamic_cast<ExportPanel::GridRow*> (t->getParentComponent()))
                                {
                                    st.songRows.push_back (gr->row);
                                    for (const int k : stems::rowStems (sp, gr->row, true)) st.skip[(size_t) k] = false;
                                }
                            std::array<juce::String, stems::mixIndex + 1> names;
                            for (int k = 0; k <= stems::mixIndex; ++k) names[(size_t) k] = sp.getStemName (k);
                            auto copy = sp.createRenderCopy();
                            const auto written = stems::renderPattern (*copy, st, names);
                            const auto expected = "Export about " + juce::String (written.files.size()) + " files";
                            CHECK (written.files.size() > 3 && text == expected && goButton->getTooltip().contains ("drum voice"),
                                   "split: the button counts a file per drum voice that plays, as the export writes them ("
                                   + text.toStdString() + "; written: " + std::to_string (written.files.size()) + ")");
                            st.folder.deleteRecursively();
                            splits[0]->setToggleState (false, juce::dontSendNotification);
                            splits[0]->onClick();
                            CHECK (! splits[1]->getToggleState() && goButton->getButtonText() == "Export 3 files"
                                   && goButton->getTooltip().isEmpty(),
                                   "turned off on the other row: both off, back to three files (" + goButton->getButtonText().toStdString() + ")");
                        }
                    }
                    panel->setVisible (false);
                }
            ed->setSize (1100, 880);
        }

        // the Grid page's song: each row plays only its own instrument's lanes of a pattern
        {
            SliceLabProcessor p;
            fresh (p);
            TestHead head;
            p.setPlayHead (&head);
            p.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& pat : s.patterns) for (auto& l : pat.lanes) l.clear();
                s.patterns[0].lanes[1].steps[0].on = true;        // pattern 1: one kick
                seq::Lane b;
                b.kind = seq::LaneKind::bass;
                b.steps[0].on = true;
                b.steps[0].note = 40;
                b.steps[0].ties = 4;
                s.patterns[0].lanes.push_back (b);                  // ... and a bass note
                s.patterns[1].lanes[2].steps[0].on = true;        // pattern 2: one snare
            });
            const auto& rows = p.getSequencer().song.rows;
            CHECK (rows.size() == 2 && rows[0].kind == seq::RowKind::drums && rows[1].kind == seq::RowKind::bass,
                   "instruments with steps get a row each, in order (" + std::to_string (rows.size()) + " rows)");
            CHECK (! p.getSequencer().playsSong(), "an empty song plays nothing different: the pattern plays");

            p.editSequencer ([] (seq::Sequencer& s)
            {
                s.song.rows[0].blocks = { { 0, 0, 1 }, { 1, 2, 1 } };   // drums: pattern 1 in bar 1, pattern 2 in bar 3
                s.songMode = true;
            });
            CHECK (p.getSequencer().playsSong() && p.getSequencer().song.lengthBars() == 3, "a song of 3 bars");
            const int barLen = (int) std::lround (4.0 * 60.0 / 120.0 * SR);
            head.ppq = 0.0;
            run (p, barLen / 512, nullptr, &head);
            CHECK (hitsOf (p, DrumSynth::kick) == 1 && hitsOf (p, DrumSynth::snare) == 0 && p.getBassNote() < 0,
                   "bar 1: the drums row plays pattern 1's kick, and not its bass (no bass block)");
            run (p, 2 * barLen / 512 - barLen / 512, nullptr, &head);   // up to the start of bar 3
            CHECK (hitsOf (p, DrumSynth::kick) == 1 && hitsOf (p, DrumSynth::snare) == 0, "bar 2: nothing placed, nothing plays");
            run (p, barLen / 512, nullptr, &head);
            CHECK (hitsOf (p, DrumSynth::kick) == 1 && hitsOf (p, DrumSynth::snare) == 1, "bar 3: pattern 2's snare");
            CHECK (p.getSequencer().getSongBeat() > 8.0, "the playhead follows Live");
            {
                // the Seq page's step light: the pattern on screen shows its step where a block of it plays
                p.editSequencer ([] (seq::Sequencer& s) { s.current = 1; });
                run (p, 1, nullptr, &head);
                const int inBlock = p.getSequencer().getStep();
                p.editSequencer ([] (seq::Sequencer& s) { s.current = 0; });
                run (p, 1, nullptr, &head);
                CHECK (inBlock >= 0 && inBlock < 16 && p.getSequencer().getStep() == -1,
                       "song playing: the pattern on screen lights its step in its block, and none where it isn't placed ("
                       + std::to_string (inBlock) + ")");
            }

            // the bass row plays the bass notes, for their length
            p.editSequencer ([] (seq::Sequencer& s) { s.song.rows[1].blocks = { { 0, 0, 1 } }; s.song.rows[0].mute = true; });
            head.ppq = 0.0;
            run (p, 4, nullptr, &head);
            CHECK (p.getBassNote() == 40 && hitsOf (p, DrumSynth::kick) == 1, "the bass row plays its note (E1); a muted row stays quiet");

            // SliceLab playing by itself: the loop wraps, and without a loop it stops at the end
            head.playing = false;
            p.editSequencer ([] (seq::Sequencer& s)
            {
                s.song.rows[0].mute = false;
                s.song.rows[1].blocks.clear();
                s.song.loop = true;
                s.song.loopStart = s.song.loopEnd = 2;
            });
            const int snares = hitsOf (p, DrumSynth::snare);
            p.getSequencerUnlocked().setInternalPlay (true);
            run (p, 3 * barLen / 512 - 1, nullptr, &head);   // just under 3 bars
            CHECK (hitsOf (p, DrumSynth::snare) - snares == 3 && hitsOf (p, DrumSynth::kick) == 1,
                   "Loop on bar 3 plays its snare every bar (" + std::to_string (hitsOf (p, DrumSynth::snare) - snares) + ")");
            p.editSequencer ([] (seq::Sequencer& s) { s.song.loop = false; });
            p.getSequencerUnlocked().setInternalPlay (false);
            run (p, 2, nullptr, &head);
            p.getSequencerUnlocked().setInternalPlay (true);
            run (p, 4 * barLen / 512, nullptr, &head);
            CHECK (! p.getSequencer().isRunning(), "without the loop, Play stops at the end of the song");

            // saved with the set
            juce::MemoryBlock mb;
            p.getStateInformation (mb);
            SliceLabProcessor q;
            q.setStateInformation (mb.getData(), (int) mb.getSize());
            const auto& qs = q.getSequencer();
            CHECK (qs.song.rows.size() == 2 && qs.song.rows[0].blocks.size() == 2 && qs.song.rows[0].blocks[1].start == 2
                     && qs.song.rows[0].blocks[1].pattern == 1 && qs.songMode.load(),
                   "the song is saved with the set");
            {
                // more than one drum pattern at once: a Drums row added under the machine's own row
                p.getSequencerUnlocked().setInternalPlay (false);
                int added = -1;
                p.editSequencer ([&] (seq::Sequencer& s)
                {
                    added = s.addRow (0);
                    s.song.rows[0].blocks = { { 0, 0, 1 } };                 // pattern 1's kick
                    if (added > 0) s.song.rows[(size_t) added].blocks = { { 1, 0, 1 } };   // pattern 2's snare, same bar
                    s.song.loop = false;
                });
                const auto& sr = p.getSequencer().song.rows;
                CHECK (added == 1 && sr.size() == 3 && sr[1].kind == seq::RowKind::drums && sr[1].layer == 1
                         && sr[1].machine == sr[0].machine && sr[2].kind == seq::RowKind::bass,
                       "+ on a Drums row adds another one right under it");
                const int kicks = hitsOf (p, DrumSynth::kick), snares = hitsOf (p, DrumSynth::snare);
                head.playing = true;
                head.ppq = 0.0;
                run (p, barLen / 512 - 2, nullptr, &head);
                CHECK (hitsOf (p, DrumSynth::kick) - kicks == 1 && hitsOf (p, DrumSynth::snare) - snares == 1,
                       "both drum rows play in the same bar: the kick and the snare");
                head.playing = false;
                run (p, 2, nullptr, &head);

                juce::MemoryBlock saved;
                p.getStateInformation (saved);
                SliceLabProcessor r;
                r.setStateInformation (saved.getData(), (int) saved.getSize());
                const auto& rr = r.getSequencer().song.rows;
                CHECK (rr.size() == 3 && rr[1].layer == 1 && rr[1].blocks.size() == 1 && rr[1].blocks[0].pattern == 1,
                       "the added row is saved with the set, blocks and all");
                p.editSequencer ([] (seq::Sequencer& s) { CHECK (! s.removeAddedRow (0), "the machine's own row can't be removed"); s.removeAddedRow (1); });
                CHECK (p.getSequencer().song.rows.size() == 2, "the added row can be removed");

                // two basslines at once: a Bass 2 row, on a second bass synth
                int bass2 = -1;
                bool third = true;
                p.editSequencer ([&] (seq::Sequencer& s)
                {
                    seq::Lane b;
                    b.kind = seq::LaneKind::bass;
                    b.steps[0].on = true;
                    b.steps[0].note = 47;
                    b.steps[0].ties = 8;
                    s.patterns[2].lanes.push_back (b);                     // pattern 3: a B1
                    s.song.rows[0].blocks.clear();
                    s.song.rows[1].blocks = { { 0, 0, 1 } };              // Bass: pattern 1's E1
                    bass2 = s.addRow (1);
                    if (bass2 > 0) s.song.rows[(size_t) bass2].blocks = { { 2, 0, 1 } };   // Bass 2: pattern 3's B1
                    third = s.canAddRow (1) || s.canAddRow (bass2);
                });
                const auto& br = p.getSequencer().song.rows;
                CHECK (bass2 == 2 && br.size() == 3 && br[2].kind == seq::RowKind::bass && br[2].layer == 1 && ! third,
                       "+ on the Bass row adds Bass 2 under it (and no more: two bass synths)");
                CHECK (p.getBass2Note() == -1, "the second bass synth sleeps until Bass 2 plays");
                head.playing = true;
                head.ppq = 0.0;
                run (p, 6, nullptr, &head);
                CHECK (p.getBassNote() == 40 && p.getBass2Note() == 47,
                       "both bass rows sound at once: E1 on the bass synth, B1 on the second ("
                       + std::to_string (p.getBassNote()) + ", " + std::to_string (p.getBass2Note()) + ")");
                head.playing = false;
                run (p, 2, nullptr, &head);
                juce::MemoryBlock withBass2;
                p.getStateInformation (withBass2);
                SliceLabProcessor b2;
                b2.setStateInformation (withBass2.getData(), (int) withBass2.getSize());
                const auto& b2r = b2.getSequencer().song.rows;
                CHECK (b2r.size() == 3 && b2r[2].kind == seq::RowKind::bass && b2r[2].layer == 1 && b2r[2].blocks.size() == 1,
                       "Bass 2 is saved with the set");
                p.editSequencer ([] (seq::Sequencer& s) { s.removeAddedRow (2); s.song.rows[1].blocks.clear(); });
                CHECK (p.getSequencer().song.rows.size() == 2, "Bass 2 can be removed");
            }
            const auto bassRow = std::find_if (qs.song.rows.begin(), qs.song.rows.end(), [] (const auto& row)
            {
                return row.kind == seq::RowKind::bass;
            });
            CHECK (bassRow != qs.song.rows.end(), "the bass row is saved with the set");
            if (bassRow != qs.song.rows.end())
            {
                // This fixture removed the arranged bass blocks before saving, so find the migrated bass pattern.
                const auto bassPattern = std::find_if (qs.patterns.begin(), qs.patterns.end(), [&] (const auto& pattern)
                {
                    return seq::patternHasRow (pattern, *bassRow);
                });
                CHECK (bassPattern != qs.patterns.end() && bassPattern->lanes.size() == 1,
                       "a legacy bass lane loads into its own pattern");
                if (bassPattern != qs.patterns.end())
                {
                    const auto& ql = bassPattern->lanes.front();
                    CHECK (ql.kind == seq::LaneKind::bass && ql.steps[0].on && ql.steps[0].note == 40 && ql.steps[0].ties == 4,
                           "bass notes are saved with the set (pitch and length)");
                }
            }
        }

        // Rec: a take counts in for exactly the bars chosen, then hits go into the pattern on the nearest step
        {
            SliceLabProcessor p;
            fresh (p);
            clearPattern (p);
            auto& sq = p.getSequencerUnlocked();
            sq.countInBars = 2;
            sq.takeBars = 1;
            juce::String err;
            CHECK (p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum }) == 0 && sq.getTakeState() == seq::TakeState::armed,
                   "Rec from a stop takes the empty pattern on screen");
            // the count-in: 2 bars = 8 clicks, one a beat, the first of each bar a downbeat, nothing recorded yet
            const int beatLen = 4 * stepLen;
            std::vector<std::pair<int, bool>> heard;
            juce::AudioBuffer<float> io (2, 512);
            int clock = 0;
            while (clock < 8 * beatLen - 256)
            {
                io.clear();
                juce::MidiBuffer none;
                p.processBlock (io, none);
                const seq::Click* cl = nullptr;
                for (int i = 0, n = sq.getClicks (cl); i < n; ++i) heard.push_back ({ clock + cl[i].offset, cl[i].downbeat });
                clock += 512;
            }
            // Click is on by default, so the take's first beat clicks too (a downbeat), right after the count-in
            const bool takeClicks = heard.size() == 9 && std::abs (heard[8].first - (int) std::lround (8 * 0.5 * SR)) <= 1 && heard[8].second;
            if (heard.size() == 9) heard.pop_back();
            bool onTime = heard.size() == 8;
            for (size_t i = 0; onTime && i < heard.size(); ++i)
                onTime = std::abs (heard[i].first - (int) std::lround (i * 0.5 * SR)) <= 1 && heard[i].second == (i % 4 == 0);
            CHECK (onTime, "the count-in is 2 bars: 8 clicks a beat apart, a downbeat each bar (" + std::to_string (heard.size()) + " clicks)");
            CHECK (takeClicks, "with Click on, the click goes on into the take (its first beat)");
            CHECK (sq.getTakeState() == seq::TakeState::countIn && sq.countInBeatsLeft() == 1, "Rec shows the beats left (1 near the end)");
            // a hit a moment before the first step lands on it
            p.drumUiHit (DrumSynth::kick);
            run (p, 1, nullptr);
            CHECK (sq.getTakeState() == seq::TakeState::recording, "recording starts right after the count-in (8 beats)");
            run (p, (int) std::lround (4.0 * stepLen / 512.0) - 1, nullptr);   // to step 5
            p.drumUiHit (DrumSynth::snare);
            p.bassUiNote (43, 0.8f);
            run (p, (int) std::lround (2.0 * stepLen / 512.0), nullptr);   // hold it 2 steps
            p.bassUiNote (43, 0.0f);
            run (p, 1, nullptr);
            p.drainRecordedHits();
            const auto& pat = p.getSequencer().pattern();
            const seq::Lane* bassRec = nullptr;
            for (const auto& l : pat.lanes) if (l.kind == seq::LaneKind::bass) bassRec = &l;
            CHECK (pat.lanes[(size_t) sdLane].steps[4].on, "a snare played on step 5 is recorded on step 5");
            CHECK (pat.lanes[(size_t) bdLane].steps[0].on, "a kick played just before the first step lands on step 1");
            CHECK (bassRec == nullptr, "a bass note played during a drum take stays out of the drum pattern");
            run (p, (int) std::lround (10.0 * stepLen / 512.0) + 1, nullptr);   // past the take's 1 bar
            CHECK (sq.getTakeState() == seq::TakeState::idle && ! sq.recording.load() && sq.isRunning(),
                   "the take stops by itself after its length, and the pattern keeps playing");
            const int snaresBefore = hitsOf (p, DrumSynth::snare);
            run (p, (int) std::lround (16.0 * stepLen / 512.0) + 1, nullptr);
            CHECK (hitsOf (p, DrumSynth::snare) == snaresBefore + 1, "and plays back from the pattern");
            p.undo();
            CHECK (seq::partsOf (sq.patterns[0]).empty(), "Undo removes the entire recorded pattern take");
            p.redo();
            CHECK (sq.patterns[0].lanes[(size_t) sdLane].steps[4].on
                   && sq.patterns[0].lanes[(size_t) bdLane].steps[0].on, "Redo restores the recorded pattern take");

            // the next take goes into the next empty pattern, as long as asked
            sq.takeBars = 16;
            CHECK (p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum }) == 1 && sq.current.load() == 1 && p.getSequencer().patterns[1].length == 256,
                   "the next take gets the next empty pattern (Pattern 2), 16 bars = 256 steps");
            sq.stopTake();
            CHECK (! sq.recording.load(), "pressing Rec again ends the take");

            // Delete take: clears the last take and keeps its slot for the retake
            p.editSequencer ([] (seq::Sequencer& s) { s.patterns[1].lanes[1].steps[3].on = true; });   // a take that didn't work
            CHECK (p.deleteLastTake() == 1 && seq::partsOf (p.getSequencer().patterns[1]).empty() && sq.current.load() == 1
                       && ! seq::partsOf (p.getSequencer().patterns[0]).empty(),
                   "Delete take clears only the last take's pattern and stays on it");
            CHECK (p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum }) == 1, "the retake records into the same slot");
            p.editSequencer ([] (seq::Sequencer& s) { s.patterns[1].lanes[1].steps[0].on = true; });
            CHECK (p.deleteLastTake() == 1 && ! sq.recording.load() && seq::partsOf (p.getSequencer().patterns[1]).empty(),
                   "during a take, Delete take stops it and clears it");
            p.editSequencer ([] (seq::Sequencer& s) { for (int i = 1; i < seq::kNumPatterns; ++i) s.patterns[(size_t) i].lanes[1].steps[0].on = true; });
            CHECK (p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum }) == seq::kNumPatterns && sq.patternCount() == seq::kNumPatterns + 1,
                   "with every pattern in use, Rec records into a new one");
            sq.stopTake();
            p.editSequencer ([] (seq::Sequencer& s)
            {
                while (s.patternCount() < seq::kMaxPatterns) s.claim (s.patternCount());
                for (auto& pattern : s.patterns)
                {
                    if (pattern.lanes.size() < 2) pattern.lanes = seq::Sequencer::defaultLanes();
                    pattern.lanes[1].steps[0].on = true;
                }
            });
            CHECK (p.startRecordingTake (err) < 0 && err.isNotEmpty(), "at the most patterns a set can hold, Rec says so");

            // the Rec settings are saved
            CHECK (seq::Sequencer().clickWhileRecording.load() && seq::Sequencer().countInBars.load() == 1 && seq::Sequencer().takeBars.load() == 4,
                   "by default: a 1-bar count-in, 4-bar takes and the click on");
            sq.countInBars = 4;
            sq.clickWhileRecording = false;
            seq::Sequencer copy;
            copy.fromTree (p.getSequencer().toTree ([] (int u) { return u; }), [] (int i) { return i; });
            CHECK (copy.countInBars.load() == 4 && copy.takeBars.load() == 16 && ! copy.clickWhileRecording.load(), "the Rec settings are saved (Click off stays off)");
        }

        // the Seq page's pattern slots (a host's seqPageWithPatterns): banks of 16, past pattern 16
        {
            SliceLabProcessor p;
            PatternSlots slots (p);
            slots.setSize (900, 44);
            auto& sq = p.getSequencerUnlocked();
            juce::String status;
            slots.onStatus = [&status] (const juce::String& m, bool) { status = m; };
            CHECK (sq.patternCount() == PatternSlots::numSlots && slots.getBank() == 0 && slots.lastBank() == 1,
                   "16 patterns: the strip shows 1-16, and a second bank starts with the next new one");
            CHECK (slots.slotAt (slots.slotBounds (3).getCentre().toInt()) == 3 && slots.slotBounds (16).isEmpty(),
                   "slots are pattern numbers; one in another bank isn't on show");
            CHECK (slots.arrowAt ({ 2, 20 }) == -1 && slots.arrowAt ({ 897, 20 }) == 1 && slots.arrowAt (slots.slotBounds (0).getCentre().toInt()) == 0,
                   "an arrow at each end");
            slots.showBank (1);
            CHECK (slots.getBank() == 1 && slots.slotAt (slots.slotBounds (16).getCentre().toInt()) == 16, "the right arrow shows 17-32");
            slots.showBank (5);
            CHECK (slots.getBank() == 1, "and no further than the next new pattern");
            slots.openSlot (16);
            CHECK (sq.patternCount() == 17 && sq.current.load() == 16, "tapping slot 17 starts a new pattern 17 and shows it");
            p.editSequencer ([] (seq::Sequencer& s) { for (auto& pattern : s.patterns) pattern.lanes[1].steps[0].on = true; });
            slots.showBank (0);
            const int copy = slots.copyNow (2);
            CHECK (copy == 17 && sq.patternCount() == 18 && sq.current.load() == 17 && slots.getBank() == 1
                       && sq.patterns[17].lanes[1].steps[0].on && status.contains ("pattern 18"),
                   "with 1-17 in use, Copy makes pattern 18 and the strip goes to its bank: " + status);
            p.openPattern (4);
            slots.tick();
            CHECK (slots.getBank() == 0, "opening a pattern elsewhere brings the strip to its bank");
            slots.deleteNow (17);
            slots.deleteNow (16);
            slots.showBank (1);
            CHECK (slots.getBank() == 1, "the bank with the next new pattern stays there after deleting");
        }

        // Rec while already playing: the count-in starts at the next bar line, and the take starts on a bar
        {
            SliceLabProcessor p;
            fresh (p);
            clearPattern (p);
            auto& sq = p.getSequencerUnlocked();
            sq.setInternalPlay (true);
            run (p, (int) std::lround (6.0 * stepLen / 512.0), nullptr);   // mid-bar (step 7)
            sq.countInBars = 1;
            sq.takeBars = 2;
            juce::String err;
            p.startRecordingTake (err, seq::RecordingSource { seq::LaneKind::drum });
            run (p, 1, nullptr);
            CHECK (sq.getTakeState() == seq::TakeState::countIn && std::abs (sq.takeOrigin() - 8.0) < 1.0e-9,
                   "mid-bar, a 1-bar count-in runs from the next bar line: the take starts at bar 3 (beat 8)");
            CHECK (sq.countInBeatsLeft() > 4, "it waits for the bar line before counting the 4 beats");
        }

        // Live's loop wraps in the middle of a take: the take carries on for all its bars
        {
            seq::Sequencer sq;
            const double sr = 48000.0, bpm = 120.0, loopBeats = 32.0;   // an 8-bar loop in Live
            const int block = 512;
            const double bpb = block * bpm / 60.0 / sr;
            seq::Event ev[256];
            double ppq = 16.0;                                           // Live at bar 5
            double played = 0.0, recorded = 0.0;
            auto step = [&]
            {
                sq.process (block, sr, bpm, true, ppq, ev, 256);
                if (sq.getTakeState() == seq::TakeState::recording) recorded += bpb;
                ppq += bpb; played += bpb;
                if (ppq >= loopBeats) ppq -= loopBeats;                  // Live wraps back to bar 1
            };
            step();
            sq.takeBars = 4;
            sq.countInBars = 1;
            sq.startTake (0);
            bool wrappedWhileRecording = false, acceptsAfterWrap = false;
            double offsetAfterWrap = -1.0;
            for (int i = 0; i < 4000 && (sq.getTakeState() != seq::TakeState::idle || played < 1.0); ++i)
            {
                const double before = ppq;
                step();
                if (ppq < before && sq.getTakeState() == seq::TakeState::recording) wrappedWhileRecording = true;
                if (wrappedWhileRecording && offsetAfterWrap < 0.0 && ppq > 2.0)
                {
                    acceptsAfterWrap = sq.takeAccepts (ppq);
                    offsetAfterWrap = ppq - sq.takeOrigin();
                }
            }
            CHECK (wrappedWhileRecording, "the test's loop wraps during the take");
            CHECK (std::abs (recorded - 16.0) < 2.0 * bpb, "a 4-bar take records 4 bars even when Live's loop wraps in the middle ("
                                                           + std::to_string (recorded / 4.0) + " bars)");
            CHECK (acceptsAfterWrap && offsetAfterWrap > 10.0 && offsetAfterWrap < 11.0,
                   "hits after the wrap land later in the take, not back at its start (beat " + std::to_string (offsetAfterWrap) + ")");
        }

        // Patterns page: play one pattern, pause it where it is, carry on, stop back to the start
        {
            SliceLabProcessor p;
            fresh (p);
            auto& sq = p.getSequencerUnlocked();
            sq.auditionPlay (3);
            run (p, (int) std::lround (6.0 * stepLen / 512.0), nullptr);   // to step 7
            const int at = sq.getStep();
            CHECK (sq.current.load() == 3 && sq.isRunning() && (at == 5 || at == 6), "play runs that pattern from its first step (" + std::to_string (at) + ")");
            sq.auditionPause();
            run (p, 20, nullptr);
            CHECK (! sq.isRunning() && sq.getPausedPattern() == 3 && sq.getPausedStep() == at, "pause stops it and holds its place");
            sq.auditionPlay (3);
            run (p, 1, nullptr);
            CHECK (sq.isRunning() && sq.getStep() == at + 1 && sq.getPausedPattern() < 0, "play again carries on from where it paused");
            sq.auditionPause();
            sq.auditionPlay (5);
            run (p, 1, nullptr);
            CHECK (sq.current.load() == 5 && sq.getStep() == 0, "playing another pattern starts that one from the top");
            sq.auditionStop();
            run (p, 1, nullptr);
            CHECK (! sq.isRunning() && sq.getPausedPattern() < 0, "stop stops it");
            sq.auditionPlay (5);
            run (p, 1, nullptr);
            CHECK (sq.getStep() == 0, "after stop, play starts from the top");
        }

        // a Grid taller than the screen: every row can be reached (rows scroll under the ruler, and
        // the track column scrolls with them)
        {
            SliceLabProcessor p;
            fresh (p);
            p.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& ln : s.patterns[0].lanes) ln.clear();
                s.patterns[0].lanes[1].steps[0].on = true;
                s.syncRows ([] (int) { return true; }, {});
                int drums = -1;
                for (int i = 0; i < (int) s.song.rows.size(); ++i)
                    if (s.song.rows[(size_t) i].kind == seq::RowKind::drums) drums = i;
                for (int k = 0; k < 23 && drums >= 0; ++k) s.addRow (drums);
                s.song.rows.back().blocks = { { 0, 0, 1 } };
            });
            p.viewMode = SliceLabProcessor::kGridPage;
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            ed->setSize (1343, 839);   // SliceBox's touch screen
            GridView* grid = nullptr;
            for (auto* c : ed->getChildren()) if ((grid = dynamic_cast<GridView*> (c)) != nullptr) break;
            CHECK (grid != nullptr, "the Grid page");
            if (grid != nullptr)
            {
                grid->tick();
                const int n = grid->numRows();
                const auto first = grid->rowsOnScreen();
                CHECK (n >= 24 && first.getStart() == 0 && first.getEnd() < n && grid->getRowScrollBar().isVisible(),
                       "24 rows don't fit: a scroll bar shows (" + std::to_string (n) + " rows, "
                       + std::to_string (first.getEnd()) + " on screen)");
                grid->showRow (n - 1);
                if (const auto path = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); path.isNotEmpty())
                {
                    juce::File f (path + "-grid-24-rows-end.png");
                    f.deleteFile();
                    juce::FileOutputStream fos (f);
                    juce::PNGImageFormat().writeImageToStream (ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f), fos);
                }
                const auto last = grid->rowsOnScreen();
                CHECK (last.getEnd() == n && last.getStart() > 0, "the last row scrolls into view");
                grid->getRowScrollBar().setCurrentRangeStart (0.0, juce::sendNotificationSync);
                CHECK (grid->rowsOnScreen().getStart() == 0, "and the scroll bar brings the first back");
                grid->getRowScrollBar().setCurrentRangeStart (1.0e6, juce::sendNotificationSync);
                CHECK (grid->rowsOnScreen().getEnd() == n, "scrolled to the end: the last row is fully on screen");
            }
        }
    }
}

// The Hybrid drum machine
void testHybridDrums()
{
    // The Hybrid machine: a model of the TR-909's voicing board (service notes, June 1984).
    {
        std::cout << "\nHybrid drum machine\n";
        SliceLabProcessor p;
        DrumSynth ds;
        ds.attach (p.apvts);
        constexpr double fs = 48000.0;
        ds.prepare (fs);
        auto setP = [&] (const juce::String& id, float v) { auto* q = p.apvts.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };
        setP ("drum_hybrid", 1.0f);
        auto play = [&] (int v, bool accent, double seconds)
        {
            ds.reset();
            const int n = (int) (seconds * fs);
            std::vector<float> l ((size_t) n), r ((size_t) n);
            ds.trigger (v, accent);
            ds.render (l.data(), r.data(), n);
            return l;
        };
        auto peakOf = [] (const std::vector<float>& x, size_t a = 0, size_t b = SIZE_MAX)
        { float m = 0; for (size_t i = a; i < std::min (b, x.size()); ++i) m = std::max (m, std::abs (x[i])); return m; };
        auto decayOf = [&] (const std::vector<float>& x)
        {
            const size_t w = (size_t) (0.01 * fs), hop = (size_t) (0.001 * fs);
            std::vector<float> env;
            for (size_t i = 0; i + w <= x.size(); i += hop)
            {
                float e = 0.0f;
                for (size_t j = i; j < i + w; ++j) e = std::max (e, std::abs (x[j]));
                env.push_back (e);
            }
            size_t at = 0;
            for (size_t i = 0; i < env.size(); ++i) if (env[i] > env[at]) at = i;
            size_t last = at;
            for (size_t i = at; i < env.size(); ++i) if (env[i] >= 0.1f * env[at]) last = i;
            return (double) (last - at) * (double) hop / fs;
        };
        auto pitchOf = [&] (const std::vector<float>& x, double from, double to, double lo, double hi)
        {
            const int a = (int) (from * fs), b = std::min ((int) x.size(), (int) (to * fs));
            double best = 0.0, bestF = 0.0;
            for (double f = lo; f < hi; f *= 1.002)
            {
                const double w = juce::MathConstants<double>::twoPi * f / fs;
                double cr = 1, ci = 0, re = 0, im = 0;
                const double rr = std::cos (w), ri = std::sin (w);
                for (int i = a; i < b; ++i)
                {
                    const double win = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (i - a) / (b - a));
                    re += x[(size_t) i] * win * cr; im += x[(size_t) i] * win * ci;
                    const double t = cr * rr - ci * ri; ci = cr * ri + ci * rr; cr = t;
                }
                if (re * re + im * im > best) { best = re * re + im * im; bestF = f; }
            }
            return bestF;
        };
        auto at = [&] (const std::vector<float>& x, double from, double to) { return peakOf (x, (size_t) (from * fs), (size_t) (to * fs)); };
        auto knob = [&] (int v, const char* k, float value) { setP (DrumSynth::hybridParamId (v, k), value); };
        using H = DrumSynth;

        CHECK (ds.isHybrid() && ds.nameOf (H::cowbell) == "Ride" && ds.nameOf (H::cymbal) == "Crash" && ds.nameOf (H::kick) == "Kick",
               "the Hybrid machine names its voices: Ride and Crash in the cowbell and cymbal slots");
        setP ("drum_lt_alt", 1.0f);
        CHECK (! ds.isAlt (H::lowTom) && ds.nameOf (H::lowTom) == "Low tom", "the Analog machine's conga switch doesn't apply to it");
        setP ("drum_lt_alt", 0.0f);

        // every voice: a normal hit at the knobs' defaults peaks with the Analog machine's levels,
        // and accented hits are louder (page 9: about twice as tall with the knobs centred)
        for (int v = 0; v < H::numVoices; ++v)
        {
            const auto n = play (v, false, 2.0), a = play (v, true, 2.0);
            const float pn = peakOf (n), pa = peakOf (a);
            CHECK (pn > 0.4f && pn < 0.7f && pa > pn * (v == H::rim ? 1.2f : 1.8f) && pa < pn * 2.2f,
                   (ds.nameOf (v) + ": normal peak " + juce::String (pn, 2) + ", accent " + juce::String (pa, 2)).toStdString());
        }

        // Kick: the pitch drops from the attack to ~52 Hz; Tune sets how long the drop takes,
        // Decay how long it rings, Attack how big the click is
        {
            const auto k = play (H::kick, false, 1.0);
            const double early = pitchOf (k, 0.004, 0.016, 60, 300), late = pitchOf (k, 0.12, 0.3, 30, 150);
            CHECK (std::abs (late - 52.0) < 4.0 && early > 1.5 * late,
                   "kick: pitch falls from " + std::to_string ((int) early) + " to " + std::to_string ((int) late) + " Hz");
            knob (H::kick, "tune", 100.0f);
            const double longSweep = pitchOf (play (H::kick, false, 1.0), 0.03, 0.07, 30, 200);
            knob (H::kick, "tune", 0.0f);
            const double shortSweep = pitchOf (play (H::kick, false, 1.0), 0.03, 0.07, 30, 200);
            knob (H::kick, "tune", 50.0f);
            CHECK (longSweep > shortSweep * 1.15, "kick: Tune stretches the pitch drop (" + std::to_string ((int) shortSweep)
                                                   + " -> " + std::to_string ((int) longSweep) + " Hz at 30-70 ms)");
            knob (H::kick, "decay", 0.0f);
            const double dShort = decayOf (play (H::kick, false, 3.0));
            knob (H::kick, "decay", 100.0f);
            const double dLong = decayOf (play (H::kick, false, 3.0));
            knob (H::kick, "decay", 50.0f);
            CHECK (dShort < 0.06 && dLong > 0.6, "kick: Decay " + std::to_string ((int) (dShort * 1000)) + " .. "
                                                  + std::to_string ((int) (dLong * 1000)) + " ms");
            // the click is the pulse generator's negative-going pulse, before the body swings up
            auto dip = [&] (const std::vector<float>& x) { float m = 0; for (int i = 0; i < (int) (0.0008 * fs); ++i) m = std::min (m, x[(size_t) i]); return m; };
            knob (H::kick, "attack", 0.0f);
            const float noClick = dip (play (H::kick, false, 0.1));
            knob (H::kick, "attack", 100.0f);
            const float click = dip (play (H::kick, false, 0.1));
            knob (H::kick, "attack", 50.0f);
            CHECK (click < -0.2f && noClick > -0.05f, "kick: Attack adds the click (" + juce::String (noClick, 2).toStdString()
                                                        + " -> " + juce::String (click, 2).toStdString() + ")");
        }

        // Snare: VCO-1 at ~180 Hz (VCO-2 1.47x above); Tone lengthens the noise; Snappy adds the high noise
        {
            const double f = pitchOf (play (H::snare, false, 0.5), 0.0, 0.04, 100, 400);
            CHECK (f > 170.0 && f < 195.0, "snare: " + std::to_string ((int) f) + " Hz");
            knob (H::snare, "tone", 0.0f);
            const double tShort = decayOf (play (H::snare, false, 1.0));
            knob (H::snare, "tone", 100.0f);
            const double tLong = decayOf (play (H::snare, false, 1.0));
            knob (H::snare, "tone", 50.0f);
            CHECK (tLong > tShort * 1.5, "snare: Tone lengthens the noise (" + std::to_string ((int) (tShort * 1000)) + " -> "
                                          + std::to_string ((int) (tLong * 1000)) + " ms)");
            auto highs = [&] (const std::vector<float>& x) { double e = 0; for (size_t i = 1; i < x.size(); ++i) e += (x[i] - x[i - 1]) * (x[i] - x[i - 1]); return e; };
            knob (H::snare, "snappy", 0.0f);
            const double dull = highs (play (H::snare, false, 0.3));
            knob (H::snare, "snappy", 100.0f);
            const double bright = highs (play (H::snare, false, 0.3));
            knob (H::snare, "snappy", 50.0f);
            CHECK (bright > 2.0 * dull, "snare: Snappy adds high noise");
        }

        // Toms: the body VCO (C19 / C33 / C102) at ~105 / 128 / 157 Hz, Tune moves it, Decay lengthens it
        {
            const double lt = pitchOf (play (H::lowTom, false, 0.5), 0.0, 0.1, 60, 250);
            const double mt = pitchOf (play (H::midTom, false, 0.5), 0.0, 0.1, 60, 250);
            const double ht = pitchOf (play (H::hiTom, false, 0.5), 0.0, 0.1, 60, 250);
            CHECK (lt > 95 && lt < 115 && mt > 117 && mt < 140 && ht > 143 && ht < 172,
                   "toms: " + std::to_string ((int) lt) + " / " + std::to_string ((int) mt) + " / " + std::to_string ((int) ht) + " Hz");
            knob (H::lowTom, "tune", 100.0f);
            const double up = pitchOf (play (H::lowTom, false, 0.5), 0.0, 0.1, 60, 300);
            knob (H::lowTom, "tune", 50.0f);
            CHECK (up > lt * 1.3, "toms: Tune raises the pitch (" + std::to_string ((int) up) + " Hz)");
            knob (H::lowTom, "decay", 100.0f);
            const double dl = decayOf (play (H::lowTom, false, 2.0));
            knob (H::lowTom, "decay", 0.0f);
            const double ds0 = decayOf (play (H::lowTom, false, 2.0));
            knob (H::lowTom, "decay", 50.0f);
            CHECK (dl > 3.0 * ds0, "toms: Decay " + std::to_string ((int) (ds0 * 1000)) + " .. " + std::to_string ((int) (dl * 1000)) + " ms");
        }

        // Rim shot: the three band-passes (~219, 495, 1053 Hz), the 495 strongest after the high-pass; short
        {
            const auto r = play (H::rim, false, 0.3);
            const double f = pitchOf (r, 0.0, 0.012, 150, 1500);
            CHECK (f > 450 && f < 550 && decayOf (r) < 0.02, "rim shot: " + std::to_string ((int) f) + " Hz, "
                                                             + std::to_string ((int) (decayOf (r) * 1000)) + " ms");
        }

        // Clap: band-passed noise around 1 kHz, three quick claps ~10 ms apart then the reverb tail (page 9)
        {
            const auto c = play (H::clap, false, 0.5);
            // each clap starts loud after a quiet moment: at 9.5, 19 and 28.5 ms
            auto energy = [&] (double a, double b) { double e = 0; for (int i = (int) (a * fs); i < (int) (b * fs); ++i) e += c[(size_t) i] * c[(size_t) i]; return e; };
            int bursts = 1;
            for (int k = 1; k <= 3; ++k)
                if (energy (k * 0.0095, k * 0.0095 + 0.0015) > 2.5 * energy (k * 0.0095 - 0.0015, k * 0.0095)) ++bursts;
            const double f = pitchOf (c, 0.0, 0.1, 300, 3000);
            CHECK (bursts == 4 && f > 800 && f < 1400, "clap: " + std::to_string (bursts) + " claps, " + std::to_string ((int) f) + " Hz");
        }

        // Hi-hats: the 6-bit samples; the closed hat is shorter, each decay knob works, and the
        // closed hat cuts the open one (they're one circuit)
        {
            const auto& hat = HybridDrums::rom (0);
            std::set<int> levels;
            bool inRange = true;
            for (auto x : hat) { levels.insert (x); inRange = inRange && x >= -32 && x <= 31; }
            CHECK (hat.size() == 32768 && inRange && levels.size() > 40, "hi-hat ROM: 32768 6-bit samples (" + std::to_string (levels.size()) + " levels)");
            const double oh = decayOf (play (H::openHat, false, 1.5)), ch = decayOf (play (H::closedHat, false, 1.5));
            CHECK (ch < 0.5 * oh, "hats: closed " + std::to_string ((int) (ch * 1000)) + " ms, open " + std::to_string ((int) (oh * 1000)) + " ms");
            knob (H::openHat, "decay", 0.0f);
            const double ohShort = decayOf (play (H::openHat, false, 1.5));
            knob (H::openHat, "decay", 50.0f);
            knob (H::closedHat, "decay", 100.0f);
            const double chLong = decayOf (play (H::closedHat, false, 1.5));
            knob (H::closedHat, "decay", 50.0f);
            CHECK (ohShort < 0.6 * oh && chLong > 1.5 * ch, "hats: the decay knobs work");

            ds.reset();
            const int n = (int) (0.6 * fs), cut = (int) (0.05 * fs);
            std::vector<float> l ((size_t) n), r ((size_t) n);
            ds.trigger (H::openHat, false);
            ds.render (l.data(), r.data(), cut);
            ds.trigger (H::closedHat, false);
            ds.render (l.data() + cut, r.data() + cut, n - cut);
            const auto alone = play (H::openHat, false, 0.6);
            CHECK (at (l, 0.3, 0.4) < 0.05f * at (alone, 0.3, 0.4), "hats: the closed hat cuts the open hat");
        }

        // Hats, crash and ride: Tune raises the pitch (zero crossings per second over the first 40 ms)
        {
            auto zcr = [&] (const std::vector<float>& x)
            {
                int z = 0;
                for (size_t i = 1; i < (size_t) (0.04 * fs); ++i) if ((x[i - 1] < 0) != (x[i] < 0)) ++z;
                return z / 0.04;
            };
            for (int v : { (int) H::openHat, (int) H::closedHat, (int) H::cymbal, (int) H::cowbell })
            {
                knob (v, "tune", 0.0f);
                const double lo = zcr (play (v, false, 0.1));
                knob (v, "tune", 50.0f);
                const double mid = zcr (play (v, false, 0.1));
                knob (v, "tune", 100.0f);
                const double hi = zcr (play (v, false, 0.1));
                knob (v, "tune", 50.0f);
                CHECK (lo < 0.85 * mid && mid < 0.85 * hi, ds.nameOf (v).toStdString() + ": Tune raises the pitch ("
                       + std::to_string ((int) lo) + " / " + std::to_string ((int) mid) + " / " + std::to_string ((int) hi) + " crossings/s)");
            }
        }

        // Crash and ride: Tune speeds up the sample clock, so the sound gets higher and shorter
        {
            for (int v : { (int) H::cymbal, (int) H::cowbell })
            {
                knob (v, "tune", 0.0f);
                const double slow = decayOf (play (v, false, 3.0));
                knob (v, "tune", 100.0f);
                const double fast = decayOf (play (v, false, 3.0));
                knob (v, "tune", 50.0f);
                CHECK (fast < 0.75 * slow, ds.nameOf (v).toStdString() + ": Tune shortens it (" + std::to_string ((int) (slow * 1000))
                                               + " -> " + std::to_string ((int) (fast * 1000)) + " ms)");
            }
        }

        // the same at any sample rate
        {
            DrumSynth d2;
            d2.attach (p.apvts);
            auto playAt = [&] (double rate, int v)
            {
                d2.prepare (rate);
                const int n = (int) (0.5 * rate);
                std::vector<float> l ((size_t) n), r ((size_t) n);
                d2.trigger (v, false);
                d2.render (l.data(), r.data(), n);
                return l;
            };
            bool same = true;
            std::string worst;
            for (int v : { (int) H::kick, (int) H::snare, (int) H::closedHat, (int) H::cymbal })
            {
                const float a = peakOf (playAt (44100.0, v)), b = peakOf (playAt (96000.0, v));
                if (std::abs (a / b - 1.0f) > 0.15f) { same = false; worst += d2.nameOf (v).toStdString() + " "; }
            }
            CHECK (same, "the Hybrid voices peak the same at 44.1 and 96 kHz " + worst);
        }

        // stems: each voice on its own, adding up to the mix
        {
            ds.reset();
            const int n = (int) (0.5 * fs);
            std::vector<float> l ((size_t) n), r ((size_t) n);
            std::vector<std::vector<float>> per ((size_t) H::numVoices, std::vector<float> ((size_t) n));
            float* outs[H::numVoices];
            for (int v = 0; v < H::numVoices; ++v) outs[v] = per[(size_t) v].data();
            ds.trigger (H::kick, false);
            ds.trigger (H::closedHat, false);
            ds.render (l.data(), r.data(), n, outs);
            float err = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                float sum = 0.0f;
                for (auto& x : per) sum += x[(size_t) i];
                err = std::max (err, std::abs (sum - l[(size_t) i]));
            }
            CHECK (peakOf (per[H::kick]) > 0.4f && peakOf (per[H::closedHat]) > 0.3f && peakOf (per[H::snare]) == 0.0f && err < 1.0e-5f,
                   "Hybrid stems: each voice on its own, adding up to the mix");
        }

        // switching machines lets the last hit ring on
        {
            setP ("drum_hybrid", 0.0f);
            ds.reset();
            const int n = (int) (0.3 * fs);
            std::vector<float> l ((size_t) n), r ((size_t) n);
            ds.trigger (H::kick, false);
            ds.render (l.data(), r.data(), 480);
            setP ("drum_hybrid", 1.0f);
            ds.render (l.data() + 480, r.data() + 480, n - 480);
            CHECK (at (l, 0.05, 0.1) > 0.05f && ds.nameOf (H::cowbell) == "Ride", "switching machines lets the last hit ring on");
        }

        // CPU: every voice retriggered every 125 ms for 10 s
        {
            const int n = (int) (10.0 * fs), block = 512;
            std::vector<float> l ((size_t) block), r ((size_t) block);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            for (int i = 0, k = 0; i < n; i += block, ++k)
            {
                if (k % 12 == 0) for (int v = 0; v < H::numVoices; ++v) ds.trigger (v, v % 2 == 0);
                ds.render (l.data(), r.data(), block);
            }
            const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
            CHECK (ms < 800.0, "Hybrid CPU: 10 s of all 11 voices in " + std::to_string ((int) ms) + " ms");
        }
        setP ("drum_hybrid", 0.0f);
    }
}
