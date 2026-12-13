#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

// The Dig page: Crate-Digger's sample search, built into SliceLab.
//
// SliceLab serves Crate-Digger's web page itself (from files built into the plugin, see
// external/crate-digger and Source/Dig/), so Dig needs nothing else installed. Two small
// scripts of SliceLab's own are added to the page: Source/Dig/slicelab-pre.js answers the
// page's calls to its helper and hands "Send to Edit" to SliceLab, and
// Source/Dig/slicelab-post.js limits the sources and results to what SliceLab ships.
class DigPage : public juce::Component
{
public:
    DigPage();
    ~DigPage() override;

    void open();
    void pausePreview();
    void resized() override;

    // Called with a folder holding sample.wav and sample.json (the same layout the
    // Crate-Digger app uses). Returns an empty string on success, or what went wrong.
    std::function<juce::String (const juce::File&)> onSample;

    // What every request from Dig says it is (also sent to Wikimedia as Api-User-Agent).
    static juce::String userAgent();

    // The page's files, as served to the browser. Public for the tests.
    static std::optional<juce::WebBrowserComponent::Resource> resource (const juce::String& path);

    // Checks and saves one sample sent from the page. Public for the tests.
    juce::var receiveSample (const juce::String& metadataJson, const juce::String& wavBase64);

private:
    class Browser;

    void showError (const juce::String&);

    juce::Label status;
    juce::TextButton retry { "Retry" };
    std::unique_ptr<Browser> browser;
};
