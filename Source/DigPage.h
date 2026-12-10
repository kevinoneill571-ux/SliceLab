#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

class DigPage : public juce::Component, private juce::Timer
{
public:
    DigPage();
    ~DigPage() override;

    void open();
    void pausePreview();
    void resized() override;

    std::function<void (const juce::File&)> onSample;

private:
    class Browser : public juce::WebBrowserComponent
    {
    public:
        Browser();
        void openLocal (int port);

    private:
        bool pageAboutToLoad (const juce::String&) override;
        void newWindowAttemptingToLoad (const juce::String&) override;
        juce::String origin;
    };

    void timerCallback() override;
    void stopHelper();
    void showError (const juce::String&);

    juce::Label status;
    juce::TextButton retry { "Retry" };
    std::unique_ptr<Browser> browser;
    juce::ChildProcess helper;
    juce::File transferFolder;
    uint32_t startedAt = 0;
};
