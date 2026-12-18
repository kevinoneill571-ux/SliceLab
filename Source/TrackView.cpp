#include "TrackView.h"
#include <cmath>

using namespace slicelab;

//==============================================================================
// TrackWaveView
//==============================================================================
TrackWaveView::TrackWaveView (SliceLabProcessor& p) : proc (p) {}

const Track* TrackWaveView::track() const
{
    return proc.currentTrack >= 0 && proc.currentTrack < proc.getNumTracks() ? &proc.getTrack (proc.currentTrack)
                                                                            : nullptr;
}

float TrackWaveView::sampleToX (const Track& t, double s) const
{
    const int n = juce::jmax (1, t.sample.numSamples());
    return (float) waveArea.getX() + (float) (s / n) * (float) waveArea.getWidth();
}

int TrackWaveView::chopAt (const Track& t, float x) const
{
    const int n = t.sample.numSamples();
    if (n <= 0 || waveArea.getWidth() <= 0) return -1;
    const double pos = (x - waveArea.getX()) / (double) waveArea.getWidth() * n;
    const auto& chops = t.sample.slices;
    for (int i = 0; i < (int) chops.size(); ++i)
        if (pos >= chops[(size_t) i].start && pos < chops[(size_t) i].end) return i;
    return -1;
}

void TrackWaveView::rebuildPeaks (const Track& t, int width)
{
    peaksUid = t.uid;
    peaksWidth = width;
    peakMin.assign ((size_t) juce::jmax (0, width), 0.0f);
    peakMax.assign ((size_t) juce::jmax (0, width), 0.0f);

    const auto& a = t.sample.audio;
    const int n = a.getNumSamples();
    if (n <= 0 || width <= 0) return;

    for (int x = 0; x < width; ++x)
    {
        const int s0 = (int) ((juce::int64) x * n / width);
        const int s1 = juce::jmax (s0 + 1, (int) ((juce::int64) (x + 1) * n / width));
        float mn = 0.0f, mx = 0.0f;
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
        {
            const auto* d = a.getReadPointer (ch);
            for (int i = s0; i < juce::jmin (s1, n); ++i)
            {
                mn = juce::jmin (mn, d[i]);
                mx = juce::jmax (mx, d[i]);
            }
        }
        peakMin[(size_t) x] = mn;
        peakMax[(size_t) x] = mx;
    }
}

void TrackWaveView::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    g.setColour (theme::waveOut);
    g.fillRect (bounds);

    auto top = bounds.withHeight (26);
    waveArea = bounds.withTrimmedTop (26).withTrimmedBottom (4);

    g.setColour (theme::screen);
    g.fillRect (top);

    const auto* t = track();
    if (t == nullptr)
    {
        g.setColour (theme::textSoft);
        g.setFont (theme::font (24.0f, true));
        g.drawText ("NO TRACKS YET", waveArea.withTrimmedBottom (waveArea.getHeight() / 2), juce::Justification::centredBottom);
        g.setFont (theme::font (16.0f));
        g.setColour (theme::textDim);
        g.drawFittedText ("Chop a sample in SAMPLE EDIT, then press SLICE TO NEW TRACK.\n"
                          "Your pads play the track on screen. Each track can also have its own MIDI channel (2-16)\n"
                          "for separate MIDI tracks in Live. You can also LOAD FILE to open a saved track.",
                          waveArea.withTrimmedTop (waveArea.getHeight() / 2 + 8).reduced (20, 0),
                          juce::Justification::centredTop, 4);
        return;
    }

    const auto& chops = t->sample.slices;
    const int selPad = proc.selectedTrackPad;
    const int selChop = t->padHasChop (selPad) ? t->padChop[(size_t) selPad] : -1;

    // header line
    g.setFont (theme::font (13.5f, true));
    g.setColour (theme::textSoft);
    const auto len = t->sample.sampleRate > 0 ? t->sample.numSamples() / t->sample.sampleRate : 0.0;
    g.drawText (juce::String (chops.size()) + " CHOPS  -  " + juce::String (len, 2) + " S  -  "
                    + juce::String::formatted ("PAD %c%02d", 'A' + selPad / 16, selPad % 16 + 1)
                    + (selChop >= 0 ? "  PLAYS CHOP " + juce::String (selChop + 1) : juce::String ("  IS EMPTY")),
                top.reduced (10, 0), juce::Justification::centredLeft);
    g.setFont (theme::font (13.0f));
    g.setColour (theme::textDim);
    g.drawText ("Click a chop to put it on the selected pad", top.reduced (10, 0), juce::Justification::centredRight);

    // chop regions
    for (int i = 0; i < (int) chops.size(); ++i)
    {
        const float x0 = sampleToX (*t, chops[(size_t) i].start), x1 = sampleToX (*t, chops[(size_t) i].end);
        g.setColour (i == selChop ? theme::waveSel : theme::waveBg);
        g.fillRect (juce::Rectangle<float> (x0, (float) waveArea.getY(), juce::jmax (1.0f, x1 - x0), (float) waveArea.getHeight()));
    }

    // waveform
    if (peaksUid != t->uid || peaksWidth != waveArea.getWidth())
        rebuildPeaks (*t, waveArea.getWidth());

    const float mid = (float) waveArea.getCentreY(), half = waveArea.getHeight() * 0.45f;
    g.setColour (theme::wave);
    for (int x = 0; x < (int) peakMin.size(); ++x)
        g.drawVerticalLine (waveArea.getX() + x, mid - peakMax[(size_t) x] * half, mid - peakMin[(size_t) x] * half + 1.0f);

    // chop lines and numbered tags (which pads play each chop shows in the pads below)
    g.setFont (theme::font (13.0f, true));
    for (int i = 0; i < (int) chops.size(); ++i)
    {
        const float x = sampleToX (*t, chops[(size_t) i].start);
        g.setColour (theme::marker);
        g.drawVerticalLine ((int) x, (float) waveArea.getY(), (float) waveArea.getBottom());
        const juce::Rectangle<float> tag (x, (float) waveArea.getY(), 24.0f, 17.0f);
        g.fillRect (tag);
        g.setColour (theme::markerText);
        g.drawText (juce::String (i + 1), tag, juce::Justification::centred);
    }
    if (selChop >= 0)
    {
        const float x0 = sampleToX (*t, chops[(size_t) selChop].start), x1 = sampleToX (*t, chops[(size_t) selChop].end);
        g.setColour (theme::ledSel);
        g.drawRect (juce::Rectangle<float> (x0, (float) waveArea.getY(), juce::jmax (2.0f, x1 - x0), (float) waveArea.getHeight()), 2.0f);
    }

    // playheads of this track's voices
    g.setColour (theme::bright);
    for (size_t v = 0; v < proc.voicePlayheads.size(); ++v)
    {
        if (proc.voiceSources[v].load (std::memory_order_relaxed) != proc.currentTrack) continue;
        const int p = proc.voicePlayheads[v].load (std::memory_order_relaxed);
        if (p < 0 || p > t->sample.numSamples()) continue;
        const float x = sampleToX (*t, p);
        g.drawVerticalLine ((int) x, (float) waveArea.getY(), (float) waveArea.getBottom());
    }
}

void TrackWaveView::mouseDown (const juce::MouseEvent& e)
{
    const auto* t = track();
    if (t == nullptr || ! waveArea.contains (e.getPosition())) return;
    const int c = chopAt (*t, (float) e.x);
    if (c < 0) return;

    const int pad = proc.selectedTrackPad;
    proc.assignChopToPad (proc.currentTrack, pad, c);
    heldTrack = proc.currentTrack;
    heldPad = pad;
    proc.uiNoteOn (heldTrack, heldPad, 0.9f);
    if (onStatus)
        onStatus (juce::String::formatted ("Chop %d is on pad %c%02d", c + 1, 'A' + pad / 16, pad % 16 + 1), false);
    repaint();
}

void TrackWaveView::mouseUp (const juce::MouseEvent&)
{
    if (heldPad >= 0) proc.uiNoteOff (heldTrack, heldPad);
    heldPad = heldTrack = -1;
}

//==============================================================================
// TrackPanel
//==============================================================================
namespace
{
    void layoutCells (juce::Rectangle<int> row, std::initializer_list<std::pair<juce::Component*, float>> items, int gap)
    {
        float total = 0.0f;
        for (auto& [c, w] : items) total += w;
        const float unit = (row.getWidth() - gap * ((int) items.size() - 1)) / juce::jmax (1.0f, total);
        for (auto& [c, w] : items)
        {
            c->setBounds (row.removeFromLeft ((int) (unit * w)));
            row.removeFromLeft (gap);
        }
    }
}

TrackPanel::TrackPanel (SliceLabProcessor& p) : proc (p)
{
    auto signedText = [] (int decimals, juce::String suffix)
    {
        return [decimals, suffix] (double v) { return (v > 0 ? "+" : "") + juce::String (v, decimals) + suffix; };
    };

    chop.setChoices ({ "None" });
    chop.onChange = [this]
    {
        if (! hasTrack()) return;
        proc.assignChopToPad (proc.currentTrack, proc.selectedTrackPad, (int) chop.getValue() - 1);
    };
    addAndMakeVisible (chop);

    setup (tune, -36, 36, 1, 0, signedText (0, " st"), [] (Slice& s, float v) { s.tuneSemis = v; });
    setup (fine, -100, 100, 1, 0, signedText (0, " ct"), [] (Slice& s, float v) { s.fineCents = v; });
    setup (level, -48, 12, 0.1, 0, signedText (1, " dB"), [] (Slice& s, float v) { s.gainDb = v; });
    setup (pan, -1, 1, 0.01, 0,
           [] (double v)
           {
               const int pct = (int) std::round (std::abs (v) * 100.0);
               return pct == 0 ? juce::String ("C") : juce::String (pct) + (v < 0 ? " L" : " R");
           },
           [] (Slice& s, float v) { s.pan = v; });
    setup (attack, 0, 2000, 1, 0, [] (double v) { return juce::String ((int) v) + " ms"; },
           [] (Slice& s, float v) { s.attackMs = v; });
    setup (decay, 0, 5000, 1, 30, [] (double v) { return juce::String ((int) v) + " ms"; },
           [] (Slice& s, float v) { s.decayMs = v; });
    attack.setDragScale (4.0);
    decay.setDragScale (8.0);
    pan.setDragScale (0.01);

    makePill (reverse, "Play this pad backwards");
    reverse.onClick = [this]
    {
        const bool on = reverse.getToggleState();
        editPad ([on] (Slice& s) { s.reverse = on; });
    };
    addAndMakeVisible (reverse);

    trigger.onChange = [this] (int idx)
    {
        const auto m = idx == 1 ? TriggerMode::noteOn : TriggerMode::oneShot;
        editPad ([m] (Slice& s) { s.mode = m; });
    };
    addAndMakeVisible (trigger);

    juce::StringArray groups { "Off" };
    for (int i = 1; i <= 16; ++i) groups.add (juce::String (i));
    mute.setChoices (groups);
    mute.onChange = [this]
    {
        const int g = (int) mute.getValue();
        editPad ([g] (Slice& s) { s.muteGroup = g; });
    };
    addAndMakeVisible (mute);

    // None (no channel of its own), then 2-16 (channel 1 plays what's on screen)
    juce::StringArray channels { "None" };
    for (int i = SliceLabProcessor::kFirstTrackChannel; i <= 16; ++i) channels.add (juce::String (i));
    channel.setChoices (channels);
    channel.setTooltip ("The MIDI channel this track listens on (2-16), for its own MIDI track in Live.\n"
                        "None: MIDI never reaches it; it plays from its pads, the screen and its patterns.");
    channel.onChange = [this]
    {
        if (! hasTrack()) return;
        proc.setTrackChannel (proc.currentTrack, channelOfChoice ((int) channel.getValue()));
        const auto name = "Track " + juce::String (proc.currentTrack + 1);
        if (proc.getTrack (proc.currentTrack).midiChannel <= 0)
        {
            status (name + " has no MIDI channel of its own now: it plays from its pads, the screen and its patterns");
            return;
        }
        const auto said = name + " now listens on MIDI channel " + juce::String (proc.getTrack (proc.currentTrack).midiChannel);
        const auto clash = proc.trackChannelClash (proc.currentTrack);
        status (clash.isEmpty() ? said : said + ", " + clash, clash.isNotEmpty());
    };
    addAndMakeVisible (channel);

    padsCut.setChoices ({ "Off", "Same pad", "Any pad" });
    padsCut.setTooltip ("What a new hit stops.\nAny pad: whatever this track was playing (one sound at a time).\n"
                        "Same pad: that pad's last hit.\nOff: hits overlap.");
    padsCut.onChange = [this]
    {
        if (! hasTrack()) return;
        proc.setTrackPadsCut (proc.currentTrack, (slicelab::Track::PadsCut) (int) padsCut.getValue());
    };
    addAndMakeVisible (padsCut);

    rename.onClick = [this] { renameCurrent(); };
    save.onClick   = [this] { saveCurrent(); };
    load.onClick   = [this] { loadTrack(); };
    remove.onClick = [this] { deleteCurrent(); };
    save.setTooltip ("Save this track (audio, chops and pads) as a .slicetrack file");
    load.setTooltip ("Open a saved .slicetrack file as a new track");
    remove.setTooltip ("Delete this track");
    for (auto* b : { &rename, &save, &load, &remove }) addAndMakeVisible (b);

    refresh();
}

void TrackPanel::setup (DataField& f, double min, double max, double step, double def,
                        std::function<juce::String (double)> text, std::function<void (Slice&, float)> apply)
{
    f.setRange (min, max, step);
    f.setValue (def);
    f.textFromValue = std::move (text);
    f.onGestureStart = [this] { proc.beginHistoryEdit(); };
    f.onGestureEnd = [this] { proc.endHistoryEdit(); };
    f.onChange = [this, &f, apply]
    {
        const float v = (float) f.getValue();
        editPad ([apply, v] (Slice& s) { apply (s, v); });
    };
    addAndMakeVisible (f);
}

void TrackPanel::editPad (const std::function<void (Slice&)>& fn)
{
    if (hasTrack()) proc.setTrackPadParams (proc.currentTrack, proc.selectedTrackPad, fn);
}

void TrackPanel::refresh()
{
    const bool has = hasTrack();
    for (auto* c : getChildren()) c->setEnabled (has);
    load.setEnabled (proc.getNumTracks() < SliceLabProcessor::kMaxTracks);
    if (! has) return;

    const auto& t = proc.getTrack (proc.currentTrack);
    const int pad = juce::jlimit (0, Track::numPads - 1, proc.selectedTrackPad);
    const bool padUsed = t.padHasChop (pad);

    const int numChops = (int) t.sample.slices.size();
    if (numChops != lastNumChops)
    {
        lastNumChops = numChops;
        juce::StringArray items { "None" };
        for (int i = 1; i <= numChops; ++i) items.add (juce::String (i));
        chop.setChoices (items);
    }
    chop.setValue (padUsed ? t.padChop[(size_t) pad] + 1 : 0);

    // pad settings only mean something once the pad has a chop
    for (juce::Component* c : { (juce::Component*) &tune, (juce::Component*) &fine, (juce::Component*) &level,
                                (juce::Component*) &pan, (juce::Component*) &attack, (juce::Component*) &decay,
                                (juce::Component*) &reverse, (juce::Component*) &trigger, (juce::Component*) &mute })
        c->setEnabled (padUsed);

    const auto& s = t.pads[(size_t) pad];
    auto set = [] (DataField& f, double v) { if (! f.isDragging()) f.setValue (v); };
    set (tune, s.tuneSemis);
    set (fine, s.fineCents);
    set (level, s.gainDb);
    set (pan, s.pan);
    set (attack, s.attackMs);
    set (decay, s.decayMs);
    mute.setValue (s.muteGroup);
    channel.setValue (choiceOfChannel (t.midiChannel));
    padsCut.setValue ((int) t.padsCut);
    reverse.setToggleState (s.reverse, juce::dontSendNotification);
    trigger.setSelected (s.mode == TriggerMode::noteOn ? 1 : 0);
    decay.setLabel (s.mode == TriggerMode::noteOn ? "Release" : "Decay");
}

void TrackPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 6);
    auto row1 = r.removeFromTop (r.getHeight() / 2).reduced (0, 2);
    auto row2 = r.reduced (0, 4);

    layoutCells (row1, { { &chop, 0.9f }, { &tune, 1.0f }, { &fine, 1.0f }, { &level, 1.0f }, { &pan, 1.0f },
                         { &attack, 1.0f }, { &decay, 1.0f } }, 10);

    reverse.setBounds (row2.removeFromLeft (84).reduced (0, 6));
    row2.removeFromLeft (10);
    trigger.setBounds (row2.removeFromLeft (juce::jmin (200, row2.getWidth() / 4)).reduced (0, 6));
    row2.removeFromLeft (10);
    mute.setBounds (row2.removeFromLeft (90));
    row2.removeFromLeft (8);
    channel.setBounds (row2.removeFromLeft (80));
    row2.removeFromLeft (8);
    padsCut.setBounds (row2.removeFromLeft (110));
    row2.removeFromLeft (14);
    layoutCells (row2.reduced (0, 6), { { &rename, 1.0f }, { &save, 1.1f }, { &load, 1.1f }, { &remove, 1.0f } }, 6);
}

//==============================================================================
void TrackPanel::renameCurrent()
{
    if (! hasTrack()) return;
    auto* w = new juce::AlertWindow ("Rename track", "New name for track " + juce::String (proc.currentTrack + 1) + ":",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", proc.getTrack (proc.currentTrack).name);
    w->addButton ("Rename", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    const int index = proc.currentTrack;
    juce::Component::SafePointer<TrackPanel> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, index] (int result)
    {
        if (safe == nullptr || result != 1) return;
        const auto name = w->getTextEditorContents ("name");
        if (index < safe->proc.getNumTracks()) safe->proc.renameTrack (index, name);
    }), true);
}

void TrackPanel::saveCurrent()
{
    if (! hasTrack()) return;
    const int index = proc.currentTrack;
    const auto& t = proc.getTrack (index);
    const auto start = juce::File::getSpecialLocation (juce::File::userMusicDirectory)
                           .getChildFile (juce::File::createLegalFileName (t.name) + SliceLabProcessor::kTrackFileExtension);
    chooser = std::make_unique<juce::FileChooser> ("Save track", start, "*.slicetrack");

    juce::Component::SafePointer<TrackPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting
                              | juce::FileBrowserComponent::canSelectFiles,
                          [safe, index] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              auto f = fc.getResult();
                              if (f == juce::File() || index >= safe->proc.getNumTracks()) return;
                              f = f.withFileExtension (SliceLabProcessor::kTrackFileExtension);
                              juce::String error;
                              if (safe->proc.saveTrackToFile (index, f, error))
                                  safe->status ("Saved " + f.getFileName());
                              else
                                  safe->status (error, true);
                          });
}

void TrackPanel::loadTrack()
{
    chooser = std::make_unique<juce::FileChooser> ("Load track",
                                                   juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                   "*.slicetrack");
    juce::Component::SafePointer<TrackPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              const auto f = fc.getResult();
                              if (! f.existsAsFile()) return;
                              juce::String error;
                              const int idx = safe->proc.loadTrackFromFile (f, error);
                              if (idx < 0) { safe->status (error, true); return; }
                              safe->status (loadedText (safe->proc, idx, f.getFileName()));
                          });
}

juce::String TrackPanel::loadedText (const SliceLabProcessor& proc, int idx, const juce::String& fileName)
{
    const int ch = proc.getTrack (idx).midiChannel;
    return "Loaded " + fileName + " as track " + juce::String (idx + 1)
         + (ch > 0 ? " on MIDI channel " + juce::String (ch)
                   : juce::String (", with no MIDI channel of its own (every one is taken): it plays from its pads and patterns"));
}

void TrackPanel::deleteCurrent()
{
    if (! hasTrack()) return;
    const int index = proc.currentTrack;
    const auto name = proc.getTrack (index).name;
    juce::Component::SafePointer<TrackPanel> safe (this);
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::WarningIcon)
                                      .withTitle ("Delete track")
                                      .withMessage ("Delete track " + juce::String (index + 1) + " (" + name
                                                    + ")? This can't be undone.")
                                      .withButton ("Delete")
                                      .withButton ("Cancel")
                                      .withAssociatedComponent (this),
                                  [safe, index] (int result)
                                  {
                                      if (safe == nullptr || result != 1 || index >= safe->proc.getNumTracks()) return;
                                      safe->proc.deleteTrack (index);
                                      safe->status ("Deleted track " + juce::String (index + 1));
                                  });
}
