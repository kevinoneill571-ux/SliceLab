#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

/** Bass page presets: a set of factory sounds built into the plugin, plus the user's own
    saved in ~/Music/SliceLab/Bass Presets as .slbass files. A preset holds every bass_*
    parameter; anything it leaves out goes back to its default. */
namespace bass_presets
{
    struct Entry
    {
        juce::String name;
        bool factory = true;
        juce::File file;         // user presets
    };

    /** Factory presets first, then the user's, by name. */
    juce::Array<Entry> list();

    juce::File userFolder();

    /** Loads entry into the parameters (notifies the host). */
    bool apply (juce::AudioProcessorValueTreeState&, const Entry&);

    /** Writes the current bass settings to a user preset; returns the file (or {} on failure). */
    juce::File saveUser (juce::AudioProcessorValueTreeState&, const juce::String& name);

    /** Loads a .slbass file from anywhere; returns its name (empty on failure). */
    juce::String loadFile (juce::AudioProcessorValueTreeState&, const juce::File&);
}
