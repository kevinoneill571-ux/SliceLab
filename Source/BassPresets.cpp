#include "BassPresets.h"
#include "BassSynth.h"
#include <map>

namespace bass_presets
{
namespace
{
    struct Factory
    {
        const char* name;
        std::vector<std::pair<const char*, float>> values;
    };

    // values are in the parameters' own units (%, Hz, dB, 0..3 for the waveform...)
    const std::vector<Factory>& factory()
    {
        static const std::vector<Factory> presets {
            { "Init Bass", {} },
            { "Deep Sub", { { "bass_wave", 3.0f }, { "bass_sub", 45.0f }, { "bass_cutoff", 400.0f }, { "bass_reso", 0.0f },
                            { "bass_filterEnv", 10.0f }, { "bass_hp", 20.0f }, { "bass_glide", 40.0f } } },
            { "Acid Line", { { "bass_wave", 1.0f }, { "bass_cutoff", 260.0f }, { "bass_reso", 82.0f }, { "bass_filterEnv", 72.0f },
                             { "bass_filterDecay", 32.0f }, { "bass_retrig", 0.0f }, { "bass_glide", 70.0f },
                             { "bass_velFilter", 60.0f }, { "bass_drive", 30.0f }, { "bass_delayOn", 1.0f },
                             { "bass_delayNote", 6.0f }, { "bass_delayMix", 18.0f } } },
            { "Square Pluck", { { "bass_wave", 2.0f }, { "bass_cutoff", 500.0f }, { "bass_reso", 35.0f }, { "bass_filterEnv", 60.0f },
                                { "bass_filterDecay", 25.0f }, { "bass_ampDecay", 42.0f } } },
            { "808 Boom", { { "bass_wave", 3.0f }, { "bass_pitchMod", 28.0f }, { "bass_filterDecay", 18.0f },
                            { "bass_ampDecay", 74.0f }, { "bass_drive", 22.0f }, { "bass_cutoff", 2000.0f },
                            { "bass_filterEnv", 0.0f }, { "bass_attack", 30.0f } } },
            { "Growler", { { "bass_wave", 0.0f }, { "bass_boost", 20.0f }, { "bass_boostFreq", 6.0f }, { "bass_boostEnvFreq", 60.0f },
                           { "bass_boostEnvGain", 50.0f }, { "bass_filterDecay", 45.0f }, { "bass_driveType", 1.0f },
                           { "bass_drive", 40.0f }, { "bass_cutoff", 1800.0f }, { "bass_reso", 30.0f } } },
            { "Fifth Stab", { { "bass_wave", 1.0f }, { "bass_fifth", 70.0f }, { "bass_sub", 30.0f }, { "bass_ampDecay", 36.0f },
                              { "bass_filterEnv", 55.0f }, { "bass_filterDecay", 30.0f }, { "bass_chorusOn", 1.0f } } },
            { "Dub Echo", { { "bass_wave", 2.5f }, { "bass_cutoff", 700.0f }, { "bass_filterEnv", 30.0f },
                            { "bass_delayOn", 1.0f }, { "bass_delayNote", 6.0f }, { "bass_delayFeedback", 55.0f },
                            { "bass_delayMix", 30.0f }, { "bass_delayDamp", 2500.0f }, { "bass_delayWidth", 90.0f } } },
            { "Hard Punch", { { "bass_wave", 1.4f }, { "bass_attack", 85.0f }, { "bass_ampDecay", 60.0f }, { "bass_compOn", 1.0f },
                              { "bass_compThresh", -24.0f }, { "bass_compRatio", 6.0f }, { "bass_compOutput", 6.0f },
                              { "bass_filterEnv", 45.0f } } },
            { "Soft Round", { { "bass_wave", 2.7f }, { "bass_attack", -45.0f }, { "bass_cutoff", 900.0f }, { "bass_filterEnv", 15.0f },
                              { "bass_chorusOn", 1.0f }, { "bass_chorusMix", 35.0f }, { "bass_glide", 120.0f } } },
            { "Gritty Clip", { { "bass_wave", 2.0f }, { "bass_driveType", 1.0f }, { "bass_drive", 70.0f }, { "bass_cutoff", 1500.0f },
                               { "bass_hypeOn", 1.0f }, { "bass_hypeHigh", 30.0f }, { "bass_hypeLow", 20.0f },
                               { "bass_level", -4.0f } } },
            { "LFO Wobble", { { "bass_wave", 1.0f }, { "bass_cutoff", 450.0f }, { "bass_reso", 55.0f }, { "bass_filterEnv", 10.0f },
                          { "bass_drive", 25.0f }, { "bass_lfoSync", 1.0f }, { "bass_lfoNote", 11.0f },
                          { "bass_lfoTarget1", 1.0f }, { "bass_lfoAmount1", 60.0f } } },
            { "Glide Lead", { { "bass_wave", 1.0f }, { "bass_glide", 260.0f }, { "bass_retrig", 0.0f }, { "bass_cutoff", 1400.0f },
                              { "bass_reso", 40.0f }, { "bass_fifth", 25.0f }, { "bass_delayOn", 1.0f }, { "bass_delayMix", 20.0f } } },
        };
        return presets;
    }

    void setParam (juce::RangedAudioParameter& param, float value)
    {
        param.beginChangeGesture();
        param.setValueNotifyingHost (param.convertTo0to1 (value));
        param.endChangeGesture();
    }

    /** Octave is how you play, not the sound: presets leave it alone. */
    juce::StringArray presetIds (juce::AudioProcessorValueTreeState& s)
    {
        auto ids = BassSynth::parameterIds (s);
        ids.removeString ("bass_octave");
        return ids;
    }

    void applyValues (juce::AudioProcessorValueTreeState& s, const std::map<juce::String, float>& values)
    {
        for (const auto& id : presetIds (s))
            if (auto* param = s.getParameter (id))
            {
                const auto it = values.find (id);
                if (it != values.end()) setParam (*param, it->second);
                else
                {
                    param->beginChangeGesture();
                    param->setValueNotifyingHost (param->getDefaultValue());
                    param->endChangeGesture();
                }
            }
    }

    std::map<juce::String, float> readTree (const juce::ValueTree& t)
    {
        std::map<juce::String, float> values;
        for (int i = 0; i < t.getNumProperties(); ++i)
        {
            const auto key = t.getPropertyName (i).toString();
            if (key.startsWith ("bass_")) values[key] = (float) t.getProperty (key);
        }
        return values;
    }
}

juce::File userFolder()
{
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("SliceLab").getChildFile ("Bass Presets");
}

juce::Array<Entry> list()
{
    juce::Array<Entry> out;
    for (const auto& f : factory()) out.add ({ f.name, true, {} });

    auto files = userFolder().findChildFiles (juce::File::findFiles, false, "*.slbass");
    files.sort();
    for (const auto& f : files) out.add ({ f.getFileNameWithoutExtension(), false, f });
    return out;
}

bool apply (juce::AudioProcessorValueTreeState& s, const Entry& e)
{
    if (e.factory)
    {
        for (const auto& f : factory())
            if (e.name == f.name)
            {
                std::map<juce::String, float> values;
                for (const auto& [id, v] : f.values) values[id] = v;
                applyValues (s, values);
                return true;
            }
        return false;
    }
    return loadFile (s, e.file).isNotEmpty();
}

juce::File saveUser (juce::AudioProcessorValueTreeState& s, const juce::String& name)
{
    const auto clean = juce::File::createLegalFileName (name.trim());
    if (clean.isEmpty()) return {};
    juce::ValueTree t ("SLICELAB_BASS");
    t.setProperty ("name", name.trim(), nullptr);
    for (const auto& id : presetIds (s))
        if (auto* param = s.getParameter (id))
            t.setProperty (id, param->convertFrom0to1 (param->getValue()), nullptr);

    const auto folder = userFolder();
    if (! folder.createDirectory()) return {};
    const auto file = folder.getChildFile (clean + ".slbass");
    if (auto xml = t.createXml(); xml != nullptr && xml->writeTo (file)) return file;
    return {};
}

juce::String loadFile (juce::AudioProcessorValueTreeState& s, const juce::File& file)
{
    const auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr) return {};
    const auto t = juce::ValueTree::fromXml (*xml);
    if (! t.hasType ("SLICELAB_BASS")) return {};
    applyValues (s, readTree (t));
    return file.getFileNameWithoutExtension();
}
}
