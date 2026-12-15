#include "PluginProcessor.h"

// The plugin's entry point. It lives in the plugin target, not in the SliceLab libraries, so an app
// that links those libraries (SliceBox) can make its own processor.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SliceLabProcessor();
}
