#pragma once

#include "PluginProcessor.h"
#include "BassPresets.h"
#include "Widgets.h"
#include "Theme.h"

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

private:
    void setNorm (float n, bool inGesture);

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
private:
    float valueAt (int x) const;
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

    void paint (juce::Graphics&) override;
    void resized() override;
    void tick();
    void refresh();
    /** Synth controls (false) or the effects (true). */
    void showFx (bool fx);

    BassPresetBar presetBar;
    std::function<void (const juce::String&, bool)> onStatus;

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

    std::vector<juce::Component*> synthItems, fxItems;
    std::vector<Section> sections;
    juce::Rectangle<int> bottomArea, bankLabelArea, bankRangeArea;
    bool fxShown = false;
    int lastBank = -1, lastRoot = -1, lastOctave = 0;
    bool lastSync = false;
};
