#pragma once

#include "PluginProcessor.h"
#include "BassPresets.h"
#include "BassSynth.h"
#include "Widgets.h"
#include "Theme.h"

class BassSteps;   // DrumView.h: the step row at the bottom of the Bass page

/** A knob or horizontal slider tied to one bass_* parameter (automatable).
    Drag (Shift = fine) or scroll to change it, double-click to go back to its default. */
class ParamKnob : public juce::Component,
                  public juce::SettableTooltipClient
{
public:
    enum class Style { knob, slider };

    ParamKnob (juce::AudioProcessorValueTreeState&, const juce::String& paramId, const juce::String& label,
               Style = Style::knob);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    /** Optional: what to show under the label instead of the parameter's own text. */
    std::function<juce::String (float value)> valueText;
    /** For the bipolar Amp attack slider: names for the two ends. */
    juce::String leftName, rightName;
    /** The value arc's colour. */
    juce::Colour arcColour { theme::red };
    /** A new skin: take up its version of the colours this knob keeps. */
    void lookAndFeelChanged() override { arcColour = theme::remap (arcColour); modColour = theme::remap (modColour); }

    const juce::String& getParamId() const noexcept { return param.paramID; }
    void setLabel (const juce::String& l) { label = l; repaint(); }
    const juce::String& getLabel() const noexcept { return label; }
    /** Shows what the LFO does to it: swing = how far it can move (0..1 of its range, after
        Depth), offset = where the LFO has it now. swing 0 = not mapped. */
    void setModulation (float swing, float offset, juce::Colour colour = theme::lfo);
    /** Right-click (or Ctrl-click): the page offers LFO mapping. */
    std::function<void (ParamKnob&)> onContextMenu;

private:
    void setNorm (float n, bool inGesture);
    float modSwing = 0.0f, modOffset = 0.0f;
    juce::Colour modColour { theme::lfo };

    SliceLabProcessor& proc;
    juce::RangedAudioParameter& param;
    juce::ParameterAttachment attachment;
    juce::String label;
    Style style;
    float norm = 0.0f, dragStartNorm = 0.0f, centreNorm = 0.0f;
    bool bipolar = false, dragging = false;
};

/** An on/off button tied to a bool parameter. */
class ParamToggle : public juce::TextButton
{
public:
    ParamToggle (juce::AudioProcessorValueTreeState&, const juce::String& paramId, const juce::String& text);
private:
    SliceLabProcessor& proc;
    juce::ParameterAttachment attachment;
};

/** A row of options tied to a choice parameter (Start phase, Drive type). */
class ParamChoice : public SegmentedControl
{
public:
    ParamChoice (juce::AudioProcessorValueTreeState&, const juce::String& paramId, const juce::StringArray& items);
private:
    juce::ParameterAttachment attachment;
};

/** The waveform name bar: drag across it to morph Saw octave -> Saw -> Square -> Sine. */
class MorphBar : public juce::Component,
                 public juce::SettableTooltipClient
{
public:
    explicit MorphBar (juce::AudioProcessorValueTreeState&);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    /** As ParamKnob::setModulation. */
    void setModulation (float swing, float offset, juce::Colour colour = theme::lfo);
    std::function<void()> onContextMenu;
    void lookAndFeelChanged() override { modColour = theme::remap (modColour); }
private:
    float valueAt (int x) const;
    float modSwing = 0.0f, modOffset = 0.0f;
    juce::Colour modColour { theme::lfo };
    SliceLabProcessor& proc;
    juce::RangedAudioParameter& param;
    juce::ParameterAttachment attachment;
    float value = 1.0f;
};

/** The oscillator screen: two cycles of the waveform as it will sound (with sub and fifth). */
class OscDisplay : public juce::Component
{
public:
    explicit OscDisplay (SliceLabProcessor&);
    void paint (juce::Graphics&) override;
    /** Repaints if the shape or the note playing changed. */
    void tick();
private:
    SliceLabProcessor& proc;
    float lastHash = -1.0f;
    int lastNote = -2;
};

/** An LFO's colour on screen: LFO 1 cyan, LFO 2 violet. */
inline juce::Colour lfoColour (int lfo) { return lfo == 0 ? theme::lfo : theme::lfo2; }

/** An LFO screen: one cycle of the shape with a dot where the LFO is now. Click it to pick a
    shape, or scroll on it to step through them. */
class LfoDisplay : public juce::Component,
                   public juce::SettableTooltipClient
{
public:
    LfoDisplay (SliceLabProcessor&, int lfo);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void tick();
private:
    void setShape (int shape);
    SliceLabProcessor& proc;
    const int lfo;
    float lastPhase = -1.0f, lastOut = 0.0f, wheelAccum = 0.0f;
    int lastShape = -1;
};

/** One of the Bass page's two LFOs: shape (on its screen), rate (Hz or synced note), depth,
    phase, fade in, retrigger, and the list of what it moves (up to four targets, each with its
    own amount). Map starts mapping: the next knob you click becomes a target. */
class LfoPanel : public juce::Component
{
public:
    LfoPanel (SliceLabProcessor&, int lfo);
    void paint (juce::Graphics&) override;
    void resized() override;
    void tick();

    juce::TextButton mapButton { "Map" };
    std::function<void (int slot)> onRemove;

private:
    SliceLabProcessor& proc;
    juce::AudioProcessorValueTreeState& s;
    const int lfo;
    juce::String id (const char* name) const { return BassSynth::lfoParamId (lfo, name); }
    LfoDisplay display { proc, lfo };
    ParamKnob rate { s, id ("Rate"), "Rate" }, note { s, id ("Note"), "Rate" },
              depth { s, id ("Depth"), "Depth" }, phase { s, id ("Phase"), "Phase" }, fade { s, id ("Fade"), "Fade in" };
    ParamToggle sync { s, id ("Sync"), "Sync" }, retrig { s, id ("Retrig"), "Retrig" };
    std::vector<std::unique_ptr<ParamKnob>> amounts;
    std::array<juce::TextButton, BassSynth::lfoSlots> removeButtons;
    std::array<int, BassSynth::lfoSlots> shownTargets {};
    juce::Rectangle<int> titleArea, targetsTitle, hintArea;
    bool lastSync = false, firstTick = true;
};

/** Covers the Bass page while mapping: every control an LFO can move lights up; click one to map it. */
class LfoMapOverlay : public juce::Component
{
public:
    LfoMapOverlay() { setWantsKeyboardFocus (true); setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    void paint (juce::Graphics&) override;
    bool hitTest (int x, int y) override { return ! passThrough.contains (x, y); }
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { hover = -1; repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

    struct Spot { juce::Rectangle<int> area; juce::String paramId; juce::String lfos; };   // lfos: "1", "2", "1 2" or empty
    std::vector<Spot> spots;
    juce::Rectangle<int> passThrough;    // the LFO panels: their Map buttons still work
    int lfo = 0;                         // which LFO is mapping
    std::function<void (const juce::String&)> onPick;
    std::function<void()> onCancel;
private:
    int spotAt (juce::Point<int>) const;
    int hover = -1;
};

/** Header strip on the Bass page: presets (arrows, list, Save, Load) and the bass MIDI channel. */
class BassPresetBar : public juce::Component
{
public:
    explicit BassPresetBar (SliceLabProcessor&);
    void resized() override;
    void paint (juce::Graphics&) override;
    void step (int delta);
    void refresh();
    std::function<void (const juce::String&, bool)> onStatus;

private:
    void showMenu();
    void applyEntry (const bass_presets::Entry&);
    void savePreset();
    void loadPreset();
    void status (const juce::String& s, bool err = false) { if (onStatus) onStatus (s, err); }

    SliceLabProcessor& proc;
    juce::TextButton prev { juce::String::fromUTF8 ("\xe2\x97\x80") }, next { juce::String::fromUTF8 ("\xe2\x96\xb6") },
                     nameBox, save { "Save" }, load { "Load" };
    DataField channel { "Bass MIDI ch" };
    std::unique_ptr<juce::FileChooser> chooser;
};

/** The Bass page: a mono bass synth modelled on the MPC's Bassline. It fills the window (no
    pads on screen); the pads on your controller play it, from the pad bank chosen here.
    The Synth / FX switch at the bottom right swaps the synth controls for the effects. */
class BassView : public juce::Component
{
public:
    explicit BassView (SliceLabProcessor&);
    ~BassView() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void tick();
    void refresh();
    /** Synth controls (false) or the effects (true). */
    void showFx (bool fx);
    /** Mapping mode for an LFO (0 or 1; -1 = off): the next control clicked becomes its target. */
    void setMapping (int lfo);
    bool isMapping() const noexcept { return mapOverlay.isVisible(); }
    /** Points the LFO's first free slot at a parameter (false if it can't or its slots are full). */
    bool mapToLfo (int lfo, const juce::String& paramId);
    void unmapLfo (int lfo, const juce::String& paramId);

    BassPresetBar presetBar;
    std::function<void (const juce::String&, bool)> onStatus;
    BassSteps& getSteps() noexcept { return *steps; }
    /** The touch layout (SliceBox): the step row shows one bar at a time, as on the Drums page, and is taller. */
    void setOneBarSteps (bool on);

private:
    struct Section { juce::Rectangle<int> area; juce::String title; };
    void layoutKnobs (juce::Rectangle<int> area, std::initializer_list<juce::Component*> items);
    juce::Rectangle<int> addSection (juce::Rectangle<int> area, const juce::String& title);

    SliceLabProcessor& proc;
    using Style = ParamKnob::Style;
    juce::AudioProcessorValueTreeState& s;

    // synth view
    ParamKnob velAmp { s, "bass_velAmp", "Amp" }, velFilter { s, "bass_velFilter", "Filter" }, velBoost { s, "bass_velBoost", "Boost" },
              octave { s, "bass_octave", "Octave" }, bend { s, "bass_bend", "Bend range" }, glide { s, "bass_glide", "Glide time" }, level { s, "bass_level", "Level" };
    OscDisplay display;
    MorphBar morph;
    ParamChoice startPhase;
    ParamKnob sub { s, "bass_sub", "Sub-octave" }, fifth { s, "bass_fifth", "Fifth" }, boost { s, "bass_boost", "Boost" },
              boostFreq { s, "bass_boostFreq", "Boost freq" }, boostEnvGain { s, "bass_boostEnvGain", "Env gain" },
              boostEnvFreq { s, "bass_boostEnvFreq", "Env freq" };
    ParamKnob cutoff { s, "bass_cutoff", "LP cutoff" }, reso { s, "bass_reso", "Reso" }, filterEnv { s, "bass_filterEnv", "Filter env" },
              hp { s, "bass_hp", "HP cutoff" };
    ParamChoice driveType;
    ParamKnob drive { s, "bass_drive", "Drive" };
    ParamKnob attack { s, "bass_attack", "Amp attack", Style::slider }, ampDecay { s, "bass_ampDecay", "Amp decay", Style::slider },
              filterDecay { s, "bass_filterDecay", "Filter decay", Style::slider },
              pitchMod { s, "bass_pitchMod", "Pitch mod", Style::slider };
    ParamToggle retrig { s, "bass_retrig", "Retrig" };

    // fx view
    ParamToggle chorusOn2 { s, "bass_chorusOn", "On" }, delayOn2 { s, "bass_delayOn", "On" },
                compOn2 { s, "bass_compOn", "On" }, hypeOn2 { s, "bass_hypeOn", "On" };
    ParamKnob chorusRate { s, "bass_chorusRate", "Rate" }, chorusDepth { s, "bass_chorusDepth", "Depth" },
              chorusMix { s, "bass_chorusMix", "Mix" };
    ParamToggle delaySync { s, "bass_delaySync", "Sync" };
    ParamKnob delayTime { s, "bass_delayTime", "Time" }, delayNote { s, "bass_delayNote", "Time" },
              delayRatio { s, "bass_delayRatio", "Ratio" }, delayHpf { s, "bass_delayHpf", "HPF" },
              delayFeedback { s, "bass_delayFeedback", "Feedback" }, delayDamp { s, "bass_delayDamp", "Damp" },
              delayReso { s, "bass_delayReso", "Reso" }, delayResoFreq { s, "bass_delayResoFreq", "Reso freq" },
              delayWidth { s, "bass_delayWidth", "Width" }, delayMix { s, "bass_delayMix", "Mix" };
    ParamKnob compThresh { s, "bass_compThresh", "Threshold" }, compRatio { s, "bass_compRatio", "Ratio" },
              compKnee { s, "bass_compKnee", "Knee" }, compAttack { s, "bass_compAttack", "Attack" },
              compRelease { s, "bass_compRelease", "Release" }, compOutput { s, "bass_compOutput", "Output" },
              compMix { s, "bass_compMix", "Mix" };
    ParamKnob hypeHigh { s, "bass_hypeHigh", "High" }, hypeLow { s, "bass_hypeLow", "Low" };

    // bottom row
    ParamToggle chorusOn { s, "bass_chorusOn", "Chorus" }, delayOn { s, "bass_delayOn", "Delay" },
                compOn { s, "bass_compOn", "Comp" }, hypeOn { s, "bass_hypeOn", "Hype" };
    std::array<juce::TextButton, 8> bankButtons;
    SegmentedControl synthFx { { "Synth", "FX" } };

    std::unique_ptr<BassSteps> steps;   // the bass notes of the pattern on screen, below both views
    LfoPanel lfoPanel1 { proc, 0 }, lfoPanel2 { proc, 1 };
    std::array<LfoPanel*, BassSynth::numLfos> lfoPanels { &lfoPanel1, &lfoPanel2 };
    LfoMapOverlay mapOverlay;
    struct Mappable { juce::Component* comp; juce::String paramId; };
    std::vector<Mappable> mappables;
    juce::Rectangle<int> lfoColumn;
    int slotFor (int lfo, const juce::String& paramId) const;
    void showLfoMenu (const juce::String& paramId, juce::Component& target);
    void updateModulation();
    void status (const juce::String& t, bool err = false) { if (onStatus) onStatus (t, err); }

    std::vector<juce::Component*> synthItems, fxItems;
    std::vector<Section> sections;
    juce::Rectangle<int> bottomArea, bankLabelArea, bankRangeArea;
    bool fxShown = false;
    int lastBank = -1, lastRoot = -1, lastOctave = 0;
    bool lastSync = false;
};
