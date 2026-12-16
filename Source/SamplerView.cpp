#include "SamplerView.h"
#include <cmath>

using RecState = SliceLabProcessor::RecState;
using RecSource = SliceLabProcessor::RecSource;

namespace
{
    constexpr float kMeterFloorDb = -60.0f;

    juce::String timeText (double seconds)
    {
        const int m = (int) (seconds / 60.0);
        const double s = seconds - m * 60.0;
        return juce::String (m) + ":" + juce::String (s, 1).paddedLeft ('0', 4);
    }
}

//==============================================================================
SamplerScreen::SamplerScreen (SliceLabProcessor& p) : proc (p) {}

void SamplerScreen::resized()
{
    auto r = getLocalBounds().reduced (12, 10);
    meterArea = r.removeFromRight (44).withTrimmedTop (60);
    r.removeFromRight (14);
    infoArea = r.removeFromTop (60);
    waveArea = r;
}

void SamplerScreen::updatePeaks()
{
    const int len = proc.getRecLength();
    if (len < peaksBuiltTo || proc.getRecState() == RecState::idle)
    {
        peakMin.clear();
        peakMax.clear();
        peaksBuiltTo = 0;
    }
    const auto& buf = proc.getRecBuffer();
    if (buf.getNumChannels() < 2) return;
    const float* l = buf.getReadPointer (0);
    const float* r = buf.getReadPointer (1);
    // whole blocks only (the last partial block is redrawn next time)
    while (peaksBuiltTo + peakBlock <= len)
    {
        float lo = 0.0f, hi = 0.0f;
        for (int i = peaksBuiltTo; i < peaksBuiltTo + peakBlock; ++i)
        {
            const float m = 0.5f * (l[i] + r[i]);
            lo = juce::jmin (lo, m);
            hi = juce::jmax (hi, m);
        }
        peakMin.push_back (lo);
        peakMax.push_back (hi);
        peaksBuiltTo += peakBlock;
    }
}

void SamplerScreen::tick()
{
    const float peak = proc.takeInputPeak();
    const float db = peak > 0.0f ? juce::Decibels::gainToDecibels (peak) : -100.0f;
    meterDb = juce::jmax (db, meterDb - 1.5f);   // ~45 dB/s fall
    if (db >= holdDb || --holdTicks <= 0) { holdDb = db; holdTicks = 45; }
    silentTicks = db < kMeterFloorDb ? silentTicks + 1 : 0;
    updatePeaks();
    repaint();
}

float SamplerScreen::levelToY (float db) const
{
    const float t = juce::jlimit (0.0f, 1.0f, (db - kMeterFloorDb) / -kMeterFloorDb);
    return (float) meterArea.getBottom() - t * (float) meterArea.getHeight();
}

void SamplerScreen::setThresholdFromY (int y)
{
    const float t = juce::jlimit (0.0f, 1.0f, (float) (meterArea.getBottom() - y) / (float) meterArea.getHeight());
    const SliceLabProcessor::HistoryEdit history (proc);
    proc.sampler.thresholdDb = (float) std::round (kMeterFloorDb + t * -kMeterFloorDb);
    if (onThresholdChanged) onThresholdChanged();
    repaint();
}

void SamplerScreen::mouseDown (const juce::MouseEvent& e)
{
    if (meterArea.expanded (10, 6).contains (e.getPosition())) setThresholdFromY (e.y);
}

void SamplerScreen::mouseDrag (const juce::MouseEvent& e)
{
    if (meterArea.expanded (10, 6).contains (e.getMouseDownPosition())) setThresholdFromY (e.y);
}

void SamplerScreen::paint (juce::Graphics& g)
{
    const auto state = proc.getRecState();
    const int len = proc.getRecLength();
    const double rate = juce::jmax (1.0, proc.getRecSampleRate());
    const int cap = juce::jmax (1, proc.getRecCapacity());

    // ---- state and length
    juce::String title, sub;
    juce::Colour titleCol = theme::text;
    const bool sliceMethod = proc.sampler.sliceMethod;
    switch (state)
    {
        case RecState::idle:
            title = "READY";
            sub = "ARM waits for sound over the threshold, then records. RECORD starts straight away.";
            break;
        case RecState::armed:
            title = "ARMED";
            titleCol = theme::orange;
            sub = "Waiting for sound over " + juce::String ((int) proc.sampler.thresholdDb) + " dB...";
            break;
        case RecState::recording:
            title = juce::String::fromUTF8 ("\xe2\x97\x8f  RECORDING");
            titleCol = theme::red;
            sub = sliceMethod ? "Hit pads or keys (or ADD SLICE) to drop a slice mark"
                              : "Press ADD SLICE to drop a slice mark";
            break;
        case RecState::done:
            title = "TAKE READY";
            titleCol = theme::marker;
            sub = "Keep it as a new program in your library, or discard it";
            break;
    }

    auto info = infoArea;
    auto counter = info.removeFromRight (260);
    g.setColour (titleCol);
    g.setFont (theme::font (26.0f, true));
    g.drawText (title, info.removeFromTop (32), juce::Justification::centredLeft);
    g.setColour (theme::textSoft);
    g.setFont (theme::font (14.0f));
    g.drawText (sub, info, juce::Justification::centredLeft, true);

    g.setColour (theme::text);
    g.setFont (theme::font (26.0f, true));
    g.drawText (timeText (len / rate), counter.removeFromTop (32), juce::Justification::centredRight);
    g.setColour (theme::textDim);
    g.setFont (theme::font (13.0f));
    g.drawText ("of " + timeText (state == RecState::idle ? proc.sampler.maxSeconds : cap / rate) + " max",
                counter, juce::Justification::centredRight);

    // ---- the take
    g.setColour (theme::waveOut);
    g.fillRect (waveArea);
    const double span = juce::jmin ((double) cap, juce::jmax (len * 1.15, 5.0 * rate));
    const float cy = (float) waveArea.getCentreY(), half = (float) waveArea.getHeight() * 0.46f;
    g.setColour (theme::wave.withAlpha (0.18f));
    g.drawHorizontalLine ((int) cy, (float) waveArea.getX(), (float) waveArea.getRight());

    if (len > 0 && ! peakMin.empty())
    {
        g.setColour (theme::wave.withAlpha (0.92f));
        const int w = waveArea.getWidth();
        for (int x = 0; x < w; ++x)
        {
            const int b0 = (int) (x * span / w / peakBlock), b1 = juce::jmax (b0 + 1, (int) ((x + 1) * span / w / peakBlock));
            if (b0 >= (int) peakMin.size()) break;
            float lo = 0.0f, hi = 0.0f;
            for (int b = b0; b < juce::jmin (b1, (int) peakMin.size()); ++b)
            {
                lo = juce::jmin (lo, peakMin[(size_t) b]);
                hi = juce::jmax (hi, peakMax[(size_t) b]);
            }
            g.drawVerticalLine (waveArea.getX() + x, cy - hi * half, cy - lo * half + 1.0f);
        }
    }

    // threshold lines on the waveform (while waiting)
    if (state == RecState::idle || state == RecState::armed)
    {
        const float a = juce::Decibels::decibelsToGain (proc.sampler.thresholdDb) * half;
        g.setColour (theme::orange.withAlpha (0.6f));
        const float dashes[] = { 5.0f, 4.0f };
        for (float y : { cy - a, cy + a })
            g.drawDashedLine (juce::Line<float> ((float) waveArea.getX(), y, (float) waveArea.getRight(), y), dashes, 2, 1.0f);
    }

    // slice marks
    const auto marks = proc.getRecMarks();
    g.setFont (theme::font (13.0f, true));
    for (int i = 0; i < (int) marks.size(); ++i)
    {
        const float x = (float) waveArea.getX() + (float) (marks[(size_t) i] / span) * (float) waveArea.getWidth();
        g.setColour (theme::marker);
        g.fillRect (x - 0.6f, (float) waveArea.getY(), 1.2f, (float) waveArea.getHeight());
        const juce::Rectangle<float> tag (x + 1.0f, (float) waveArea.getY() + 4.0f, 22.0f, 18.0f);
        g.fillRect (tag);
        g.setColour (theme::markerText);
        g.drawText (juce::String (i + 2), tag, juce::Justification::centred);
    }

    // record head
    if (state == RecState::recording)
    {
        const float x = (float) waveArea.getX() + (float) (len / span) * (float) waveArea.getWidth();
        g.setColour (theme::red);
        g.fillRect (x - 1.0f, (float) waveArea.getY(), 2.0f, (float) waveArea.getHeight());
    }

    // nothing coming in?
    if (proc.sampler.source == RecSource::sidechain && silentTicks > 45 && len == 0 && proc.isStandaloneApp())
    {
        g.setColour (theme::textSoft);
        g.setFont (theme::font (15.0f));
        g.drawFittedText (proc.getNumAudioInputs() == 0
                              ? "No audio inputs.\nPick your audio interface in " + audioSettingsName + "."
                              : "No sound coming in.\n"
                                "Check the input you picked under INPUT, and in " + audioSettingsName + " untick "
                                "Mute audio input (it starts muted the first time).\n"
                                "Or set INPUT to SliceLab output to record what you play on the pads.",
                          waveArea.reduced (30), juce::Justification::centred, 5);
    }
    else if (proc.sampler.source == RecSource::sidechain && silentTicks > 45 && len == 0)
    {
        g.setColour (theme::textSoft);
        g.setFont (theme::font (15.0f));
        g.drawFittedText ("No sound coming in.\n"
                          "In Live, use the Sidechain menu on SliceLab's device (it says No Input) to pick "
                          "a track, or Ext. In for your audio interface.\n"
                          "Or set INPUT to SliceLab output to record what you play on the pads.",
                          waveArea.reduced (30), juce::Justification::centred, 5);
    }

    // ---- meter with the threshold
    g.setColour (theme::padPanel);
    g.fillRect (meterArea);
    const float yLevel = levelToY (meterDb);
    const juce::Colour meterCol = meterDb > -3.0f ? theme::red : meterDb > -12.0f ? theme::orange : theme::marker;
    g.setColour (meterCol);
    g.fillRect (juce::Rectangle<float> ((float) meterArea.getX() + 8.0f, yLevel, (float) meterArea.getWidth() - 16.0f,
                                        (float) meterArea.getBottom() - yLevel));
    g.setColour (theme::text);
    g.fillRect (juce::Rectangle<float> ((float) meterArea.getX() + 8.0f, levelToY (holdDb) - 1.0f, (float) meterArea.getWidth() - 16.0f, 2.0f));

    const float yt = levelToY (proc.sampler.thresholdDb);
    g.setColour (theme::orange);
    g.fillRect (juce::Rectangle<float> ((float) meterArea.getX(), yt - 1.0f, (float) meterArea.getWidth(), 2.0f));
    juce::Path tri;
    tri.addTriangle ((float) meterArea.getX() - 8.0f, yt - 6.0f, (float) meterArea.getX() - 8.0f, yt + 6.0f, (float) meterArea.getX(), yt);
    g.fillPath (tri);
    g.setColour (theme::textDim);
    g.setFont (theme::font (12.0f, true));
    g.drawText ("IN", meterArea.withY (meterArea.getY() - 20).withHeight (18), juce::Justification::centred);
}

//==============================================================================
SamplerPanel::SamplerPanel (SliceLabProcessor& p) : proc (p)
{
    input.setChoices ({ "Sidechain", "SliceLab output" });
    input.onChange = [this]
    {
        const SliceLabProcessor::HistoryEdit history (proc);
        auto& sm = proc.sampler;
        const int v = (int) input.getValue();
        if (! proc.isStandaloneApp()) { sm.source = v == 1 ? RecSource::resample : RecSource::sidechain; return; }

        const int n = juce::jmax (0, inputsListed), pairs = n / 2;
        if (n == 0)                  sm.source = v == 0 ? RecSource::sidechain : RecSource::resample;
        else if (v < pairs)               { sm.source = RecSource::sidechain; sm.inputFirst = 2 * v; sm.inputPair = true; }
        else if (v < pairs + n)      { sm.source = RecSource::sidechain; sm.inputFirst = v - pairs; sm.inputPair = false; }
        else                         sm.source = RecSource::resample;
        refresh();
    };
    channels.setChoices ({ "Stereo", "Mono" });
    channels.onChange = [this] { const SliceLabProcessor::HistoryEdit history (proc); proc.sampler.mono = (int) channels.getValue() == 1; };
    threshold.setRange (-60, 0, 1);
    threshold.textFromValue = [] (double v) { return juce::String ((int) v) + " dB"; };
    threshold.onChange = [this] { const SliceLabProcessor::HistoryEdit history (proc); proc.sampler.thresholdDb = (float) threshold.getValue(); };
    maxLength.setRange (5, 300, 5);
    maxLength.setDragScale (1.0);
    maxLength.setWheelStep (5.0);
    maxLength.textFromValue = [] (double v) { return juce::String ((int) v / 60) + ":" + juce::String ((int) v % 60).paddedLeft ('0', 2); };
    maxLength.valueFromText = [] (const juce::String& t)
    {
        if (t.contains (":")) return t.upToFirstOccurrenceOf (":", false, false).getDoubleValue() * 60.0
                                     + t.fromFirstOccurrenceOf (":", false, false).getDoubleValue();
        return t.getDoubleValue();
    };
    maxLength.onChange = [this] { const SliceLabProcessor::HistoryEdit history (proc); proc.sampler.maxSeconds = (int) maxLength.getValue(); };
    method.setChoices ({ "Sample", "Slice" });
    method.onChange = [this] { const SliceLabProcessor::HistoryEdit history (proc); proc.sampler.sliceMethod = (int) method.getValue() == 1; };
    for (auto* f : { &input, &channels, &threshold, &maxLength, &method }) addAndMakeVisible (f);
    for (auto* f : { &threshold, &maxLength })
    {
        f->onGestureStart = [this] { proc.beginHistoryEdit(); };
        f->onGestureEnd = [this] { proc.endHistoryEdit(); };
    }

    if (proc.isStandaloneApp())
        setAudioSettingsName (audioSettingsName);
    else
        input.setTooltip ("Sidechain: the audio Live sends to this device's sidechain input.\n"
                          "SliceLab output: resample what SliceLab plays.");
    method.setTooltip ("Sample: drop slice marks with ADD SLICE.\nSlice: pads and keys drop slice marks while recording.");

    arm.setTooltip ("Get ready: recording starts when the sound goes over the threshold");
    arm.onClick = [this]
    {
        proc.armRecording();
        refresh();
    };
    record.setTooltip ("Start recording now");
    record.onClick = [this] { proc.startRecording(); refresh(); };
    stop.onClick = [this] { proc.stopRecording(); refresh(); };
    addSlice.setTooltip ("Drop a slice mark where the recording is now");
    addSlice.onClick = [this] { proc.addRecordingMark(); };
    discard.onClick = [this]
    {
        proc.discardRecording();
        if (onStatus) onStatus ("Take discarded", false);
        refresh();
    };
    keep.getProperties().set ("primary", true);
    keep.onClick = [this]
    {
        const int idx = proc.keepRecording ("Recording " + juce::String (proc.getRecordingCount() + 1));
        if (idx < 0) { if (onStatus) onStatus ("Couldn't keep the take (is the library full?)", true); return; }
        if (onKept) onKept (idx);
    };
    for (auto* b : { &arm, &record, &stop, &addSlice, &discard, &keep }) addAndMakeVisible (b);

    // the main way in: Import, then the library of programs you already have
    importButton.getProperties().set ("primary", true);
    importButton.setTooltip ("Import samples: each becomes a program, ready to chop");
    importButton.onClick = [this] { if (onImport) onImport(); };
    libraryButton.setTooltip ("Open a program you already have in the library");
    libraryButton.onClick = [this] { if (onLibrary) onLibrary(); };
    addAndMakeVisible (importButton);
    addAndMakeVisible (libraryButton);
    refresh();
}

void SamplerPanel::tick()
{
    if (proc.isStandaloneApp() && proc.getNumAudioInputs() != inputsListed) refresh();
}

void SamplerPanel::buildInputChoices()
{
    const int n = proc.getNumAudioInputs();
    inputsListed = n;
    juce::StringArray items;
    for (int i = 0; i + 1 < n; i += 2) items.add ("In " + juce::String (i + 1) + "+" + juce::String (i + 2));
    for (int i = 0; i < n; ++i) items.add ("In " + juce::String (i + 1));
    if (n == 0) items.add ("No inputs");
    items.add ("SliceLab output");
    input.setChoices (items);
}

int SamplerPanel::inputIndexForSettings() const
{
    const auto& s = proc.sampler;
    const int n = juce::jmax (0, inputsListed), pairs = n / 2;
    if (s.source == RecSource::resample) return n == 0 ? 1 : pairs + n;
    if (n == 0) return 0;
    if (s.inputPair && s.inputFirst + 1 < n) return s.inputFirst / 2;
    if (! s.inputPair && s.inputFirst < n) return pairs + s.inputFirst;
    return 0;   // that input has gone: In 1+2 (as the recording falls back to)
}

void SamplerPanel::refresh()
{
    const auto& s = proc.sampler;
    if (proc.isStandaloneApp())
    {
        if (proc.getNumAudioInputs() != inputsListed) buildInputChoices();
        if (! input.isDragging()) input.setValue (inputIndexForSettings());
    }
    else if (! input.isDragging()) input.setValue (s.source == RecSource::resample ? 1 : 0);
    channels.setValue (proc.recordsMono() ? 1 : 0);
    if (! threshold.isDragging()) threshold.setValue (s.thresholdDb);
    if (! maxLength.isDragging()) maxLength.setValue (s.maxSeconds);
    method.setValue (s.sliceMethod ? 1 : 0);

    const auto st = proc.getRecState();
    const bool busy = st == RecState::armed || st == RecState::recording;
    for (auto* f : { &input, &channels, &maxLength }) f->setEnabled (! busy);
    // a single interface input always records mono
    if (proc.isStandaloneApp() && s.source == RecSource::sidechain && ! s.inputPair) channels.setEnabled (false);
    arm.setEnabled (st == RecState::idle || st == RecState::done);
    arm.setToggleState (st == RecState::armed, juce::dontSendNotification);
    record.setEnabled (st != RecState::recording);
    stop.setEnabled (busy);
    addSlice.setEnabled (st == RecState::recording);
    discard.setEnabled (st == RecState::done);
    keep.setEnabled (st == RecState::done);
}

void SamplerPanel::paint (juce::Graphics& g)
{
    g.setColour (theme::divider);
    g.drawVerticalLine (dividerX, 10.0f, (float) getHeight() - 10.0f);
}

void SamplerPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 6);

    // Import first: a tall button at the left, Library under it, then a divider before recording
    auto in = r.removeFromLeft (juce::jlimit (120, 190, r.getWidth() / 6));
    importButton.setBounds (in.removeFromTop (in.getHeight() * 3 / 5).reduced (0, 4));
    libraryButton.setBounds (in.reduced (0, 4));
    dividerX = r.getX() + 12;
    r.removeFromLeft (24);

    auto row1 = r.removeFromTop (r.getHeight() / 2).reduced (0, 2);
    auto row2 = r.reduced (0, 10);

    const int w = (row1.getWidth() - 40) / 5;
    for (auto* f : { &input, &channels, &threshold, &maxLength, &method })
    {
        f->setBounds (row1.removeFromLeft (w));
        row1.removeFromLeft (10);
    }

    // the buttons share what's left of the row: four, a gap, Discard, then Keep a little wider
    const int bw = juce::jlimit (70, 110, (row2.getWidth() - 8 * 5 - 16) * 2 / 13);
    for (auto* b : { &arm, &record, &stop, &addSlice })
    {
        b->setBounds (row2.removeFromLeft (bw));
        row2.removeFromLeft (8);
    }
    keep.setBounds (row2.removeFromRight (juce::jmin (190, bw * 5 / 3)));
    row2.removeFromRight (8);
    discard.setBounds (row2.removeFromRight (bw));
}

void SamplerPanel::setAudioSettingsName (const juce::String& name)
{
    audioSettingsName = name;
    if (proc.isStandaloneApp())
        input.setTooltip ("In 1+2 ...: your audio interface's inputs, as stereo pairs or one at a time (mono).\n"
                          "Pick the interface in " + name + ".\n"
                          "SliceLab output: resample what SliceLab plays.");
}
