#pragma once

#include "PluginProcessor.h"

/** The sample display: sample-position ruler, teal waveform, green numbered slice tags,
    cue point, range selection and an overview strip.

    Mouse:
      click            set the cue point, select the slice there and audition it
      drag a marker    move a slice point (with Link Slices on, shared points move together;
                       Alt flips that, Cmd turns off zero-snap)
      shift-drag       select a range for the Process tools
      double-click     split the slice there (Manual mode: single click)
      right-click      menu (split / merge / delete / zoom)
      wheel            zoom around the mouse; shift-wheel or a sideways swipe scrolls
*/
class WaveformView : public juce::Component
{
public:
    explicit WaveformView (SliceLabProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;

    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    /** Call when the processor's audio changed. */
    void audioChanged();

    void zoomToFit();
    void zoomToSlice (int index);
    void zoomBy (double factor);   // < 1 zooms in

    void setManualMode (bool m) { manualMode = m; repaint(); }
    /** Trim mode: the selected slice stands out and its loop point can be dragged (yellow "L"). */
    void setTrimMode (bool t) { trimMode = t; repaint(); }
    bool isTrimMode() const noexcept { return trimMode; }
    bool snapEnabled = true;
    bool linkSlices = true;

    int getCue() const noexcept { return cue; }
    void setCue (int samplePos);
    std::function<void()> onCueChanged;

    bool hasRange() const noexcept { return rangeEnd > rangeStart; }
    int getRangeStart() const noexcept { return rangeStart; }
    int getRangeEnd() const noexcept { return rangeEnd; }
    void clearRange() { rangeStart = rangeEnd = 0; repaint(); }

    void setCropMode (bool enabled);
    bool isCropMode() const noexcept { return cropMode; }
    juce::Range<int> getCropRange() const noexcept { return { cropStart, cropEnd }; }
    void setCropEdge (bool start, int samplePosition);
    std::function<void()> onCropChanged;

    void splitAt (int samplePos);
    void mergeWithPrevious (int sliceIndex);
    void deleteSlice (int sliceIndex);

private:
    struct Handle { int slice = -1; bool isStart = true; };

    Handle hitTestHandle (juce::Point<int>) const;
    juce::Rectangle<float> startTag (float x, int index) const;
    juce::Rectangle<float> endTag (float x) const;
    float cropEdgeX (int position) const;
    bool overCropStart (int x) const;
    void drawCrop (juce::Graphics&);
    juce::Rectangle<float> cropTag (bool start) const;
    int hitTestCrop (juce::Point<int>) const;
    void drawSliceMarkers (juce::Graphics&, int selected);
    int sliceAt (int samplePos) const;
    float sampleToX (double s) const;
    double xToSample (float x) const;
    int clampedSampleAt (float x) const;
    void clampView();
    void rebuildPeaksIfStale();
    void drawWave (juce::Graphics&, juce::Rectangle<int> area, double start, double len, juce::Colour);
    void drawRuler (juce::Graphics&);
    void stopAudition();

    SliceLabProcessor& proc;

    static constexpr int peakBlock = 256;
    std::vector<float> peakMin, peakMax;
    int peaksRevision = -1;          // processor audio revision the peak cache was built from
    int peaksNumSamples = 0;

    double viewStart = 0.0, viewLen = 1.0;
    juce::Rectangle<int> rulerArea, waveArea, overviewArea;

    enum class Drag { none, handle, range, overview, loop, cropStart, cropEnd };
    float loopMarkerX() const;   // -1 when the selected slice doesn't loop
    Drag drag = Drag::none;
    Handle dragHandle;
    bool dragLinked = false;
    double dragOffset = 0.0;
    std::vector<slicelab::Slice> dragOriginal;

    int cue = 0;
    int rangeStart = 0, rangeEnd = 0, rangeAnchor = 0;
    int auditionNote = -1;   // slice being auditioned
    bool manualMode = false;
    bool trimMode = false;
    bool cropMode = false;
    int cropStart = 0, cropEnd = 0;
};
