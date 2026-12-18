#include "TestCommon.h"

// Stem export
void testStems()
{
    std::cout << "Stem export\n";
    {
        struct Head : juce::AudioPlayHead
        {
            double ppq = 0.0, bpm = 120.0;
            bool playing = true;
            juce::Optional<PositionInfo> getPosition() const override
            {
                PositionInfo i;
                i.setBpm (bpm);
                i.setPpqPosition (ppq);
                i.setPpqPositionOfLastBarStart (std::floor (ppq / 4.0) * 4.0);
                i.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
                i.setIsPlaying (playing);
                return i;
            }
        };
        auto prepare = [] (SliceLabProcessor& p, double rate)
        {
            p.setPlayConfigDetails (0, 2, rate, 512);
            auto layout = p.getBusesLayout();
            for (auto& in : layout.inputBuses) in = juce::AudioChannelSet::disabled();
            p.setBusesLayout (layout);
            p.prepareToPlay (rate, 512);
        };
        auto readWav = [] (const juce::File& f, double* rate = nullptr, int* bits = nullptr, bool* isFloat = nullptr)
        {
            juce::WavAudioFormat wav;
            juce::AudioBuffer<float> b;
            if (auto r = std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (f.createInputStream().release(), true)))
            {
                b.setSize ((int) r->numChannels, (int) r->lengthInSamples);
                r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
                if (rate != nullptr) *rate = r->sampleRate;
                if (bits != nullptr) *bits = (int) r->bitsPerSample;
                if (isFloat != nullptr) *isFloat = r->usesFloatingPointData;
            }
            return b;
        };
        auto firstAbove = [] (const juce::AudioBuffer<float>& b, float th)
        {
            for (int i = 0; i < b.getNumSamples(); ++i)
                if (std::abs (b.getSample (0, i)) > th) return i;
            return -1;
        };
        auto byName = [] (const juce::Array<juce::File>& files, const juce::String& part)
        {
            for (const auto& f : files) if (f.getFileName().contains (part)) return f;
            return juce::File();
        };

        // a program to chop: a 0.3 s sine as one slice
        auto makeSet = [] (SliceLabProcessor& p)
        {
            SampleData d;
            d.audio = makeSine (440.0, 13230);
            d.sampleRate = SR;
            d.name = "Keys";
            Slice sl; sl.start = 0; sl.end = 13230;
            d.slices.push_back (sl);
            p.addProgramFromAudio (d, "Keys");
            p.editSequencer ([] (seq::Sequencer& s)
            {
                auto& lanes = s.pattern().lanes;
                for (auto& l : lanes) l.clear();
                for (int i : { 0, 4, 8, 12 }) lanes[1].steps[(size_t) i].on = true;       // kick
                for (int i : { 4, 12 }) lanes[2].steps[(size_t) i].on = true;             // snare
                for (int i = 0; i < 16; i += 2) lanes[11].steps[(size_t) i].on = true;    // closed hat
                lanes[10].steps[15].on = true;                                             // open hat on the last step: rings past the end
                seq::Lane chop;
                chop.kind = seq::LaneKind::chop;
                chop.index = 0;
                chop.steps[2].on = true;
                lanes.push_back (chop);
            });
        };

        const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("SliceLabStemTest");
        tmp.deleteRecursively();

        SliceLabProcessor src;
        prepare (src, SR);
        makeSet (src);
        const auto list = stems::patternStems (src, 0, true);
        CHECK (list.size() == 5 && list.back() == SliceLabProcessor::stemSampler && src.getStemName (list.back()) == "Keys"
                 && src.getStemName (SliceLabProcessor::stemDrumVoice0) == "Analog Kick"
                 && src.getStemName (SliceLabProcessor::stemHybridVoice0) == "Hybrid Kick",
               "the pattern's stems: kick, snare, open hat, closed hat and the program's chops (" + std::to_string (list.size()) + ")");

        std::array<juce::String, stems::mixIndex + 1> names;
        for (int k = 0; k <= stems::mixIndex; ++k) names[(size_t) k] = src.getStemName (k);

        stems::Settings st;
        st.bars = 1;
        st.bpm = 120.0;
        st.sampleRate = 48000.0;
        st.mix = true;
        st.folder = tmp;
        auto copy = src.createRenderCopy();
        const auto r = stems::renderPattern (*copy, st, names);
        CHECK (r.error.isEmpty() && r.files.size() == 6, "renders 5 stems and the mix (" + std::to_string (r.files.size()) + " files) "
                                                          + r.error.toStdString());
        CHECK (r.folder.getFileName() == "Pattern 01 - 1 bar - 120 BPM" && byName (r.files, "01 Analog Kick.wav").existsAsFile()
                 && byName (r.files, "05 Keys.wav").existsAsFile() && byName (r.files, "00 Full mix.wav").existsAsFile(),
               "files are named and numbered: " + r.folder.getFileName().toStdString() + " / " + [&] { juce::StringArray n; for (auto& f : r.files) n.add (f.getFileName()); return n.joinIntoString (", "); }().toStdString());

        double rate = 0; int bits = 0; bool isFloat = false;
        const auto kick = readWav (byName (r.files, "Kick"), &rate, &bits, &isFloat);
        CHECK (rate == 48000.0 && bits == 32 && isFloat && kick.getNumChannels() == 2,
               "WAV, 48 kHz, 32-bit float, stereo");
        CHECK (kick.getNumSamples() == 96000, "loop-ready: exactly 1 bar at 120 BPM (96000 samples, got " + std::to_string (kick.getNumSamples()) + ")");
        const int kickStart = firstAbove (kick, 1.0e-3f);
        CHECK (kickStart >= 0 && kickStart < 10, "the kick starts on the downbeat (" + std::to_string (kickStart) + ")");
        const auto snare = readWav (byName (r.files, "Snare"));
        const int snareStart = firstAbove (snare, 1.0e-3f);
        CHECK (std::abs (snareStart - 24000) < 30, "the snare lands on beat 2 (" + std::to_string (snareStart) + ")");
        const auto keys = readWav (byName (r.files, "Keys"));
        const int keysStart = firstAbove (keys, 1.0e-3f);
        CHECK (std::abs (keysStart - 12000) < 30 && kick.getMagnitude (0, 0, 96000) > 0.05f,
               "the chop lands on step 3 (" + std::to_string (keysStart) + ")");

        // the stems add up to the mix
        const auto mix = readWav (byName (r.files, "Full mix"));
        juce::AudioBuffer<float> sum (2, 96000);
        sum.clear();
        for (const auto& f : r.files)
            if (! f.getFileName().contains ("Full mix"))
            {
                const auto b = readWav (f);
                for (int c = 0; c < 2; ++c) sum.addFrom (c, 0, b, c, 0, 96000);
            }
        float maxDiff = 0.0f;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 96000; ++i) maxDiff = juce::jmax (maxDiff, std::abs (sum.getSample (c, i) - mix.getSample (c, i)));
        CHECK (maxDiff < 1.0e-5f, "the stems add up to the full mix (max difference " + std::to_string (maxDiff) + ")");

        // what's rendered is what plays: the same pattern played live at 48 kHz (from a fresh copy)
        {
            auto live = src.createRenderCopy();
            prepare (*live, 48000.0);
            Head h;
            live->setPlayHead (&h);
            juce::AudioBuffer<float> out (2, 512), all (2, 96000 + 48000 * 3);
            all.clear();
            juce::MidiBuffer none;
            for (int pos = 0; pos < all.getNumSamples(); pos += 512)
            {
                const int n = juce::jmin (512, all.getNumSamples() - pos, pos < 96000 ? 96000 - pos : 512);
                h.playing = pos < 96000;
                h.ppq = pos * 120.0 / 60.0 / 48000.0;
                out.setSize (2, n, false, false, true);
                out.clear();
                live->processBlock (out, none);
                for (int c = 0; c < 2; ++c) all.copyFrom (c, pos, out, c, 0, n);
                if (n < 512) pos -= 512 - n;
            }
            live->setPlayHead (nullptr);
            // fold the tail onto the start, as loop-ready does
            for (int c = 0; c < 2; ++c)
                for (int i = 96000; i < all.getNumSamples(); ++i) all.addSample (c, (i - 96000) % 96000, all.getSample (c, i));
            float d = 0.0f;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 96000; ++i) d = juce::jmax (d, std::abs (all.getSample (c, i) - mix.getSample (c, i)));
            CHECK (d < 1.0e-6f, "the rendered mix is the same, sample for sample, as SliceLab playing it (max difference " + std::to_string (d) + ")");
        }

        // loop-ready = the "with tail" render with its tail folded back onto the start
        {
            auto s2 = st;
            s2.loopReady = false;
            s2.mix = false;
            auto c2 = src.createRenderCopy();
            const auto r2 = stems::renderPattern (*c2, s2, names);
            const auto oh = readWav (byName (r2.files, "Open hat"));
            const auto ohLoop = readWav (byName (r.files, "Open hat"));
            CHECK (oh.getNumSamples() > 96000 + 4800 && oh.getNumSamples() < 96000 + 48000 * 10,
                   "with tail: the open hat rings on past the bar (" + std::to_string (oh.getNumSamples()) + " samples)");
            float d = 0.0f;
            for (int i = 0; i < 96000; ++i)
            {
                const float folded = oh.getSample (0, i) + (96000 + i < oh.getNumSamples() ? oh.getSample (0, 96000 + i) : 0.0f);
                d = juce::jmax (d, std::abs (folded - ohLoop.getSample (0, i)));
            }
            CHECK (d < 1.0e-6f && ohLoop.getMagnitude (0, 0, 2000) > 1.0e-3f,
                   "loop-ready: the tail that rings past the end is mixed back onto the start");
        }

        // 24-bit, 44.1 kHz, drums as one stem, an unticked stem
        {
            auto s3 = st;
            s3.bitDepth = 24;
            s3.sampleRate = 44100.0;
            s3.drumsPerVoice = false;
            s3.mix = false;
            s3.skip[(size_t) SliceLabProcessor::stemSampler] = true;
            auto c3 = src.createRenderCopy();
            const auto r3 = stems::renderPattern (*c3, s3, names);
            double rate3 = 0; int bits3 = 0; bool float3 = true;
            const auto d3 = readWav (byName (r3.files, "Drums"), &rate3, &bits3, &float3);
            CHECK (r3.files.size() == 1 && rate3 == 44100.0 && bits3 == 24 && ! float3 && d3.getNumSamples() == 88200,
                   "24-bit at 44.1 kHz, drums in one stem, unticked stems left out (" + std::to_string (r3.files.size()) + " files)");
        }

        // an empty pattern exports nothing (and leaves no folder)
        {
            SliceLabProcessor e;
            prepare (e, SR);
            e.editSequencer ([] (seq::Sequencer& s) { for (auto& l : s.pattern().lanes) l.clear(); });
            auto ce = e.createRenderCopy();
            const auto re = stems::renderPattern (*ce, st, names);
            CHECK (re.files.isEmpty() && re.error.isNotEmpty() && ! re.folder.exists(), "an empty pattern: no files, and it says so");
        }

        // the stem tap doesn't change what Live hears
        {
            auto a = src.createRenderCopy(), b = src.createRenderCopy();
            prepare (*a, SR);
            prepare (*b, SR);
            b->setStemTap (true, 512);
            Head ha, hb;
            a->setPlayHead (&ha);
            b->setPlayHead (&hb);
            float d = 0.0f;
            juce::AudioBuffer<float> oa (2, 512), ob (2, 512);
            juce::MidiBuffer none;
            for (int k = 0; k < 200; ++k)
            {
                oa.clear(); ob.clear();
                a->processBlock (oa, none);
                b->processBlock (ob, none);
                ha.ppq = hb.ppq += 512.0 / SR * 2.0;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < 512; ++i) d = juce::jmax (d, std::abs (oa.getSample (c, i) - ob.getSample (c, i)));
            }
            a->setPlayHead (nullptr);
            b->setPlayHead (nullptr);
            CHECK (d == 0.0f, "turning the stem tap on doesn't change the output at all");
        }

        // Record from Live: MIDI from Live (bass on ch 16, a kick on ch 10), started mid-bar
        {
            SliceLabProcessor p;
            prepare (p, SR);
            p.editSequencer ([] (seq::Sequencer& s) { for (auto& l : s.pattern().lanes) l.clear(); });
            stems::Settings rs;
            rs.folder = tmp;
            rs.mix = true;
            auto rec = std::make_unique<stems::LiveRecording> (p, rs);
            CHECK (rec->isOk() && rec->getState() == SliceLabProcessor::StemCapture::armed, "record from Live: armed");
            Head h;
            h.ppq = 6.0;   // bar 2, beat 3
            h.playing = false;
            p.setPlayHead (&h);
            juce::AudioBuffer<float> out (2, 512);
            juce::MidiBuffer none;
            for (int k = 0; k < 5; ++k) { out.clear(); p.processBlock (out, none); }
            CHECK (rec->getState() == SliceLabProcessor::StemCapture::armed && rec->getSeconds() == 0.0, "waits while Live is stopped");
            h.playing = true;
            for (int k = 0; k < 200; ++k)
            {
                juce::MidiBuffer m;
                if (k == 0)
                {
                    m.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), 0);
                    m.addEvent (juce::MidiMessage::noteOn (16, 40, (juce::uint8) 100), 0);
                }
                if (k == 40) m.addEvent (juce::MidiMessage::noteOff (16, 40), 0);
                out.clear();
                p.processBlock (out, m);
                h.ppq += 512.0 / SR * 2.0;
            }
            CHECK (rec->getState() == SliceLabProcessor::StemCapture::recording, "records once Live plays");
            h.playing = false;
            out.clear();
            p.processBlock (out, none);
            CHECK (rec->getState() == SliceLabProcessor::StemCapture::finished, "stops when Live stops");
            const auto res = rec->finish();
            p.setPlayHead (nullptr);
            CHECK (res.error.isEmpty() && res.folder.getFileName() == "Recording from bar 2 - 120 BPM",
                   "the folder says where it starts in Live: " + res.folder.getFileName().toStdString() + " " + res.error.toStdString());
            const auto bassF = byName (res.files, "Bass"), kickF = byName (res.files, "Kick");
            CHECK (bassF.getFileName() == "02 Bass.wav" && kickF.getFileName() == "01 Analog Kick.wav",
                   "the stems left are numbered 01, 02 ... with no gaps (" + bassF.getFileName().toStdString() + ")");
            CHECK (res.files.size() == 3 && bassF.existsAsFile() && kickF.existsAsFile() && byName (res.files, "Full mix").existsAsFile(),
                   "keeps only the stems that played: kick, bass and the mix (" + std::to_string (res.files.size()) + " files)");
            double rr = 0;
            const auto bassB = readWav (bassF, &rr);
            const auto kickB = readWav (kickF);
            const int pad = (int) std::lround (1.0 * SR);   // 2 beats at 120 BPM back to the bar line
            CHECK (rr == SR && bassB.getNumSamples() == pad + 200 * 512,
                   "at Live's sample rate, padded back to the bar line (" + std::to_string (bassB.getNumSamples()) + " samples)");
            const int kickAt = firstAbove (kickB, 1.0e-3f);
            CHECK (kickB.getMagnitude (0, 0, pad) == 0.0f && kickAt >= pad && kickAt < pad + 20,
                   "the kick sits where Live played it (" + std::to_string (kickAt - pad) + " samples in)");
            CHECK (bassB.getMagnitude (0, pad, 40 * 512) > 0.01f && kickB.getMagnitude (0, pad + 150 * 512, 50 * 512) < 1.0e-3f,
                   "the bass stem has the bass; the kick stem only the kick");
        }
        // the Grid page's song: one file per track, the whole song long
        {
            SliceLabProcessor sp;
            prepare (sp, SR);
            makeSet (sp);
            sp.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& r : s.song.rows)
                {
                    if (r.kind == seq::RowKind::drums) r.blocks = { { 0, 0, 1 }, { 0, 3, 1 } };
                    if (r.kind == seq::RowKind::chops) r.blocks = { { 0, 1, 1 } };
                }
                s.songMode = true;
            });
            const auto sl = stems::songStems (sp, false);
            CHECK (sl.size() == 2 && sl[0] == SliceLabProcessor::stemDrums && sl[1] == SliceLabProcessor::stemSampler,
                   "the song's stems: the drums and the chops (" + std::to_string (sl.size()) + ")");
            std::array<juce::String, stems::mixIndex + 1> nm;
            for (int k = 0; k <= stems::mixIndex; ++k) nm[(size_t) k] = sp.getStemName (k);
            stems::Settings ss;
            ss.song = true;
            ss.bpm = 120.0;
            ss.sampleRate = 48000.0;
            ss.drumsPerVoice = false;
            ss.mix = true;
            ss.folder = tmp;
            auto songCopy = sp.createRenderCopy();
            // Live runs plug-ins from "/", where nothing can be written: temp files must go in the export folder
            const auto startDir = juce::File::getCurrentWorkingDirectory();
            juce::File ("/").setAsCurrentWorkingDirectory();
            const auto rs = stems::renderPattern (*songCopy, ss, nm);
            startDir.setAsCurrentWorkingDirectory();
            CHECK (rs.error.isEmpty() && rs.files.size() == 3 && rs.folder.getFileName() == "Grid - 4 bars - 120 BPM",
                   "renders the song: drums, chops and the mix (" + std::to_string (rs.files.size()) + " files in "
                     + rs.folder.getFileName().toStdString() + ") " + rs.error.toStdString());
            if (! byName (rs.files, "Drums").existsAsFile() || ! byName (rs.files, "Keys").existsAsFile()) { CHECK (false, "song files missing"); }
            else {
            const auto drumsB = readWav (byName (rs.files, "Drums"));
            const auto chopsB = readWav (byName (rs.files, "Keys"));
            const int barS = 96000;                                   // 1 bar at 120 BPM, rendered at 48 kHz
            CHECK (drumsB.getNumSamples() == chopsB.getNumSamples() && drumsB.getNumSamples() >= 4 * barS,
                   "every file is the same length, at least the 4 bars (" + std::to_string (drumsB.getNumSamples()) + ")");
            const int chopAt = firstAbove (chopsB, 1.0e-3f);
            CHECK (std::abs (chopAt - (barS + 12000)) < 30,          // step 3 of bar 2
                   "the chops start in bar 2, where their block is (" + std::to_string (chopAt - barS) + " samples into bar 2)");
            CHECK (drumsB.getMagnitude (0, 2 * barS, barS / 2) < 1.0e-3f && drumsB.getMagnitude (0, 3 * barS, barS) > 0.01f,
                   "the drums are quiet in bar 3 and play again in bar 4");
            }
            CHECK (! sp.getSequencer().song.loop && sp.getSequencer().playsSong(), "rendering doesn't change the set");

            // Grid tracks: only the ticked rows (even a muted one), a range of bars, and how the files end
            sp.editSequencer ([] (seq::Sequencer& s)
            {
                for (auto& r : s.song.rows) if (r.kind == seq::RowKind::chops) r.mute = true;
            });
            int chopsRow = -1, drumsRow = -1;
            for (int i = 0; i < (int) sp.getSequencer().song.rows.size(); ++i)
            {
                if (sp.getSequencer().song.rows[(size_t) i].kind == seq::RowKind::chops) chopsRow = i;
                if (sp.getSequencer().song.rows[(size_t) i].kind == seq::RowKind::drums) drumsRow = i;
            }
            auto gridSettings = [&] (std::vector<int> chosen, int start, int barsN, int endsMode)
            {
                stems::Settings g;
                g.song = true;
                g.bpm = 120.0;
                g.sampleRate = 48000.0;
                g.drumsPerVoice = false;
                g.folder = tmp;
                g.songRows = chosen;
                g.songStartBar = start;
                g.songBars = barsN;
                g.songEnds = endsMode;
                g.skip.fill (true);
                for (int row : chosen) for (int k : stems::rowStems (sp, row, false)) g.skip[(size_t) k] = false;
                return g;
            };
            {
                auto c = sp.createRenderCopy();
                const auto res = stems::renderPattern (*c, gridSettings ({ chopsRow }, 0, 0, stems::Settings::endsRingOut), nm);
                CHECK (res.files.size() == 1 && byName (res.files, "Keys").existsAsFile(),
                       "a ticked track renders even when it's muted on the Grid, and only the ticked ones ("
                         + std::to_string (res.files.size()) + " files) " + res.error.toStdString());
            }
            {
                auto c = sp.createRenderCopy();
                const auto res = stems::renderPattern (*c, gridSettings ({ drumsRow, chopsRow }, 1, 3, stems::Settings::endsCut), nm);
                const int barS = 96000;
                const auto d = res.files.size() == 2 ? readWav (byName (res.files, "Drums")) : juce::AudioBuffer<float>();
                const auto k = res.files.size() == 2 ? readWav (byName (res.files, "Keys")) : juce::AudioBuffer<float>();
                CHECK (res.files.size() == 2 && d.getNumSamples() == 3 * barS && k.getNumSamples() == 3 * barS
                       && res.folder.getFileName() == "Grid bars 2-4 - 120 BPM",
                       "bars 2-4, cut at the end: every file is exactly 3 bars (" + std::to_string (d.getNumSamples()) + ", "
                         + res.folder.getFileName().toStdString() + ")");
                if (k.getNumSamples() > 0)
                    CHECK (std::abs (firstAbove (k, 1.0e-3f) - 12000) < 30, "the files start at the first exported bar (the chops in bar 2)");
            }
            {
                auto c = sp.createRenderCopy();
                const auto res = stems::renderPattern (*c, gridSettings ({ drumsRow }, 3, 1, stems::Settings::endsLoopReady), nm);
                const auto d = res.files.size() == 1 ? readWav (res.files[0]) : juce::AudioBuffer<float>();
                CHECK (d.getNumSamples() == 96000 && d.getMagnitude (0, 0, 2000) > 0.01f,
                       "loop-ready: exactly the bars, starting on the beat (" + std::to_string (d.getNumSamples()) + ")");
            }
            {
                // SliceBox's "Main mix": the ticked tracks play, only the mix is written, and it rings out
                auto g = gridSettings ({ drumsRow, chopsRow }, 0, 0, stems::Settings::endsRingOut);
                g.mix = true;
                g.skip.fill (true);
                auto c = sp.createRenderCopy();
                const auto res = stems::renderPattern (*c, g, nm);
                const auto m = res.files.size() == 1 ? readWav (res.files[0]) : juce::AudioBuffer<float>();
                CHECK (res.files.size() == 1 && res.files[0].getFileName().containsIgnoreCase ("mix"),
                       "the main mix alone: one file (" + std::to_string (res.files.size()) + ") " + res.error.toStdString());
                CHECK (m.getNumSamples() > 4 * 96000 && m.getMagnitude (0, 3 * 96000, 96000) > 0.01f,
                       "it's the whole song, with the drums in bar 4, and its tail rings out ("
                         + std::to_string (m.getNumSamples()) + " samples)");
            }
        }
        tmp.deleteRecursively();
    }

    std::cout << "Export renders the same in the standalone app as in the plug-in\n";
    {
        const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("SliceLabStemStandalone");
        tmp.deleteRecursively();
        auto readWav = [] (const juce::File& f)
        {
            juce::WavAudioFormat wav;
            juce::AudioBuffer<float> b;
            if (auto r = std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (f.createInputStream().release(), true)))
            {
                b.setSize ((int) r->numChannels, (int) r->lengthInSamples);
                r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
            }
            return b;
        };
        struct Outcome { int files = 0, silent = 0, samples = 0; juce::String error; };
        // a kick and a snare in pattern 1, on the Grid's Drums row for 2 bars; rendered as the app
        // or the plug-in would make the processor
        auto exportAs = [&] (bool standalone, bool song, bool perVoice)
        {
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = standalone ? juce::AudioProcessor::wrapperType_Standalone
                                                                                  : juce::AudioProcessor::wrapperType_Undefined;
            Outcome o;
            {
                SliceLabProcessor p;
                p.setPlayConfigDetails (0, 2, 48000.0, 512);
                p.prepareToPlay (48000.0, 512);
                p.editSequencer ([] (seq::Sequencer& s)
                {
                    auto& lanes = s.patterns[0].lanes;
                    for (auto& l : lanes) l.clear();
                    for (int i : { 0, 8 }) lanes[1].steps[(size_t) i].on = true;   // kick
                    for (int i : { 4, 12 }) lanes[2].steps[(size_t) i].on = true;  // snare
                }, false);
                p.editSequencer ([] (seq::Sequencer& s)   // (the Grid's Drums row is there once a pattern has drums)
                {
                    for (auto& r : s.song.rows)
                        if (r.kind == seq::RowKind::drums) r.blocks = { { 0, 0, 2 } };
                }, false);
                std::array<juce::String, stems::mixIndex + 1> names;
                for (int k = 0; k <= stems::mixIndex; ++k) names[(size_t) k] = p.getStemName (k);
                if (song)
                {
                    juce::StringArray rows;
                    for (const auto& r : p.getSequencer().song.rows) rows.add (juce::String ((int) r.kind) + ":" + juce::String ((int) r.blocks.size()));
                    CHECK (p.getSequencer().song.lengthBars() == 2, "the Grid: 2 bars of drums (rows " + rows.joinIntoString (" ").toStdString() + ")");
                }
                stems::Settings st;
                st.bars = 1;
                st.bpm = 120.0;
                st.sampleRate = 48000.0;
                st.song = song;
                st.songEnds = stems::Settings::endsCut;
                st.drumsPerVoice = perVoice;
                st.folder = tmp.getChildFile (juce::String (standalone ? "app" : "plugin") + (song ? "-song" : "-pattern") + (perVoice ? "-voices" : "-drums"));
                const auto before = p.getSequencer().isRunning();
                auto copy = p.createRenderCopy();
                const auto r = stems::renderPattern (*copy, st, names);
                CHECK (p.getSequencer().isRunning() == before && ! p.getSequencer().isInternalPlay(), "rendering leaves the set as it was");
                o.error = r.error;
                o.files = r.files.size();
                for (const auto& f : r.files)
                {
                    const auto b = readWav (f);
                    o.samples = b.getNumSamples();
                    if (b.getMagnitude (0, 0, b.getNumSamples()) < 1.0e-3f) ++o.silent;
                }
            }
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
            return o;
        };
        auto said = [] (const Outcome& o)
        {
            return std::to_string (o.files) + " files, " + std::to_string (o.silent) + " silent, "
                 + std::to_string (o.samples) + " samples " + o.error.toStdString();
        };
        for (const bool song : { false, true })
            for (const bool perVoice : { true, false })
            {
                const auto app = exportAs (true, song, perVoice), plugin = exportAs (false, song, perVoice);
                const int expected = perVoice ? 2 : 1;
                const int length = song ? 2 * 96000 : 96000;
                const auto what = std::string (song ? "the Grid song" : "a pattern") + (perVoice ? ", a file per drum voice" : ", one Drums file");
                CHECK (plugin.files == expected && plugin.silent == 0 && plugin.samples == length, "plug-in: " + what + ": " + said (plugin));
                CHECK (app.files == plugin.files && app.silent == 0 && app.samples == plugin.samples,
                       "standalone app: " + what + ", the same: " + said (app));
            }
        tmp.deleteRecursively();
    }
}
