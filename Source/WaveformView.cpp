#include "WaveformView.h"
#include "Theme.h"
#include <cmath>

using namespace slicelab;

namespace
{
constexpr int kMinSliceLen = 64;
constexpr float handleHitWidth = 7.0f;
const juce::Colour cropColour (0xffe8b747);
}

WaveformView::WaveformView (SliceLabProcessor& p) : proc (p)
{
    audioChanged();
}

//==============================================================================
void WaveformView::rebuildPeaksIfStale()
{
    const auto& audio = proc.getData().audio;
    const int n = audio.getNumSamples();
    if (peaksRevision == proc.getAudioRevision() && peaksNumSamples == n)
        return;

    const int nCh = audio.getNumChannels();
    const int blocks = (n + peakBlock - 1) / peakBlock;
    peakMin.assign ((size_t) blocks, 0.0f);
    peakMax.assign ((size_t) blocks, 0.0f);

    for (int b = 0; b < blocks; ++b)
    {
        const int s0 = b * peakBlock, s1 = juce::jmin (n, s0 + peakBlock);
        float mn = 0.0f, mx = 0.0f;
        for (int c = 0; c < nCh; ++c)
        {
            const auto r = juce::FloatVectorOperations::findMinAndMax (audio.getReadPointer (c, s0), s1 - s0);
            mn = juce::jmin (mn, r.getStart());
            mx = juce::jmax (mx, r.getEnd());
        }
        peakMin[(size_t) b] = mn;
        peakMax[(size_t) b] = mx;
    }

    peaksRevision = proc.getAudioRevision();
    peaksNumSamples = n;
}

void WaveformView::audioChanged()
{
    if (peaksRevision != proc.getAudioRevision()) setCropMode (false);
    rebuildPeaksIfStale();
    const int n = proc.getData().numSamples();
    if (rangeEnd > n) clearRange();
    cue = juce::jlimit (0, juce::jmax (0, n - 1), cue);
    clampView();
    repaint();
}

void WaveformView::setCue (int pos)
{
    cue = juce::jlimit (0, juce::jmax (0, proc.getData().numSamples() - 1), pos);
    repaint();
}

void WaveformView::zoomToFit()
{
    viewStart = 0.0;
    viewLen = juce::jmax (1, proc.getData().numSamples());
    repaint();
}

void WaveformView::zoomToSlice (int index)
{
    const auto& sl = proc.getData().slices;
    if (index < 0 || index >= (int) sl.size()) return;
    const double pad = sl[(size_t) index].length() * 0.1;
    viewStart = sl[(size_t) index].start - pad;
    viewLen = sl[(size_t) index].length() + 2 * pad;
    clampView();
    repaint();
}

void WaveformView::zoomBy (double factor)
{
    const double centre = viewStart + viewLen * 0.5;
    viewLen *= factor;
    clampView();
    viewStart = centre - viewLen * 0.5;
    clampView();
    repaint();
}

void WaveformView::clampView()
{
    const double n = juce::jmax (1, proc.getData().numSamples());
    viewLen = juce::jlimit (juce::jmin (64.0, n), n, viewLen);
    viewStart = juce::jlimit (0.0, n - viewLen, viewStart);
}

void WaveformView::resized()
{
    auto r = getLocalBounds();
    rulerArea = r.removeFromTop (20);
    overviewArea = r.removeFromBottom (22);
    waveArea = r;
}

float WaveformView::sampleToX (double s) const
{
    return (float) (waveArea.getX() + (s - viewStart) / viewLen * waveArea.getWidth());
}

double WaveformView::xToSample (float x) const
{
    return viewStart + (x - waveArea.getX()) / (double) juce::jmax (1, waveArea.getWidth()) * viewLen;
}

int WaveformView::clampedSampleAt (float x) const
{
    return juce::jlimit (0, proc.getData().numSamples(), (int) std::llround (xToSample (x)));
}

int WaveformView::sliceAt (int pos) const
{
    const auto& sl = proc.getData().slices;
    for (int i = (int) sl.size() - 1; i >= 0; --i)
        if (pos >= sl[(size_t) i].start && pos < sl[(size_t) i].end) return i;
    return -1;
}

juce::Rectangle<float> WaveformView::startTag (float x, int index) const
{
    const auto width = juce::GlyphArrangement::getStringWidthInt (theme::font (14.0f, true), juce::String (index + 1));
    return { juce::jmax ((float) waveArea.getX() + 2.0f, x + 2.0f), waveArea.getY() + 4.0f,
             juce::jmax (20.0f, width + 10.0f), 20.0f };
}

juce::Rectangle<float> WaveformView::endTag (float x) const
{
    return { x - 20.0f, waveArea.getBottom() - 24.0f, 18.0f, 20.0f };
}

WaveformView::Handle WaveformView::hitTestHandle (juce::Point<int> point) const
{
    if (! waveArea.contains (point)) return {};

    const auto& sl = proc.getData().slices;
    const int selected = proc.getSelectedSlice();
    if (selected >= 0 && selected < (int) sl.size()
        && endTag (sampleToX (sl[(size_t) selected].end)).contains (point.toFloat()))
        return { selected, false };

    Handle nearest, tagHit;
    float distance = handleHitWidth;
    float lastTagRight = -1.0e9f;
    for (int i = 0; i < (int) sl.size(); ++i)
    {
        const auto& slice = sl[(size_t) i];
        const float x = sampleToX (slice.start);
        const float startDistance = std::abs (x - point.x);
        if (x >= waveArea.getX() && x <= waveArea.getRight() && startDistance < distance)
        {
            distance = startDistance;
            nearest = { i, true };
        }

        const bool shared = i + 1 < (int) sl.size() && sl[(size_t) i + 1].start == slice.end;
        const float endX = sampleToX (slice.end);
        const float endDistance = std::abs (endX - point.x);
        if (! shared && endX >= waveArea.getX() && endX <= waveArea.getRight() && endDistance < distance)
        {
            distance = endDistance;
            nearest = { i, false };
        }

        const auto tag = startTag (x, i);
        if (x >= waveArea.getX() - 30 && x <= waveArea.getRight() + 1
            && (tag.getX() > lastTagRight + 2.0f || i == selected))
        {
            if (tag.contains (point.toFloat())) tagHit = { i, true };
            lastTagRight = tag.getRight();
        }
    }
    return nearest.slice >= 0 ? nearest : tagHit;
}

void WaveformView::setCropMode (bool enabled)
{
    if (cropMode == enabled) return;
    cropMode = enabled;
    if (enabled)
    {
        cropStart = 0;
        cropEnd = proc.getData().numSamples();
        zoomToFit();
    }
    else if (drag == Drag::cropStart || drag == Drag::cropEnd)
        drag = Drag::none;

    if (onCropChanged) onCropChanged();
    repaint();
}

void WaveformView::setCropEdge (bool start, int position)
{
    if (! cropMode || cropEnd <= cropStart) return;
    if (start) cropStart = juce::jlimit (0, cropEnd - 1, position);
    else       cropEnd = juce::jlimit (cropStart + 1, proc.getData().numSamples(), position);
    if (onCropChanged) onCropChanged();
    repaint();
}

float WaveformView::cropEdgeX (int position) const
{
    const float x = sampleToX (position);
    const auto right = (float) waveArea.getRight();
    return x <= right ? juce::jmin (x, right - 1.0f) : x;
}

bool WaveformView::overCropStart (int x) const
{
    return std::abs (x - cropEdgeX (cropStart)) <= std::abs (x - cropEdgeX (cropEnd));
}

void WaveformView::drawCrop (juce::Graphics& g)
{
    const float left = (float) waveArea.getX(), right = (float) waveArea.getRight();
    const float y = (float) waveArea.getY(), height = (float) waveArea.getHeight();
    g.setColour (juce::Colours::black.withAlpha (0.64f));
    g.fillRect (left, y, juce::jlimit (left, right, sampleToX (cropStart)) - left, height);
    const float fadeFrom = juce::jlimit (left, right, sampleToX (cropEnd));
    g.fillRect (fadeFrom, y, right - fadeFrom, height);

    g.setFont (theme::font (13.0f, true));
    for (const bool start : { true, false })
    {
        const float x = cropEdgeX (start ? cropStart : cropEnd);
        if (x < left || x >= right) continue;

        const auto tag = cropTag (start);
        g.setColour (cropColour);
        g.fillRect (x - 1.0f, y, 3.0f, height);
        g.fillRect (tag);
        g.setColour (theme::markerText);
        g.drawText (start ? "IN" : "OUT", tag, juce::Justification::centred);
    }
}

juce::Rectangle<float> WaveformView::cropTag (bool start) const
{
    const float x = cropEdgeX (start ? cropStart : cropEnd);
    if (x < waveArea.getX() || x >= waveArea.getRight()) return {};

    constexpr float width = 36.0f;
    const float left = (float) waveArea.getX();
    const float tx = juce::jlimit (left, juce::jmax (left, waveArea.getRight() - width),
                                   start ? x + 2.0f : x - width - 1.0f);
    return { tx, (float) (start ? waveArea.getY() + 4 : waveArea.getBottom() - 24), width, 20.0f };
}

int WaveformView::hitTestCrop (juce::Point<int> point) const
{
    if (! waveArea.contains (point)) return -1;
    if (cropTag (true).contains (point.toFloat())) return 0;
    if (cropTag (false).contains (point.toFloat())) return 1;
    const bool start = overCropStart (point.x);
    if (std::abs (point.x - cropEdgeX (start ? cropStart : cropEnd)) >= handleHitWidth) return -1;
    return start ? 0 : 1;
}

//==============================================================================
void WaveformView::drawWave (juce::Graphics& g, juce::Rectangle<int> area, double start, double len, juce::Colour colour)
{
    const auto& audio = proc.getData().audio;
    const int n = audio.getNumSamples(), nCh = audio.getNumChannels();
    if (n == 0 || area.getWidth() <= 0 || len <= 0.0) return;

    rebuildPeaksIfStale();
    const int numPeaks = (int) peakMin.size();
    const double spp = len / area.getWidth();
    const float mid = (float) area.getCentreY();
    const float halfH = area.getHeight() * 0.46f;

    g.setColour (colour);
    for (int x = 0; x < area.getWidth(); ++x)
    {
        const double s0 = start + x * spp, s1 = s0 + spp;
        if (s1 < 0 || s0 >= n) continue;
        float mn = 0.0f, mx = 0.0f;

        if (spp >= peakBlock && numPeaks > 0)
        {
            const int b0 = juce::jlimit (0, numPeaks - 1, (int) (juce::jmax (0.0, s0) / peakBlock));
            const int b1 = juce::jlimit (b0 + 1, numPeaks, (int) (s1 / peakBlock));
            for (int b = b0; b < b1; ++b)
            { mn = juce::jmin (mn, peakMin[(size_t) b]); mx = juce::jmax (mx, peakMax[(size_t) b]); }
        }
        else
        {
            const int i0 = juce::jlimit (0, n - 1, (int) std::floor (juce::jmax (0.0, s0)));
            const int i1 = juce::jlimit (i0 + 1, n, (int) std::ceil (s1));
            for (int c = 0; c < nCh; ++c)
            {
                const auto r = juce::FloatVectorOperations::findMinAndMax (audio.getReadPointer (c, i0), i1 - i0);
                mn = juce::jmin (mn, r.getStart()); mx = juce::jmax (mx, r.getEnd());
            }
        }

        const float top = mid - juce::jmin (1.0f, mx) * halfH;
        const float bot = mid - juce::jmax (-1.0f, mn) * halfH;
        g.fillRect ((float) (area.getX() + x), top, 1.0f, juce::jmax (1.0f, bot - top));
    }
}

void WaveformView::drawRuler (juce::Graphics& g)
{
    g.setColour (theme::screen);
    g.fillRect (rulerArea);
    g.setColour (theme::divider);
    g.drawHorizontalLine (rulerArea.getBottom() - 1, (float) rulerArea.getX(), (float) rulerArea.getRight());

    g.setFont (theme::font (12.5f));
    g.setColour (theme::textSoft);
    const int labelW = 58;
    g.drawText ("Samples", rulerArea.withWidth (labelW).withTrimmedLeft (8), juce::Justification::centredLeft);

    if (! proc.getData().hasAudio()) return;

    // pick a "nice" tick step about 90 px apart
    const double raw = viewLen * 90.0 / juce::jmax (1, waveArea.getWidth());
    const double mag = std::pow (10.0, std::floor (std::log10 (juce::jmax (1.0, raw))));
    double step = mag;
    for (double m : { 1.0, 2.0, 5.0, 10.0 })
        if (mag * m >= raw) { step = mag * m; break; }

    g.setColour (theme::textDim);
    for (double t = std::ceil (viewStart / step) * step; t <= viewStart + viewLen; t += step)
    {
        const float x = sampleToX (t);
        if (x < rulerArea.getX() + labelW) continue;
        g.drawVerticalLine ((int) x, (float) rulerArea.getBottom() - 6, (float) rulerArea.getBottom() - 1);
        g.drawText (juce::String ((juce::int64) t), juce::Rectangle<float> (x + 3.0f, (float) rulerArea.getY(), 70.0f,
                                                                         (float) rulerArea.getHeight() - 2.0f),
                    juce::Justification::centredLeft);
    }
}

void WaveformView::paint (juce::Graphics& g)
{
    const auto& d = proc.getData();
    drawRuler (g);

    g.setColour (theme::waveOut);
    g.fillRect (waveArea);

    if (! d.hasAudio())
    {
        g.setColour (theme::wave.withAlpha (0.7f));
        g.setFont (theme::font (20.0f, true));
        g.drawFittedText ("DRAG A SAMPLE HERE  -  FROM SPLICE, FINDER OR LIVE'S BROWSER",
                          waveArea.reduced (20), juce::Justification::centred, 2);
        g.setColour (theme::padPanel);
        g.fillRect (overviewArea);
        return;
    }

    const int selected = proc.getSelectedSlice();
    g.saveState();
    g.reduceClipRegion (waveArea);

    // slice regions: teal, the selected one brighter
    for (int i = 0; i < (int) d.slices.size(); ++i)
    {
        const auto& s = d.slices[(size_t) i];
        const float x0 = sampleToX (s.start), x1 = sampleToX (s.end);
        if (x1 < waveArea.getX() || x0 > waveArea.getRight()) continue;
        g.setColour (i == selected ? theme::waveSel : theme::waveBg);
        g.fillRect (juce::Rectangle<float> (x0, (float) waveArea.getY(), x1 - x0, (float) waveArea.getHeight()));
    }

    g.setColour (theme::wave.withAlpha (0.18f));
    g.drawHorizontalLine (waveArea.getCentreY(), (float) waveArea.getX(), (float) waveArea.getRight());
    drawWave (g, waveArea.reduced (0, 4), viewStart, viewLen, theme::wave.withAlpha (0.92f));

    // range selection
    if (! cropMode && hasRange())
    {
        const float x0 = sampleToX (rangeStart), x1 = sampleToX (rangeEnd);
        g.setColour (juce::Colours::white.withAlpha (0.2f));
        g.fillRect (juce::Rectangle<float> (x0, (float) waveArea.getY(), x1 - x0, (float) waveArea.getHeight()));
        g.setColour (juce::Colours::white.withAlpha (0.8f));
        g.drawVerticalLine ((int) x0, (float) waveArea.getY(), (float) waveArea.getBottom());
        g.drawVerticalLine ((int) x1, (float) waveArea.getY(), (float) waveArea.getBottom());
    }

    if (cropMode)
        drawCrop (g);
    else
        drawSliceMarkers (g, selected);

    g.restoreState();

    // overview strip
    g.setColour (juce::Colour (0xff16181b));
    g.fillRect (overviewArea);
    drawWave (g, overviewArea.reduced (0, 1), 0.0, d.numSamples(), theme::waveBg.brighter (0.4f));
    const double n = d.numSamples();
    const float vx0 = overviewArea.getX() + (float) (viewStart / n) * overviewArea.getWidth();
    const float vw = juce::jmax (4.0f, (float) (viewLen / n) * overviewArea.getWidth());
    g.setColour (theme::red);
    g.drawRect (juce::Rectangle<float> (vx0, (float) overviewArea.getY(), vw, (float) overviewArea.getHeight()), 1.2f);
}

void WaveformView::drawSliceMarkers (juce::Graphics& g, int selected)
{
    const auto& d = proc.getData();
    // slice lines and numbered tags
    float lastTagRight = -1.0e9f;
    for (int i = 0; i < (int) d.slices.size(); ++i)
    {
        const auto& s = d.slices[(size_t) i];
        const bool isSel = i == selected;
        const float xs = sampleToX (s.start);

        if (xs >= waveArea.getX() - 30 && xs <= waveArea.getRight() + 1)
        {
            g.setColour (isSel ? juce::Colours::white : theme::marker);
            g.fillRect (xs - (isSel ? 1.0f : 0.5f), (float) waveArea.getY(), isSel ? 2.0f : 1.2f, (float) waveArea.getHeight());

            const juce::String label (i + 1);
            g.setFont (theme::font (14.0f, true));
            const auto tag = startTag (xs, i);
            if (tag.getX() > lastTagRight + 2.0f || isSel)
            {
                g.setColour (isSel ? juce::Colours::white : theme::marker);
                g.fillRect (tag);
                g.setColour (theme::markerText);
                g.drawText (label, tag, juce::Justification::centred);
                lastTagRight = tag.getRight();
            }
        }

        const bool shared = i + 1 < (int) d.slices.size() && d.slices[(size_t) i + 1].start == s.end;
        if (! shared)
        {
            const float xe = sampleToX (s.end);
            g.setColour (theme::marker.withAlpha (0.85f));
            const float dashes[] = { 4.0f, 3.0f };
            g.drawDashedLine (juce::Line<float> (xe, (float) waveArea.getY(), xe, (float) waveArea.getBottom()), dashes, 2, 1.2f);
        }
    }

    // pink end tab on the selected slice
    if (selected >= 0 && selected < (int) d.slices.size())
    {
        const float xe = sampleToX (d.slices[(size_t) selected].end);
        const auto tab = endTag (xe);
        g.setColour (theme::endTab);
        g.fillRect (tab);
        g.setColour (juce::Colours::white);
        g.setFont (theme::font (13.0f, true));
        g.drawText ("E", tab, juce::Justification::centred);
    }

    // cue point
    {
        const float xc = sampleToX (cue);
        if (xc >= waveArea.getX() && xc <= waveArea.getRight())
        {
            g.setColour (juce::Colours::white.withAlpha (0.85f));
            const float dashes[] = { 3.0f, 3.0f };
            g.drawDashedLine (juce::Line<float> (xc, (float) waveArea.getY(), xc, (float) waveArea.getBottom()), dashes, 2, 1.0f);
            juce::Path tri;
            const float y = (float) waveArea.getBottom();
            tri.addTriangle (xc - 5.0f, y, xc + 5.0f, y, xc, y - 7.0f);
            g.fillPath (tri);
        }
    }

    // playheads
    g.setColour (juce::Colours::white);
    for (size_t v = 0; v < proc.voicePlayheads.size(); ++v)
    {
        if (proc.voiceSources[v].load (std::memory_order_relaxed) != SliceLabProcessor::kEditorSource) continue;
        const int p = proc.voicePlayheads[v].load (std::memory_order_relaxed);
        if (p >= 0)
        {
            const float x = sampleToX (p);
            if (x >= waveArea.getX() && x <= waveArea.getRight())
                g.fillRect (x - 0.5f, (float) waveArea.getY(), 1.5f, (float) waveArea.getHeight());
        }
    }

    // Trim mode: dim everything but the selected slice, and show its loop
    if (trimMode && selected >= 0 && selected < (int) d.slices.size())
    {
        const auto& s = d.slices[(size_t) selected];
        const float x0 = sampleToX (s.start), x1 = sampleToX (s.end);
        g.setColour (juce::Colours::black.withAlpha (0.5f));
        g.fillRect (juce::Rectangle<float> ((float) waveArea.getX(), (float) waveArea.getY(), juce::jmax (0.0f, x0 - waveArea.getX()), (float) waveArea.getHeight()));
        g.fillRect (juce::Rectangle<float> (x1, (float) waveArea.getY(), juce::jmax (0.0f, waveArea.getRight() - x1), (float) waveArea.getHeight()));

        const float xl = loopMarkerX();
        if (xl >= 0.0f)
        {
            const juce::Colour loopCol (0xfff5c400);
            g.setColour (loopCol.withAlpha (0.12f));
            g.fillRect (juce::Rectangle<float> (xl, (float) waveArea.getY(), juce::jmax (0.0f, x1 - xl), (float) waveArea.getHeight()));
            g.setColour (loopCol);
            g.fillRect (xl - 1.0f, (float) waveArea.getY(), 2.0f, (float) waveArea.getHeight());
            const juce::Rectangle<float> tag (xl + 1.0f, (float) waveArea.getBottom() - 24.0f, 18.0f, 20.0f);
            g.fillRect (tag);
            g.setColour (juce::Colours::black);
            g.setFont (theme::font (13.0f, true));
            g.drawText ("L", tag, juce::Justification::centred);
        }
    }

    if (manualMode && ! trimMode)
    {
        g.setColour (juce::Colours::white.withAlpha (0.85f));
        g.setFont (theme::font (14.0f, true));
        g.drawText ("MANUAL  -  CLICK TO ADD A SLICE", waveArea.reduced (8, 28).removeFromTop (18),
                    juce::Justification::topRight);
    }

}

//==============================================================================
float WaveformView::loopMarkerX() const
{
    const auto& d = proc.getData();
    const int sel = proc.getSelectedSlice();
    if (! trimMode || sel < 0 || sel >= (int) d.slices.size() || ! d.slices[(size_t) sel].loops()) return -1.0f;
    const auto& s = d.slices[(size_t) sel];
    return sampleToX (s.start + juce::jlimit (0, s.length(), s.loopOffset));
}

void WaveformView::mouseMove (const juce::MouseEvent& e)
{
    const float loopX = loopMarkerX();
    const bool overLoop = loopX >= 0.0f && waveArea.contains (e.getPosition())
                       && std::abs (e.x - loopX) < handleHitWidth;
    const bool overHandle = cropMode ? hitTestCrop (e.getPosition()) >= 0
                                    : overLoop || hitTestHandle (e.getPosition()).slice >= 0;
    setMouseCursor (overHandle ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
}

void WaveformView::mouseDown (const juce::MouseEvent& e)
{
    const auto& d = proc.getData();
    if (! d.hasAudio()) return;

    if (overviewArea.contains (e.getPosition()))
    {
        drag = Drag::overview;
        mouseDrag (e);
        return;
    }

    if (cropMode)
    {
        const int edge = hitTestCrop (e.getPosition());
        if (edge >= 0 && ! e.mods.isPopupMenu())
        {
            drag = edge == 0 ? Drag::cropStart : Drag::cropEnd;
            dragOffset = xToSample ((float) e.x) - (edge == 0 ? cropStart : cropEnd);
        }
        return;
    }

    const int pos = clampedSampleAt ((float) e.x);

    if (e.mods.isPopupMenu())
    {
        const auto handle = hitTestHandle (e.getPosition());
        const int idx = handle.slice >= 0 ? handle.slice : sliceAt (pos);

        juce::PopupMenu m;
        m.addItem (1, "Split slice here");
        m.addItem (2, "Merge with previous slice", idx > 0);
        m.addItem (3, "Delete slice", idx >= 0 && d.slices.size() > 1);
        m.addSeparator();
        m.addItem (4, "Clear range selection", hasRange());
        m.addItem (5, "Zoom to fit");
        m.addItem (6, "Zoom to slice", idx >= 0);

        juce::Component::SafePointer<WaveformView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(),
                         [safe, pos, idx] (int r)
                         {
                             if (safe == nullptr) return;
                             switch (r)
                             {
                                 case 1: safe->splitAt (pos); break;
                                 case 2: safe->mergeWithPrevious (idx); break;
                                 case 3: safe->deleteSlice (idx); break;
                                 case 4: safe->clearRange(); break;
                                 case 5: safe->zoomToFit(); break;
                                 case 6: safe->zoomToSlice (idx); break;
                                 default: break;
                             }
                         });
        return;
    }

    if (e.mods.isShiftDown())
    {
        drag = Drag::range;
        rangeAnchor = rangeStart = rangeEnd = pos;
        repaint();
        return;
    }

    if (const float xl = loopMarkerX(); xl >= 0.0f && std::abs (e.x - xl) < 7.0f)
    {
        proc.beginHistoryEdit();
        drag = Drag::loop;
        return;
    }

    const auto handle = hitTestHandle (e.getPosition());
    if (handle.slice >= 0)
    {
        drag = Drag::handle;
        dragHandle = handle;
        dragOriginal = d.slices;
        const int i = handle.slice;
        const auto& slice = dragOriginal[(size_t) i];
        dragOffset = xToSample ((float) e.x) - (handle.isStart ? slice.start : slice.end);
        dragLinked = linkSlices != e.mods.isAltDown();
        proc.beginHistoryEdit();
        proc.setSelectedSlice (i);
        return;
    }

    setCue (pos);
    if (onCueChanged) onCueChanged();

    if (manualMode && ! trimMode)
    {
        splitAt (pos);
        return;
    }

    const int idx = sliceAt (pos);
    if (idx >= 0)
    {
        proc.setSelectedSlice (idx);
        auditionNote = idx;
        proc.uiNoteOn (SliceLabProcessor::kEditorSource, idx, 0.9f);
    }
    repaint();
}

void WaveformView::mouseDrag (const juce::MouseEvent& e)
{
    const auto& d = proc.getData();
    const int n = d.numSamples();

    switch (drag)
    {
        case Drag::overview:
        {
            const double centre = (e.x - overviewArea.getX()) / (double) juce::jmax (1, overviewArea.getWidth()) * n;
            viewStart = centre - viewLen * 0.5;
            clampView();
            repaint();
            break;
        }

        case Drag::range:
        {
            const int pos = clampedSampleAt ((float) e.x);
            rangeStart = juce::jmin (rangeAnchor, pos);
            rangeEnd = juce::jmax (rangeAnchor, pos);
            repaint();
            break;
        }

        case Drag::handle:
        case Drag::cropStart:
        case Drag::cropEnd:
        {
            int position = (int) std::llround (xToSample ((float) e.x) - dragOffset);
            if (e.x <= waveArea.getX() && viewStart <= 0.0) position = 0;
            else if (e.x >= waveArea.getRight() - 1 && viewStart + viewLen >= n) position = n;

            if (drag == Drag::handle)
            {
                proc.setSlicesLive (movedSliceBoundary (d, dragOriginal, dragHandle.slice, dragHandle.isStart,
                                                       position, dragLinked, snapEnabled && ! e.mods.isCommandDown()));
                repaint();
            }
            else
                setCropEdge (drag == Drag::cropStart, position);
            break;
        }

        case Drag::loop:
        {
            const int sel = proc.getSelectedSlice();
            if (sel < 0 || sel >= (int) d.slices.size()) break;
            const auto& sl = d.slices[(size_t) sel];
            int p = clampedSampleAt ((float) e.x);
            if (snapEnabled && ! e.mods.isCommandDown()) p = nearestZeroCrossing (d.audio, p, 256);
            const int off = juce::jlimit (0, juce::jmax (0, sl.length() - 32), p - sl.start);
            proc.setSliceParams (sel, [off] (slicelab::Slice& s) { s.loopOffset = off; });
            repaint();
            break;
        }

        case Drag::none:
            break;
    }
}

void WaveformView::mouseUp (const juce::MouseEvent&)
{
    stopAudition();
    if (drag == Drag::loop || drag == Drag::handle) proc.endHistoryEdit();
    drag = Drag::none;
}

void WaveformView::stopAudition()
{
    if (auditionNote >= 0)
    {
        proc.uiNoteOff (SliceLabProcessor::kEditorSource, auditionNote);
        auditionNote = -1;
    }
}

void WaveformView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! cropMode && (! manualMode || trimMode) && waveArea.contains (e.getPosition())
        && ! e.mods.isShiftDown() && hitTestHandle (e.getPosition()).slice < 0)
        splitAt (clampedSampleAt ((float) e.x));
}

void WaveformView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (! proc.getData().hasAudio()) return;

    const bool horizontal = std::abs (w.deltaX) > std::abs (w.deltaY);
    if (horizontal || e.mods.isShiftDown())
    {
        const float delta = horizontal ? w.deltaX : w.deltaY;
        viewStart -= delta * viewLen * 0.5;
    }
    else
    {
        const double anchor = xToSample ((float) e.x);
        const double rel = (e.x - waveArea.getX()) / (double) juce::jmax (1, waveArea.getWidth());
        viewLen *= std::exp (-w.deltaY * 2.0);
        clampView();
        viewStart = anchor - rel * viewLen;
    }
    clampView();
    repaint();
}

//==============================================================================
void WaveformView::splitAt (int pos)
{
    const auto& d = proc.getData();
    if (! d.hasAudio() || (int) d.slices.size() >= SliceLabProcessor::kMaxSlices) return;
    if (snapEnabled) pos = nearestZeroCrossing (d.audio, pos, 512);

    const int idx = sliceAt (pos);
    if (idx < 0) return;
    const auto& s = d.slices[(size_t) idx];
    if (pos - s.start < kMinSliceLen || s.end - pos < kMinSliceLen) return;

    proc.applyEdit ([idx, pos] (SampleData& data)
    {
        Slice right = data.slices[(size_t) idx];
        right.start = pos;
        data.slices[(size_t) idx].end = pos;
        data.slices.insert (data.slices.begin() + idx + 1, right);
    });
    proc.setSelectedSlice (idx + 1);
}

void WaveformView::mergeWithPrevious (int idx)
{
    if (idx <= 0 || idx >= (int) proc.getData().slices.size()) return;
    proc.applyEdit ([idx] (SampleData& data)
    {
        auto& prev = data.slices[(size_t) idx - 1];
        prev.end = juce::jmax (prev.end, data.slices[(size_t) idx].end);
        data.slices.erase (data.slices.begin() + idx);
    });
    proc.setSelectedSlice (idx - 1);
}

void WaveformView::deleteSlice (int idx)
{
    if (idx < 0 || idx >= (int) proc.getData().slices.size() || proc.getData().slices.size() <= 1) return;
    proc.applyEdit ([idx] (SampleData& data) { data.slices.erase (data.slices.begin() + idx); }, true);
    proc.setSelectedSlice (juce::jmax (0, idx - 1));
}
