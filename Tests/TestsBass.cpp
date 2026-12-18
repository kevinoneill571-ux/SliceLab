#include "TestCommon.h"

// The bass synth
void testBass()
{
    std::cout << "Bass synth\n";
    {
        auto setParam = [] (SliceLabProcessor& p, const char* id, float v)
        {
            auto* param = p.apvts.getParameter (id);
            param->setValueNotifyingHost (param->convertTo0to1 (v));
        };
        auto getParam = [] (SliceLabProcessor& p, const char* id) { return p.apvts.getRawParameterValue (id)->load(); };
        auto run = [] (SliceLabProcessor& p, int blocks, std::function<void (int, juce::MidiBuffer&)> events)
        {
            juce::AudioBuffer<float> out (2, 512), all (2, 512 * blocks);
            for (int k = 0; k < blocks; ++k)
            {
                out.clear();
                juce::MidiBuffer m;
                if (events) events (k, m);
                p.processBlock (out, m);
                for (int c = 0; c < 2; ++c) all.copyFrom (c, k * 512, out, c, 0, 512);
            }
            return all;
        };
        auto rmsOf = [] (const juce::AudioBuffer<float>& b, int fromBlock, int numBlocks)
        {
            return b.getRMSLevel (0, fromBlock * 512, numBlocks * 512);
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

        {
            SliceLabProcessor p;
            fresh (p);
            CHECK (BassSynth::parameterIds (p.apvts).size() >= 50 && p.bassChannel.load() == 16, "bass parameters exist; it listens on MIDI ch 16");
            const auto silent = run (p, 10, nullptr);
            CHECK (silent.getMagnitude (0, 0, silent.getNumSamples()) == 0.0f, "silent until it gets a note");

            const auto out = run (p, 60, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0)  m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
                if (k == 40) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
            });
            CHECK (rmsOf (out, 5, 30) > 0.05f, "a note on ch 16 plays the bass on any page");
            CHECK (rmsOf (out, 50, 10) < 1.0e-4f, "and it stops after note off");

            // pitch: a plain sine (filter open) at A4 should be 440 Hz
            setParam (p, "bass_wave", 3.0f);
            setParam (p, "bass_cutoff", 20000.0f);
            setParam (p, "bass_filterEnv", 0.0f);
            setParam (p, "bass_reso", 0.0f);
            const auto tone = run (p, 100, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 69, 1.0f), 0); });
            int crossings = 0;
            for (int i = 10 * 512 + 1; i < 10 * 512 + (int) SR; ++i)
                if (tone.getSample (0, i - 1) < 0.0f && tone.getSample (0, i) >= 0.0f) ++crossings;
            CHECK (std::abs (crossings - 440) <= 2, "note 69 plays at 440 Hz (" + std::to_string (crossings) + ")");
            run (p, 1, [] (int, juce::MidiBuffer& m) { m.addEvent (juce::MidiMessage::noteOff (16, 69), 0); });

            // mono, last note priority, back to the held note
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 40, 1.0f), 0); });
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 45, 1.0f), 0); });
            CHECK (p.getBassNote() == 45, "mono: the newest key wins");
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 45), 0); });
            CHECK (p.getBassNote() == 40, "letting go goes back to the key still held");
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 40), 0); });
            CHECK (p.getBassNote() == -1, "and off when no key is held");

            // Octave dial: the A key on Live's computer keyboard plays C3 (60); -2 octaves makes it C1
            setParam (p, "bass_octave", -2.0f);
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 60, 1.0f), 0); });
            CHECK (p.getBassNote() == 36, "Octave -2 plays key C3 as C1 (" + std::to_string (p.getBassNote()) + ")");
            setParam (p, "bass_octave", 4.0f);
            run (p, 1, nullptr);
            CHECK (p.getBassNote() == 108, "turning the dial moves the held note too (+4 octaves)");
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 60), 0); });
            CHECK (p.getBassNote() == -1, "note off still stops it");
            setParam (p, "bass_octave", -2.0f);
            bass_presets::apply (p.apvts, { "Deep Sub", true, {} });
            CHECK (juce::roundToInt (getParam (p, "bass_octave")) == -2, "loading a preset keeps your Octave setting");
            setParam (p, "bass_octave", 0.0f);
            bass_presets::apply (p.apvts, { "Init Bass", true, {} });
            setParam (p, "bass_wave", 3.0f);
            setParam (p, "bass_cutoff", 20000.0f);
            setParam (p, "bass_filterEnv", 0.0f);
            setParam (p, "bass_reso", 0.0f);

            // pad routing: only on the Bass page, offset by the pad bank
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (p.getBassNote() == -1, "pads (ch 1) don't play the bass on the sample pages");
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (1, 36), 0); });
            p.viewMode = SliceLabProcessor::kBassPage;
            p.padBank = 1;
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0); });
            CHECK (p.getBassNote() == 52, "on the Bass page, pad 1 in bank B plays E2 (" + std::to_string (p.getBassNote()) + ")");
            p.padBank = 0;
            run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOff (1, 36), 0); });
            CHECK (p.getBassNote() == -1, "note off still stops it after the bank changed");

            // amp decay below 100% fades a held note (measured with Master at 0 dB)
            setParam (p, "master", 0.0f);
            setParam (p, "bass_ampDecay", 10.0f);
            const auto dec = run (p, 120, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 48, 1.0f), 0); });
            CHECK (rmsOf (dec, 1, 4) > 0.05f && rmsOf (dec, 110, 10) < 1.0e-3f, "Amp decay fades out a held note");
            run (p, 1, [] (int, juce::MidiBuffer& m) { m.addEvent (juce::MidiMessage::noteOff (16, 48), 0); });

            // state
            setParam (p, "bass_cutoff", 321.0f);
            p.bassChannel = 9;
            p.bassPresetName = "My bass";
            juce::MemoryBlock st;
            p.getStateInformation (st);
            SliceLabProcessor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            CHECK (std::abs (getParam (q, "bass_cutoff") - 321.0f) < 1.0f && q.bassChannel.load() == 9 && q.bassPresetName == "My bass"
                   && q.viewMode.load() == SliceLabProcessor::kBassPage, "bass settings, channel, preset name and the page are saved");
        }

        // the compressor: on its own settings it beefs the bass up (a little louder, denser, grittier),
        // rather than turning it down
        {
            const auto take = [&] (bool comp, float thresh, float ratio, float output)
            {
                SliceLabProcessor p;
                fresh (p);
                setParam (p, "bass_compOn", comp ? 1.0f : 0.0f);
                setParam (p, "bass_compThresh", thresh);
                setParam (p, "bass_compRatio", ratio);
                setParam (p, "bass_compOutput", output);
                return run (p, 400, [] (int k, juce::MidiBuffer& m)
                {
                    // a bassline: notes of different velocities, some short, some held
                    const int n = k / 25, at = k % 25;
                    const int note = 33 + (n * 5) % 12;
                    const float vel = n % 3 == 0 ? 1.0f : n % 3 == 1 ? 0.55f : 0.8f;
                    if (at == 0) m.addEvent (juce::MidiMessage::noteOn (16, note, vel), 0);
                    if (at == (n % 2 ? 6 : 20)) m.addEvent (juce::MidiMessage::noteOff (16, note), 0);
                });
            };
            const auto stats = [] (const juce::AudioBuffer<float>& b, float& rmsDb, float& peak, float& bright)
            {
                const float* x = b.getReadPointer (0);
                double e = 0.0, d = 0.0;
                peak = 0.0f;
                for (int i = 1; i < b.getNumSamples(); ++i)
                {
                    e += (double) x[i] * x[i];
                    d += (double) (x[i] - x[i - 1]) * (x[i] - x[i - 1]);
                    peak = juce::jmax (peak, std::abs (x[i]));
                }
                rmsDb = (float) (10.0 * std::log10 (e / b.getNumSamples() + 1.0e-20));
                bright = (float) std::sqrt (d / juce::jmax (1.0e-20, e));   // more harmonics: more of the signal in its changes
            };
            const auto off = take (false, -18.0f, 4.0f, 0.0f), on = take (true, -18.0f, 4.0f, 0.0f), hard = take (true, -40.0f, 20.0f, 0.0f);
            float offDb, offPeak, offBright, onDb, onPeak, onBright, hDb, hPeak, hBright;
            stats (off, offDb, offPeak, offBright);
            stats (on, onDb, onPeak, onBright);
            stats (hard, hDb, hPeak, hBright);
            CHECK (onDb - offDb > 1.0f && onDb - offDb < 4.0f && onPeak < 0.5f,
                   "on its own settings the compressor makes the bass a little louder (" + std::to_string (onDb - offDb) + " dB), not quieter");
            CHECK (onBright > offBright * 1.04f && hBright > onBright, "it adds grit (harmonics), more the harder it compresses");
            CHECK (hDb - offDb > -1.5f && hDb - offDb < 4.0f && hPeak < 0.5f,
                   "compressing hard (-40 dB, 20:1) keeps the level (" + std::to_string (hDb - offDb) + " dB) instead of dropping it");
            if (auto path = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); path.isNotEmpty())
                for (auto [buf, name] : { std::pair { &off, "off" }, std::pair { &on, "on" }, std::pair { &hard, "hard" } })
                {
                    juce::File f (path + "-bass-comp-" + name + ".wav");
                    f.deleteFile();
                    juce::WavAudioFormat wav;
                    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (f), SR, 2, 24, {}, 0));
                    if (w != nullptr) w->writeFromAudioSampleBuffer (*buf, 0, buf->getNumSamples());
                    std::cout << "  wrote " << f.getFullPathName() << "\n";
                }
        }

        // worst-case settings stay finite and bounded
        {
            SliceLabProcessor p;
            fresh (p);
            for (auto id : { "bass_chorusOn", "bass_delayOn", "bass_compOn", "bass_hypeOn" }) setParam (p, id, 1.0f);
            setParam (p, "bass_boost", 48.0f); setParam (p, "bass_reso", 100.0f); setParam (p, "bass_drive", 100.0f);
            setParam (p, "bass_delayFeedback", 100.0f); setParam (p, "bass_delayReso", 100.0f); setParam (p, "bass_hypeLow", 100.0f);
            setParam (p, "bass_hypeHigh", 100.0f); setParam (p, "bass_compOutput", 30.0f); setParam (p, "bass_level", 6.0f);
            setParam (p, "bass_sub", 100.0f); setParam (p, "bass_fifth", 100.0f); setParam (p, "bass_pitchMod", 100.0f);
            const auto out = run (p, 600, [] (int k, juce::MidiBuffer& m)
            {
                if (k % 40 == 0) m.addEvent (juce::MidiMessage::noteOn (16, 24 + (k / 40) * 5, 1.0f), 0);
                if (k % 40 == 30) m.addEvent (juce::MidiMessage::noteOff (16, 24 + (k / 40) * 5), 0);
            });
            bool finite = true;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < out.getNumSamples(); ++i) finite = finite && std::isfinite (out.getSample (c, i));
            // every gain at full adds up to about +48 dB, so it's loud, but it mustn't run away
            const float early = out.getMagnitude (0, 100 * 512), late = out.getMagnitude (500 * 512, 100 * 512);
            CHECK (finite && late < early * 2.0f + 1.0f && late < 300.0f,
                   "every effect at full stays finite and doesn't run away (peak " + std::to_string (out.getMagnitude (0, out.getNumSamples())) + ")");
        }

        // presets
        {
            SliceLabProcessor p;
            fresh (p);
            int good = 0, total = 0;
            for (const auto& e : bass_presets::list())
            {
                if (! e.factory) continue;
                ++total;
                bass_presets::apply (p.apvts, e);
                const auto out = run (p, 40, [] (int k, juce::MidiBuffer& m)
                {
                    if (k == 0)  m.addEvent (juce::MidiMessage::noteOn (16, 36, 0.9f), 0);
                    if (k == 20) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                });
                const float peak = out.getMagnitude (0, out.getNumSamples());
                if (peak > 0.02f && peak < 4.0f) ++good;
                else std::cout << "    preset " << e.name << " peak " << peak << "\n";
                run (p, 200, nullptr);   // let the delay die away
            }
            CHECK (total >= 10 && good == total, "all " + std::to_string (total) + " factory presets play at a sane level");

            bass_presets::apply (p.apvts, { "Acid Line", true, {} });
            CHECK (getParam (p, "bass_reso") > 80.0f && getParam (p, "bass_retrig") < 0.5f && std::abs (getParam (p, "bass_hp") - 10.0f) < 0.01f,
                   "a preset sets its values and resets the rest");

            auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("slicelab_bass_test");
            dir.createDirectory();
            auto f = dir.getChildFile ("Wobble.slbass");
            f.replaceWithText ("<SLICELAB_BASS name=\"Wobble\" bass_cutoff=\"555\" bass_wave=\"2\"/>");
            CHECK (bass_presets::loadFile (p.apvts, f) == "Wobble" && std::abs (getParam (p, "bass_cutoff") - 555.0f) < 1.0f
                   && std::abs (getParam (p, "bass_reso") - 20.0f) < 0.01f, "a preset file loads (missing values go to defaults)");
            dir.deleteRecursively();
        }

        // LFO
        {
            SliceLabProcessor p;
            fresh (p);
            bool allExist = true;
            for (const auto& t : BassSynth::lfoTargets()) allExist = allExist && p.apvts.getParameter (t.id) != nullptr;
            CHECK (allExist && BassSynth::lfoTargets().size() >= 40, "every LFO target is a bass parameter");

            // a slow square LFO on Level: loud for half a cycle, quiet for the other half
            setParam (p, "bass_lfoSync", 0.0f);
            setParam (p, "bass_lfoRate", 1.0f);
            setParam (p, "bass_lfoShape", 4.0f);
            setParam (p, "bass_lfoRetrig", 1.0f);
            auto hold = [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0); };
            const auto plain = run (p, 86, hold);
            const float plainRatio = rmsOf (plain, 5, 30) / juce::jmax (1.0e-6f, rmsOf (plain, 50, 30));
            p.bassUiNote (36, 0.0f); run (p, 40, nullptr);

            setParam (p, "bass_lfoTarget1", (float) BassSynth::lfoTargetIndex ("bass_level"));
            setParam (p, "bass_lfoAmount1", 100.0f);
            const auto moved = run (p, 86, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                if (k == 1) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
            });
            const float movedRatio = rmsOf (moved, 6, 30) / juce::jmax (1.0e-6f, rmsOf (moved, 51, 30));
            CHECK (plainRatio > 0.8f && plainRatio < 1.25f, "unmapped, the LFO leaves the sound alone (" + std::to_string (plainRatio) + ")");
            CHECK (movedRatio > 8.0f, "mapped to Level, a square LFO makes it loud then quiet (" + std::to_string (movedRatio) + ")");
            CHECK (std::abs (getParam (p, "bass_level")) < 0.001f, "the Level knob itself stays where it was");

            setParam (p, "bass_lfoAmount1", -100.0f);
            const auto flipped = run (p, 86, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                if (k == 1) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
            });
            CHECK (rmsOf (flipped, 6, 30) < rmsOf (flipped, 51, 30) * 0.125f, "a negative amount moves it the other way");
            CHECK (p.getBassSynth().getLfoPhase (0) > 0.9f || p.getBassSynth().getLfoPhase (0) < 0.1f, "Retrig restarts the cycle with each note");

            setParam (p, "bass_lfoDepth", 0.0f);
            const auto none = run (p, 86, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                if (k == 1) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
            });
            const float noneRatio = rmsOf (none, 6, 30) / juce::jmax (1.0e-6f, rmsOf (none, 51, 30));
            CHECK (noneRatio > 0.8f && noneRatio < 1.25f, "Depth 0 stops the LFO moving anything");

            // LFO 2 on its own does the same
            setParam (p, "bass_lfoTarget1", 0.0f);
            setParam (p, "bass_lfo2Sync", 0.0f);
            setParam (p, "bass_lfo2Rate", 1.0f);
            setParam (p, "bass_lfo2Shape", 4.0f);
            setParam (p, "bass_lfo2Retrig", 1.0f);
            setParam (p, "bass_lfo2Target1", (float) BassSynth::lfoTargetIndex ("bass_level"));
            setParam (p, "bass_lfo2Amount1", 100.0f);
            const auto second = run (p, 86, [] (int k, juce::MidiBuffer& m)
            {
                if (k == 0) m.addEvent (juce::MidiMessage::noteOff (16, 36), 0);
                if (k == 1) m.addEvent (juce::MidiMessage::noteOn (16, 36, 1.0f), 0);
            });
            const float secondRatio = rmsOf (second, 6, 30) / juce::jmax (1.0e-6f, rmsOf (second, 51, 30));
            CHECK (secondRatio > 8.0f, "LFO 2 moves its own target (" + std::to_string (secondRatio) + ")");
            setParam (p, "bass_lfo2Target1", 0.0f);

            // mapping from the page: first free slot, undo takes it back, unmapping clears it
            setParam (p, "bass_lfoTarget1", 0.0f);
            p.viewMode = SliceLabProcessor::kBassPage;
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            BassView* bv = nullptr;
            for (auto* c : ed->getChildren()) if ((bv = dynamic_cast<BassView*> (c)) != nullptr) break;
            CHECK (bv != nullptr, "the Bass page is there");
            if (bv != nullptr)
            {
                setParam (p, "bass_lfoAmount1", -20.0f);
                CHECK (bv->mapToLfo (0, "bass_cutoff") && juce::roundToInt (getParam (p, "bass_lfoTarget1")) == BassSynth::lfoTargetIndex ("bass_cutoff")
                       && std::abs (getParam (p, "bass_lfoAmount1") - 50.0f) < 0.01f, "Map puts LP cutoff in slot 1 at 50%");
                bv->mapToLfo (0, "bass_reso");
                CHECK (juce::roundToInt (getParam (p, "bass_lfoTarget2")) == BassSynth::lfoTargetIndex ("bass_reso"), "the next target goes in slot 2");
                bv->mapToLfo (0, "bass_cutoff");
                CHECK (juce::roundToInt (getParam (p, "bass_lfoTarget3")) == 0, "mapping the same knob twice doesn't take another slot");
                p.undo();
                CHECK (juce::roundToInt (getParam (p, "bass_lfoTarget2")) == 0 && juce::roundToInt (getParam (p, "bass_lfoTarget1")) > 0, "undo takes a mapping back");
                bv->unmapLfo (0, "bass_cutoff");
                CHECK (juce::roundToInt (getParam (p, "bass_lfoTarget1")) == 0, "removing a mapping frees its slot");
                for (const char* id : { "bass_cutoff", "bass_reso", "bass_drive", "bass_sub" }) bv->mapToLfo (0, id);
                CHECK (! bv->mapToLfo (0, "bass_fifth"), "only 4 things at once");
                CHECK (! bv->mapToLfo (0, "bass_chorusOn"), "on/off buttons aren't LFO targets");
                bv->mapToLfo (1, "bass_cutoff");
                CHECK (juce::roundToInt (getParam (p, "bass_lfo2Target1")) == BassSynth::lfoTargetIndex ("bass_cutoff")
                       && juce::roundToInt (getParam (p, "bass_lfoTarget1")) == BassSynth::lfoTargetIndex ("bass_cutoff"),
                       "LFO 2 has its own slots: it can move a knob LFO 1 already moves");
                bv->mapToLfo (1, "bass_fifth");
                CHECK (juce::roundToInt (getParam (p, "bass_lfo2Target2")) == BassSynth::lfoTargetIndex ("bass_fifth"), "LFO 2 takes targets LFO 1 has no room for");
                bv->unmapLfo (1, "bass_cutoff");
                CHECK (juce::roundToInt (getParam (p, "bass_lfo2Target1")) == 0 && juce::roundToInt (getParam (p, "bass_lfoTarget1")) > 0,
                       "removing it from LFO 2 leaves LFO 1's mapping");
                bv->setMapping (0);
                CHECK (bv->isMapping(), "Map turns mapping mode on");
                bv->showFx (true);
                CHECK (! bv->isMapping(), "switching to FX ends mapping mode");
            }
        }

        // the Rec menu's take length, through the editor's Rec as you'd press it: a 4-bar take, then a 1-bar one
        {
            SliceLabProcessor p;
            fresh (p);
            p.viewMode = SliceLabProcessor::kBassPage;
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            ed->setSize (1343, 839);
            auto* sle = dynamic_cast<SliceLabEditor*> (ed.get());
            if (sle != nullptr) sle->setTouchLayout (true);
            juce::Button* rec = nullptr;
            for (auto* c : ed->getChildren())
                if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getButtonText() == "Rec") rec = b;
            BassView* bv = nullptr;
            for (auto* c : ed->getChildren()) if ((bv = dynamic_cast<BassView*> (c)) != nullptr) break;
            CHECK (rec != nullptr && bv != nullptr, "the Bass page's Rec");
            if (rec != nullptr && bv != nullptr)
            {
                auto& sq = p.getSequencerUnlocked();
                juce::AudioBuffer<float> io (2, 512);
                const auto take = [&] (int note)
                {
                    rec->onClick();
                    const int atStart = sq.bassWork.length;
                    juce::MidiBuffer none;
                    for (int b = 0; b < 2000 && sq.getTakeState() != seq::TakeState::recording; ++b) { io.clear(); p.processBlock (io, none); bv->tick(); }
                    juce::MidiBuffer d, u;
                    d.addEvent (juce::MidiMessage::noteOn (16, note, 1.0f), 0);
                    u.addEvent (juce::MidiMessage::noteOff (16, note), 0);
                    io.clear(); p.processBlock (io, d);
                    for (int b = 0; b < 20; ++b) { io.clear(); p.processBlock (io, none); bv->tick(); }
                    io.clear(); p.processBlock (io, u);
                    p.drainRecordedHits();
                    bv->tick();
                    rec->onClick();   // Rec again: stop
                    p.drainRecordedHits();
                    bv->tick();
                    return atStart;
                };
                sq.takeBars = 4;
                const int first = take (40);
                CHECK (first == 64 && sq.bassWork.length == 64, "a 4-bar take: a 4-bar pattern (" + std::to_string (sq.bassWork.length) + ")");
                {
                    const SliceLabProcessor::HistoryEdit edit (p);   // as the Rec menu sets it
                    sq.takeBars = 1;
                }
                const int second = take (45);
                const int slot = sq.bassWorkFrom.load();
                CHECK (second == 16 && sq.bassWork.length == 16 && slot >= 0 && sq.patterns[(size_t) slot].length == 16,
                       "then a 1-bar take: a new 1-bar pattern (at Rec " + std::to_string (second) + ", after "
                       + std::to_string (sq.bassWork.length) + ", saved " + std::to_string (slot >= 0 ? sq.patterns[(size_t) slot].length : -1) + ")");
            }
        }

        // SliceBox's touch layout: the Bass page's step row shows one bar at a time, picked with the bar pager
        // as on the Drums page; one bar past the end is offered, and a note there lengthens the pattern
        {
            SliceLabProcessor p;
            fresh (p);
            p.viewMode = SliceLabProcessor::kBassPage;
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            ed->setSize (1343, 839);
            auto* sle = dynamic_cast<SliceLabEditor*> (ed.get());
            BassView* bv = nullptr;
            for (auto* c : ed->getChildren()) if ((bv = dynamic_cast<BassView*> (c)) != nullptr) break;
            CHECK (sle != nullptr && bv != nullptr, "touch layout: the Bass page");
            if (sle != nullptr && bv != nullptr)
            {
                auto& strip = bv->getSteps();
                CHECK (! strip.isOneBar() && ! strip.getBarPager().isVisible(), "the plugin keeps its 1-16 / 17-32 ... buttons");
                const int plainHeight = strip.getHeight();
                sle->setTouchLayout (true);
                auto& cells = strip.getCells();
                auto& pager = strip.getBarPager();
                const auto& s = p.getSequencer();
                const int len = s.pattern().length, bars = (len + 15) / 16;
                CHECK (strip.isOneBar() && pager.isVisible() && cells.pages == std::vector<int> { 0 }
                       && pager.numBars() == juce::jmin (16, bars + 1) && strip.getHeight() >= plainHeight,
                       "the touch layout shows bar 1 of " + std::to_string (bars) + ", with one more to add");
                CHECK (cells.getHeight() >= 70, "its steps are tall enough for a finger (" + std::to_string (cells.getHeight()) + ")");
                for (int i = 0; i < bars; ++i) pager.next.onClick();
                CHECK (cells.pages == std::vector<int> { bars } && pager.getBar() == bars && ! pager.next.isEnabled(),
                       "▶ steps to the bar past the end, and no further");
                cells.toggleStep (bars * 16 + 2);
                const auto* lane = [&s]() -> const seq::Lane*
                {
                    for (const auto& l : s.pattern().lanes) if (l.kind == seq::LaneKind::bass) return &l;
                    return nullptr;
                }();
                CHECK (s.pattern().length > bars * 16 && lane != nullptr && lane->steps[(size_t) (bars * 16 + 2)].on
                       && cells.pages == std::vector<int> { bars },
                       "a note in the bar past the end lengthens the pattern to reach it, as on the Drums page");
                pager.prev.onClick();
                CHECK (cells.pages == std::vector<int> { bars - 1 }, "◀ the bar before");
                pager.follow.setToggleState (true, juce::dontSendNotification);
                const int other = pager.getBar() == 0 ? 1 : 0;
                CHECK (pager.followBar (other * 16 + 2, s.pattern().length) == other
                       && pager.followBar (pager.getBar() * 16 + 2, s.pattern().length) == -1, "Follow shows the bar playing");
                pager.follow.setToggleState (false, juce::dontSendNotification);
                sle->setTouchLayout (false);
                CHECK (! strip.isOneBar() && ! pager.isVisible() && strip.getHeight() == plainHeight, "and back for the plugin");
            }
        }

        // the Bass page's step row: draw notes, select one, a key sets its pitch, recorded notes go on the grid
        {
            SliceLabProcessor p;
            fresh (p);
            p.viewMode = SliceLabProcessor::kBassPage;
            p.editSequencer ([] (seq::Sequencer& s)
            {
                // the pattern on screen holds drums: bass notes must start their own pattern
                s.patterns[0].lanes = seq::Sequencer::defaultLanes();
                s.patterns[0].lanes[1].steps[0].on = true;
            }, false);
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            ed->setSize (1100, 880);
            BassView* bv = nullptr;
            for (auto* c : ed->getChildren()) if ((bv = dynamic_cast<BassView*> (c)) != nullptr) break;
            BassSteps* strip = nullptr;
            if (bv) for (auto* c : bv->getChildren()) if ((strip = dynamic_cast<BassSteps*> (c)) != nullptr) break;
            StepCells* cells = nullptr;
            if (strip) for (auto* c : strip->getChildren()) if ((cells = dynamic_cast<StepCells*> (c)) != nullptr) break;
            CHECK (cells != nullptr && cells->getWidth() > 200 && cells->getHeight() > 20, "the Bass page has a step row");
            if (cells != nullptr)
            {
                auto& s = p.getSequencerUnlocked();
                const auto cellPoint = [cells] (int step)
                {
                    const float w = (float) cells->getWidth() / 16.0f;
                    return juce::Point<float> (w * (float) step + w * 0.5f - 6.0f, 10.0f);
                };
                const auto mouse = [cells] (juce::Point<float> pt, bool down)
                {
                    const auto time = juce::Time::getCurrentTime();
                    const juce::MouseEvent ev (juce::Desktop::getInstance().getMainMouseSource(), pt, juce::ModifierKeys::leftButtonModifier,
                                               {}, {}, {}, {}, {}, cells, cells, time, pt, time, 1, false);
                    if (down) cells->mouseDown (ev); else cells->mouseUp (ev);
                };
                const auto click = [&] (int step) { mouse (cellPoint (step), true); mouse (cellPoint (step), false); };
                const auto bassLane = [&s]() -> const seq::Lane*
                {
                    for (const auto& l : s.pattern().lanes) if (l.kind == seq::LaneKind::bass) return &l;
                    return nullptr;
                };

                click (0);
                const auto* lane = bassLane();
                CHECK (&s.pattern() == &s.bassWork && lane != nullptr && lane->steps[0].on && lane->steps[0].note == 36
                       && seq::partsOf (s.patterns[0]).size() == 1 && seq::partsOf (s.patterns[0]).front().kind == seq::RowKind::drums,
                       "a bass note goes into the Bass page's working pattern and leaves the drum pattern alone");
                CHECK (cells->getSelectedStep() == 0, "a new note is selected");
                CHECK (cells->keyPitch (43) && bassLane()->steps[0].note == 43, "a key played sets the selected note's pitch");
                click (4);
                CHECK (bassLane()->steps[4].on && bassLane()->steps[4].note == 43 && cells->getSelectedStep() == 4,
                       "the next note takes the pitch before it and is selected");
                click (0);
                CHECK (bassLane()->steps[0].on && cells->getSelectedStep() == 0, "the first click on a note selects it, without removing it");
                click (0);
                CHECK (! bassLane()->steps[0].on && cells->getSelectedStep() < 0, "a second click removes it");
                CHECK (! cells->keyPitch (50), "with nothing selected a key changes nothing");

                // a recorded note: played timing and hold; changing its pitch puts it on the grid
                p.editSequencer ([] (seq::Sequencer& sq)
                {
                    for (auto& l : sq.pattern().lanes)
                        if (l.kind == seq::LaneKind::bass)
                        {
                            l.steps[8].on = true;
                            l.steps[8].note = 40;
                            seq::StepHit hit;
                            hit.step = 8; hit.phase = 0.3; hit.holdBeats = 0.5; hit.note = 40; hit.velocity = 0.7f;
                            l.addHit (hit);
                        }
                }, false);
                click (8);
                CHECK (cells->getSelectedStep() == 8 && bassLane()->hitsAt (8).size() == 1, "selecting a recorded note keeps its timing");
                cells->keyPitch (45);
                CHECK (bassLane()->hitsAt (8).empty() && bassLane()->steps[8].note == 45 && bassLane()->steps[8].ties == 2,
                       "re-pitching a recorded note puts it on the grid, keeping its length (2 steps)");
                p.undo();
                CHECK (bassLane()->hitsAt (8).size() == 1 && bassLane()->steps[8].note == 40, "undo brings the recorded note back");

                // a key or pad on the bass channel counts as a key press for the step row
                int note = -1;
                const uint32_t before = p.getBassKeyPresses (note);
                run (p, 2, [] (int k, juce::MidiBuffer& m) { if (k == 0) m.addEvent (juce::MidiMessage::noteOn (16, 38, (juce::uint8) 100), 0); });
                const uint32_t after = p.getBassKeyPresses (note);
                CHECK (after == before + 1 && note == 38, "a bass key press reaches the step row");

                // the page buttons: past the end of the pattern they lengthen it
                std::vector<juce::TextButton*> pg;
                for (auto* c : strip->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText().contains ("-")) pg.push_back (b);
                const auto shown = [&] { juce::String t; for (auto* b : pg) t << (b->getToggleState() ? "1" : "0"); return t; };
                const int notesBefore = (int) std::count_if (bassLane()->steps.begin(), bassLane()->steps.end(), [] (const seq::Step& st) { return st.on; });
                CHECK (pg.size() == 4 && s.pattern().length == 16 && pg[1]->isEnabled() && pg[3]->isEnabled() && shown() == "1000",
                       "a 16-step bassline: 17-32 to 49-64 can be pressed, to lengthen it");
                pg[1]->onClick();
                CHECK (s.pattern().length == 32 && shown() == "1100"
                       && (int) std::count_if (bassLane()->steps.begin(), bassLane()->steps.end(), [] (const seq::Step& st) { return st.on; }) == notesBefore,
                       "17-32 makes it 32 steps and shows them, keeping its notes: " + juce::String (s.pattern().length) + " " + shown());
                pg[1]->onClick();
                CHECK (s.pattern().length == 32 && shown() == "1000", "pressed again it hides them, as before (the length stays)");
                pg[1]->onClick();
                CHECK (s.pattern().length == 32 && shown() == "1100", "and shows them again");
                pg[3]->onClick();
                CHECK (s.pattern().length == 64 && shown() == "1111", "49-64 makes it 64 steps: " + shown());
                p.undo();
                strip->tick();
                CHECK (s.pattern().length == 32, "one Undo takes it back to 32");
            }
        }

        if (auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("SLICELAB_SNAPSHOT", {}); snapshotPath.isNotEmpty())
        {
            SliceLabProcessor sp;
            fresh (sp);
            sp.viewMode = SliceLabProcessor::kBassPage;
            sp.padBank = 0;
            setParam (sp, "bass_sub", 30.0f);
            sp.editSequencer ([] (seq::Sequencer& sq)
            {
                auto& pat = sq.pattern();
                pat.lanes.clear();
                pat.length = 32;
                seq::Lane l;
                l.kind = seq::LaneKind::bass;
                const int notes[][3] { { 0, 36, 2 }, { 3, 36, 1 }, { 4, 48, 1 }, { 6, 39, 1 }, { 8, 41, 3 }, { 12, 43, 1 }, { 14, 46, 1 } };
                for (auto& n : notes) { l.steps[(size_t) n[0]].on = true; l.steps[(size_t) n[0]].note = (uint8_t) n[1]; l.steps[(size_t) n[0]].ties = (uint8_t) n[2]; }
                seq::StepHit hit; hit.step = 6; hit.phase = 0.2; hit.holdBeats = 0.25; hit.note = 39;
                l.addHit (hit);
                pat.lanes.push_back (l);
            }, false);
            std::unique_ptr<juce::AudioProcessorEditor> ed (sp.createEditor());
            ed->setSize (1100, 880);
            auto snap = [&] (const juce::String& suffix)
            {
                const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
                juce::File f (snapshotPath + suffix + ".png");
                f.deleteFile();
                juce::FileOutputStream fos (f);
                juce::PNGImageFormat().writeImageToStream (img, fos);
                std::cout << "  wrote snapshot " << f.getFullPathName() << "\n";
            };
            for (auto* c : ed->getChildren())
                if (auto* bv = dynamic_cast<BassView*> (c)) { bv->mapToLfo (0, "bass_cutoff"); bv->mapToLfo (0, "bass_delayMix"); bv->mapToLfo (1, "bass_reso"); bv->mapToLfo (1, "bass_cutoff"); bv->tick(); }
            snap ("_bass");
            for (auto* c : ed->getChildren())
                if (auto* bv = dynamic_cast<BassView*> (c)) { bv->setMapping (0); }
            snap ("_bassmap");
            for (auto* c : ed->getChildren())
                if (auto* bv = dynamic_cast<BassView*> (c)) { bv->showFx (true); bv->tick(); }
            snap ("_bassfx");
        }
    }
}
