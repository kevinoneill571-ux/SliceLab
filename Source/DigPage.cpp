#include "DigPage.h"

#if JUCE_MAC
 #include <unistd.h>
#endif

namespace
{
#if JUCE_MAC
    juce::File findHelper()
    {
        const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        for (const auto& root : { home.getChildFile ("Library/Audio/Plug-Ins"), juce::File ("/Library/Audio/Plug-Ins") })
            for (const auto* bundle : { "VST3/Crate-Digger.vst3", "Components/Crate-Digger.component" })
            {
                const auto script = root.getChildFile (bundle).getChildFile ("Contents/Resources/helper/plugin-helper.js");
                if (script.existsAsFile()) return script;
            }
        return {};
    }

    juce::StringArray nodeCommand()
    {
        const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        for (const auto& app : { juce::File ("/Applications/Crate-Digger.app"), home.getChildFile ("Applications/Crate-Digger.app") })
        {
            const auto electron = app.getChildFile ("Contents/MacOS/Electron");
            if (electron.existsAsFile())
                return { "/usr/bin/env", "ELECTRON_RUN_AS_NODE=1", electron.getFullPathName() };
        }
        for (const auto* path : { "/opt/homebrew/bin/node", "/usr/local/bin/node" })
            if (juce::File (path).existsAsFile()) return { path };
        return {};
    }
#endif
}

DigPage::Browser::Browser()
    : juce::WebBrowserComponent (Options{}.withKeepPageLoadedWhenBrowserIsHidden())
{
}

void DigPage::Browser::openLocal (int port)
{
    origin = "http://127.0.0.1:" + juce::String (port) + "/";
    goToURL (origin);
}

bool DigPage::Browser::pageAboutToLoad (const juce::String& url)
{
    if (url == "about:blank" || (origin.isNotEmpty() && url.startsWith (origin))) return true;
    newWindowAttemptingToLoad (url);
    return false;
}

void DigPage::Browser::newWindowAttemptingToLoad (const juce::String& url)
{
    if (url.startsWith ("https://") || url.startsWith ("http://"))
        juce::URL (url).launchInDefaultBrowser();
}

DigPage::DigPage()
{
    status.setJustificationType (juce::Justification::centred);
    status.setMinimumHorizontalScale (0.8f);
    addAndMakeVisible (status);
    retry.onClick = [this] { open(); };
    addChildComponent (retry);
}

DigPage::~DigPage()
{
    stopHelper();
}

void DigPage::open()
{
    if (isTimerRunning()) return;
    status.setText ("Opening Crate-Digger...", juce::dontSendNotification);
    retry.setVisible (false);

#if JUCE_MAC
    const auto script = findHelper();
    auto command = nodeCommand();
    if (! script.existsAsFile() || command.isEmpty())
    {
        showError ("Dig needs the Crate-Digger Mac app and its VST3 or AU installed.");
        return;
    }

    transferFolder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("dig-" + juce::Uuid().toString());
    if (transferFolder.createDirectory().failed())
    {
        showError ("Could not create the Dig sample transfer folder.");
        return;
    }
    command.add (script.getFullPathName());
    command.add (juce::String ((int) getpid()));
    command.add (transferFolder.getFullPathName());
    if (! helper.start (command, 0))
    {
        showError ("Could not start Crate-Digger.");
        return;
    }
    startedAt = juce::Time::getMillisecondCounter();
    startTimer (150);
#else
    showError ("Dig is available on macOS.");
#endif
}

void DigPage::pausePreview()
{
    if (browser != nullptr)
        browser->evaluateJavascript ("if (typeof stopAudio === 'function') stopAudio(); "
                                     "if (typeof stemStop === 'function') stemStop();");
}

void DigPage::resized()
{
    auto centre = getLocalBounds().withSizeKeepingCentre (getWidth() - 20, 64);
    status.setBounds (centre.removeFromTop (34));
    retry.setBounds (centre.withSizeKeepingCentre (100, 26));
    if (browser != nullptr) browser->setBounds (getLocalBounds());
}

void DigPage::timerCallback()
{
    if (! helper.isRunning())
    {
        showError ("Crate-Digger closed. Retry to reopen Dig.");
        return;
    }
    if (browser == nullptr)
    {
        const auto ready = transferFolder.getChildFile ("ready");
        const auto portText = ready.loadFileAsString().trim();
        const int port = portText.getIntValue();
        if (portText.containsOnly ("0123456789") && port >= 1 && port <= 65535)
        {
            browser = std::make_unique<Browser>();
            status.setText ({}, juce::dontSendNotification);
            addAndMakeVisible (*browser);
            resized();
            browser->openLocal (port);
        }
        else if (juce::Time::getMillisecondCounter() - startedAt >= 12000)
        {
            showError ("Crate-Digger did not start. Check that its plugins are up to date and retry.");
        }
        return;
    }

    const auto pending = transferFolder.getChildFile ("pending");
    if (pending.isDirectory() && onSample)
    {
        onSample (pending);
        pending.deleteRecursively();
    }
}

void DigPage::stopHelper()
{
    stopTimer();
    browser.reset();
    if (helper.isRunning()) helper.kill();
    if (transferFolder.isDirectory()) transferFolder.deleteRecursively();
    transferFolder = juce::File{};
}

void DigPage::showError (const juce::String& message)
{
    stopHelper();
    status.setText (message, juce::dontSendNotification);
    retry.setVisible (true);
}
