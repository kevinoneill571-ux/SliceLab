#include "TestCommon.h"

// Editor parts: Number of Slices, host options (SliceBox), skins
void testEditorParts()
{
    {
        std::cout << "\nNumber of Slices field\n";
        juce::Component page;
        DataField other ("Other"), slices ("Number of Slices");
        slices.setRange (2, 128, 1);
        slices.setWheelStep (1.0);
        slices.setWheelNeedsClick (true);
        slices.setValue (16);
        page.setBounds (0, 0, 400, 60);
        other.setBounds (0, 0, 190, 60);
        slices.setBounds (200, 0, 190, 60);
        page.addAndMakeVisible (other);
        page.addAndMakeVisible (slices);

        const auto event = [&] (juce::Component& c)
        {
            const juce::Point<float> point { 10.0f, 10.0f };
            const auto time = juce::Time::getCurrentTime();
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), point,
                                     juce::ModifierKeys::leftButtonModifier, {}, {}, {}, {}, {},
                                     &c, &c, time, point, time, 1, false);
        };
        const auto notch = [] (float dy) { juce::MouseWheelDetails w {}; w.deltaY = dy; w.isSmooth = false; return w; };

        other.mouseDown (event (other));   // another field is selected
        slices.mouseWheelMove (event (slices), notch (0.05f));
        CHECK (slices.getValue() == 16, "scrolling before clicking leaves the slice count alone");
        slices.mouseDown (event (slices));
        slices.mouseUp (event (slices));
        slices.mouseWheelMove (event (slices), notch (0.05f));
        slices.mouseWheelMove (event (slices), notch (0.05f));
        CHECK (slices.getValue() == 18, "after a click, each small wheel notch adds one slice");
        slices.mouseWheelMove (event (slices), notch (-0.3f));
        CHECK (slices.getValue() == 17, "scrolling down takes one slice away per notch");
        for (int i = 0; i < 200; ++i) slices.mouseWheelMove (event (slices), notch (-0.1f));
        CHECK (slices.getValue() == 2, "the count stops at 2");
    }

    {
        std::cout << "\nHost options (SliceBox)\n";
        auto findButton = [] (juce::Component& c, const juce::String& text) -> juce::Button*
        {
            for (auto* child : c.getChildren())
                if (auto* b = dynamic_cast<juce::Button*> (child); b != nullptr && b->getButtonText() == text) return b;
            return nullptr;
        };
        {
            SliceLabProcessor p;
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            auto* import = findButton (*ed, "Import");
            CHECK (import == nullptr || ! import->isVisible(), "the plugin has no Import button");
        }
        {
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("SliceLabImport-" + juce::Uuid().toString());
            dir.createDirectory();
            const auto wavFile = dir.getChildFile ("Card loop.wav");
            {
                const auto audio = makeSine (220.0, 22050);
                auto stream = std::unique_ptr<juce::OutputStream> (wavFile.createOutputStream());
                auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions{}
                    .withSampleRate (SR).withNumChannels (1).withBitsPerSample (24));
                writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
            }
            SliceLabProcessor p;
            p.prepareToPlay (SR, 512);
            p.viewMode = 2;   // the Edit page's Sample tab
            int asked = 0;
            SliceLabHostOptions o;
            o.importSamples = [&] (SliceLabHostOptions::AddSamples add) { ++asked; add ({ wavFile }); };
            o.recordSamplesFromToolbar = true;
            const int before = p.getNumLibraryPrograms();
            SliceLabEditor ed (p, o);
            ed.setSize (1340, 800);
            auto* import = findButton (ed, "Import");
            CHECK (import != nullptr && import->isVisible(), "with importSamples, Import sits beside Export");
            if (import != nullptr) import->onClick();
            CHECK (asked == 1 && p.getNumLibraryPrograms() == before && p.getData().numSamples() == 22050 && p.viewMode.load() == 0,
                   "Import puts the picked sample in the empty program and opens the Edit page");
            auto* chop = findButton (ed, "Chop");
            CHECK (chop != nullptr && chop->getToggleState(), "on its Chop tab");
            if (import != nullptr) import->onClick();
            CHECK (p.getNumLibraryPrograms() == before + 1, "a second import adds a program ("
                     + std::to_string (p.getNumLibraryPrograms()) + ")");

            auto* sampleTab = findButton (ed, "Sample");
            CHECK (sampleTab != nullptr && sampleTab->isVisible(), "the Edit page has a Sample tab");
            if (sampleTab != nullptr) sampleTab->onClick();
            CHECK (p.viewMode.load() == 2 && sampleTab != nullptr && sampleTab->getToggleState()
                   && chop != nullptr && ! chop->getToggleState(), "Sample opens the Sample tab, and Chop is off");
            // the Sample tab's own Import, first in its panel
            juce::Button* tabImport = nullptr;
            for (auto* child : ed.getChildren())
                if (auto* panel = dynamic_cast<SamplerPanel*> (child))
                    for (auto* b : panel->getChildren())
                        if (auto* tb = dynamic_cast<juce::TextButton*> (b); tb != nullptr && tb->getButtonText() == "Import") tabImport = tb;
            CHECK (tabImport != nullptr && tabImport->isVisible() && tabImport->getParentComponent()->isVisible(), "the Sample tab shows Import");
            if (tabImport != nullptr)
            {
                tabImport->onClick();
                CHECK (asked == 3 && p.getNumLibraryPrograms() == before + 2 && p.viewMode.load() == 0 && chop != nullptr && chop->getToggleState(),
                       "the Sample tab's Import adds a program and opens Chop");
                sampleTab->onClick();
            }
            juce::AudioBuffer<float> io (2, 512);
            juce::MidiBuffer none;
            auto* rec = findButton (ed, "Rec");
            CHECK (rec != nullptr && rec->isEnabled(), "on the Sample tab, Rec is on");
            if (rec != nullptr)
            {
                rec->onClick();
                for (int k = 0; k < 4; ++k) { io.clear(); p.processBlock (io, none); }
                CHECK (p.getRecState() == SliceLabProcessor::RecState::recording && p.getRecLength() > 0
                       && p.getSequencer().getTakeState() == seq::TakeState::idle,
                       "Rec on the Sample tab records audio, not a pattern");
                rec->onClick();
                io.clear(); p.processBlock (io, none);
                CHECK (p.getRecState() == SliceLabProcessor::RecState::done, "Rec again stops the take");

                // the toolbar's Stop (and the panel's Stop key, which presses it) stops sampling too,
                // and keeps what was recorded for Keep or Discard
                rec->onClick();
                for (int k = 0; k < 4; ++k) { io.clear(); p.processBlock (io, none); }
                auto* stop = findButton (ed, "Stop");
                CHECK (p.getRecState() == SliceLabProcessor::RecState::recording && stop != nullptr && stop->isEnabled(),
                       "while sampling, Stop is on");
                if (stop != nullptr) stop->onClick();
                io.clear(); p.processBlock (io, none);
                CHECK (p.getRecState() == SliceLabProcessor::RecState::done && p.getRecLength() > 0,
                       "Stop ends the sampling take, and the audio is kept to review");
                // armed (waiting for sound), Stop disarms
                p.armRecording();
                CHECK (p.getRecState() == SliceLabProcessor::RecState::armed, "armed");
                if (stop != nullptr) stop->onClick();
                CHECK (p.getRecState() == SliceLabProcessor::RecState::idle, "Stop disarms an armed recording");
            }
            dir.deleteRecursively();
        }
        {
            SliceLabProcessor p;
            p.prepareToPlay (SR, 512);
            p.viewMode = 2;
            SliceLabEditor ed (p);
            auto* rec = findButton (ed, "Rec");
            if (rec != nullptr && rec->isEnabled()) rec->onClick();
            CHECK (p.getRecState() == SliceLabProcessor::RecState::idle, "without the option, Rec on the Sample tab doesn't sample");
        }
        {
            // the host's unsaved-changes mark on the Project button
            SliceLabProcessor p;
            bool changed = false;
            SliceLabHostOptions o;
            o.projectMenu = [] (juce::Component&) {};
            o.projectHasChanges = [&changed] { return changed; };
            SliceLabEditor ed (p, o);
            ed.setSize (1340, 800);
            auto* project = findButton (ed, "Project");
            CHECK (project != nullptr && project->isVisible() && ! ed.showsProjectChanged(), "the Project button, unmarked");
            changed = true;
            ed.showProjectChanged (o.projectHasChanges());
            CHECK (ed.showsProjectChanged() && project != nullptr && project->getButtonText().startsWith ("Project ")
                   && project->getButtonText().length() > 7, "unsaved changes: marked with a dot");
            changed = false;
            ed.showProjectChanged (o.projectHasChanges());
            CHECK (project != nullptr && project->getButtonText() == "Project", "saved: back to plain");
        }
        {
            // Quantize On/Off: in the toolbar's Quantize menu (it used to be on buttons that were never laid out)
            SliceLabProcessor p;
            SliceLabEditor ed (p);
            ed.setSize (1340, 800);
            juce::Button* q = nullptr;
            for (auto* c : ed.getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText().startsWith ("Quantize")) q = b;
            auto& sq = p.getSequencerUnlocked();
            CHECK (q != nullptr && q->isVisible() && ! q->getBounds().isEmpty() && sq.quantizeOn.load(), "the toolbar's Quantize, on");
            ed.chooseQuantize (SliceLabEditor::quantizeToggleId);
            CHECK (! sq.quantizeOn.load() && q != nullptr && q->getButtonText().startsWith ("Quantize Off"),
                   "its menu switches recorded hits' quantize off, and the button says so");
            p.undo();
            CHECK (sq.quantizeOn.load(), "one undo step");
            ed.chooseQuantize (8);
            CHECK (sq.quantizeDivision.load() == 8 && sq.quantizeOn.load() && q != nullptr && q->getButtonText().startsWith ("Quantize 1/8"),
                   "a note value sets the grid");
        }
    }

    {
        std::cout << "\nSkins\n";
        const juce::Colour studioRed (0xffe5203a);   // Studio Dark's red, whatever skin is saved on this machine
        CHECK (theme::skins().size() == 7 && theme::skins()[0].name == "Studio Dark", "seven skins, Studio Dark first");
        bool allDistinct = true;
        for (int i = 0; i < (int) theme::skins().size(); ++i)
        {
            theme::applySkin (i);
            std::set<juce::uint32> seen;
            int n = 0;
            #define SLICELAB_TEST_COLOUR(name, argb) seen.insert (theme::name.getARGB()); ++n;
            SLICELAB_THEME_COLOURS (SLICELAB_TEST_COLOUR)
            #undef SLICELAB_TEST_COLOUR
            allDistinct = allDistinct && (int) seen.size() == n;
        }
        CHECK (allDistinct, "no two colours of a skin are equal, so a skin change can always map one to the next");
        theme::applySkin (0);
        CHECK (theme::red == studioRed && theme::corners == 1.0f && theme::fontName == "Avenir Next Condensed",
               "Studio Dark is the look SliceLab had before skins");
        theme::applySkin (2);
        CHECK (theme::corners == 0.0f && theme::fontName == "Menlo", "Phosphor is square and monospaced");
        theme::applySkin (0);
    }
}
