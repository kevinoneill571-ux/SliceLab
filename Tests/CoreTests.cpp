// Headless checks for the chop / process engine, the processor and the editor. Each group of
// tests is in its own file (Tests/Tests*.cpp), so changing one rebuilds just that file.
#include "TestCommon.h"

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    testEngine();
    testProcessor();
    testRecordingSafety();
    testSampling();
    testBass();
    testDrums();
    testStems();
    testHybridDrums();
    testCalibrationKit();
    testEditorParts();

    std::cout << (failures == 0 ? "\nALL PASSED\n" : "\nFAILURES: " + std::to_string (failures) + "\n");
    return failures == 0 ? 0 : 1;
}
