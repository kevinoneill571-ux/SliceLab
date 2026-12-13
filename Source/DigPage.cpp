#include "DigPage.h"
#include "DigAssets.h"

namespace
{
    // Biggest sample the page may send: about 20 minutes of 48 kHz 24-bit stereo, the
    // longest SliceLab loads anyway.
    constexpr size_t kMaxWavBytes = 360u * 1024u * 1024u;

    juce::String mimeTypeFor (const juce::String& name)
    {
        const auto ext = name.fromLastOccurrenceOf (".", false, false).toLowerCase();
        if (ext == "html") return "text/html";
        if (ext == "css")  return "text/css";
        if (ext == "js")   return "text/javascript";
        if (ext == "svg")  return "image/svg+xml";
        if (ext == "json") return "application/json";
        if (ext == "png")  return "image/png";
        return "application/octet-stream";
    }

    const char* findAsset (const juce::String& fileName, int& size)
    {
        for (int i = 0; i < DigAssets::namedResourceListSize; ++i)
            if (fileName == DigAssets::originalFilenames[i])
                return DigAssets::getNamedResource (DigAssets::namedResourceList[i], size);
        size = 0;
        return nullptr;
    }

    // Crate-Digger's index.html, with SliceLab's two scripts added: one before anything
    // else runs, one just before the app starts.
    juce::String digIndexHtml()
    {
        int size = 0;
        const auto* data = findAsset ("index.html", size);
        if (data == nullptr) return {};
        auto html = juce::String::fromUTF8 (data, size);
        html = html.replaceFirstOccurrenceOf ("<head>", "<head>\n  <script src=\"slicelab-pre.js\"></script>");
        const auto appTag = html.indexOf ("<script src=\"js/app.js");
        if (appTag < 0) return {};
        return html.substring (0, appTag) + "<script src=\"slicelab-post.js\"></script>\n  " + html.substring (appTag);
    }

    std::vector<std::byte> bytesOf (const void* data, size_t size)
    {
        const auto* p = static_cast<const std::byte*> (data);
        return { p, p + size };
    }

    bool isWav (const juce::MemoryBlock& wav)
    {
        return wav.getSize() > 44
            && std::memcmp (wav.getData(), "RIFF", 4) == 0
            && std::memcmp (static_cast<const char*> (wav.getData()) + 8, "WAVE", 4) == 0;
    }

    juce::var failure (const juce::String& says)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("ok", false);
        o->setProperty ("says", says);
        return o;
    }
}

//==============================================================================
std::optional<juce::WebBrowserComponent::Resource> DigPage::resource (const juce::String& path)
{
    // Every file is looked up by its name alone: Crate-Digger's file names are all
    // different, and the browser never gets to ask for anything that isn't built in.
    const auto name = path == "/" || path.isEmpty() ? juce::String ("index.html")
                                                    : path.fromLastOccurrenceOf ("/", false, false);
    if (name == "index.html")
    {
        const auto html = digIndexHtml();
        if (html.isEmpty()) return std::nullopt;
        return juce::WebBrowserComponent::Resource { bytesOf (html.toRawUTF8(), html.getNumBytesAsUTF8()), "text/html" };
    }
    int size = 0;
    if (const auto* data = findAsset (name, size))
        return juce::WebBrowserComponent::Resource { bytesOf (data, (size_t) size), mimeTypeFor (name) };
    return std::nullopt;
}

juce::String DigPage::userAgent()
{
    // TODO before release: add the SliceLab website or support address here, which
    // Wikimedia asks every app to include.
    return "SliceLab/" SLICELAB_VERSION " (Dig sample search; built on Crate-Digger)";
}

juce::var DigPage::receiveSample (const juce::String& metadataJson, const juce::String& wavBase64)
{
    if (! onSample) return failure ("SliceLab isn't ready for samples yet.");
    if ((size_t) wavBase64.length() > kMaxWavBytes / 3 * 4 + 4)
        return failure ("That sample is too long for SliceLab. Choose a shorter section.");

    juce::var metadata;
    if (metadataJson.length() > 16384 || juce::JSON::parse (metadataJson, metadata).failed() || ! metadata.isObject())
        return failure ("The sample's details didn't arrive.");

    juce::MemoryOutputStream wav;
    if (! juce::Base64::convertFromBase64 (wav, wavBase64) || ! isWav (wav.getMemoryBlock()))
        return failure ("The sample didn't arrive as a WAV file.");

    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("SliceLab-dig-" + juce::Uuid().toString());
    if (folder.createDirectory().failed()
        || ! folder.getChildFile ("sample.wav").replaceWithData (wav.getData(), wav.getDataSize())
        || ! folder.getChildFile ("sample.json").replaceWithText (juce::JSON::toString (metadata)))
    {
        folder.deleteRecursively();
        return failure ("SliceLab couldn't save the sample. Check that your disk isn't full.");
    }

    const auto error = onSample (folder);
    folder.deleteRecursively();
    if (error.isNotEmpty()) return failure (error);

    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", true);
    return o;
}

//==============================================================================
class DigPage::Browser : public juce::WebBrowserComponent
{
public:
    explicit Browser (DigPage& page)
        : juce::WebBrowserComponent (Options{}
              .withNativeIntegrationEnabled()
              .withKeepPageLoadedWhenBrowserIsHidden()
              .withUserAgent (DigPage::userAgent())
              .withInitialisationData ("userAgent", DigPage::userAgent())
              .withResourceProvider ([] (const juce::String& path) { return DigPage::resource (path); })
              .withNativeFunction ("sliceLabSend", [&page] (const juce::Array<juce::var>& args, NativeFunctionCompletion done)
              {
                  if (args.size() != 2) { done (failure ("The sample didn't arrive in one piece.")); return; }
                  done (page.receiveSample (args[0].toString(), args[1].toString()));
              }))
    {
    }

private:
    // Only SliceLab's own page opens inside Dig. Links to archive pages, licenses and
    // credits open in your web browser.
    bool pageAboutToLoad (const juce::String& url) override
    {
        if (url == "about:blank" || url.startsWith (getResourceProviderRoot())) return true;
        newWindowAttemptingToLoad (url);
        return false;
    }

    void newWindowAttemptingToLoad (const juce::String& url) override
    {
        if (url.startsWith ("https://") || url.startsWith ("http://"))
            juce::URL (url).launchInDefaultBrowser();
    }
};

DigPage::DigPage()
{
    status.setJustificationType (juce::Justification::centred);
    status.setMinimumHorizontalScale (0.8f);
    addAndMakeVisible (status);
    retry.onClick = [this] { browser.reset(); open(); };
    addChildComponent (retry);
}

DigPage::~DigPage() = default;

void DigPage::open()
{
    if (browser != nullptr) return;
    retry.setVisible (false);
    if (! resource ("/").has_value())
    {
        showError ("Dig's files are missing from this copy of SliceLab. Reinstall SliceLab.");
        return;
    }
    status.setText ({}, juce::dontSendNotification);
    browser = std::make_unique<Browser> (*this);
    addAndMakeVisible (*browser);
    resized();
    browser->goToURL (juce::WebBrowserComponent::getResourceProviderRoot());
}

void DigPage::pausePreview()
{
    if (browser != nullptr)
        browser->evaluateJavascript ("if (typeof stopAudio === 'function') stopAudio();");
}

void DigPage::resized()
{
    auto centre = getLocalBounds().withSizeKeepingCentre (getWidth() - 20, 64);
    status.setBounds (centre.removeFromTop (34));
    retry.setBounds (centre.withSizeKeepingCentre (100, 26));
    if (browser != nullptr) browser->setBounds (getLocalBounds());
}

void DigPage::showError (const juce::String& message)
{
    browser.reset();
    status.setText (message, juce::dontSendNotification);
    retry.setVisible (true);
}
