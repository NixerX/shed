// Shed Live — a multitrack backing-track player in the spirit of the Cymatic LP-16.
#include "LiveComponent.h"
#include "../../Source/FlatLook.h"

class ShedLiveApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return "Shed Live"; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override          { return false; }

    void initialise (const juce::String& commandLine) override
    {
        juce::LookAndFeel::setDefaultLookAndFeel (&lnf);
        window = std::make_unique<MainWindow>();

        // shedlive [--fullscreen] [path/to/set.json]
        auto args = juce::StringArray::fromTokens (commandLine, true);
        for (auto a : args)
        {
            a = a.unquoted();
            if (a == "--fullscreen")
                juce::Desktop::getInstance().setKioskModeComponent (window.get(), false);
            else if (a.endsWithIgnoreCase (".json") && juce::File::isAbsolutePath (a) && juce::File (a).existsAsFile())
                window->live->openSet (juce::File (a));
        }
    }

    void shutdown() override { window.reset(); juce::LookAndFeel::setDefaultLookAndFeel (nullptr); }
    void systemRequestedQuit() override { quit(); }

private:
    FlatLook lnf;
    struct MainWindow : public juce::DocumentWindow
    {
        MainWindow()
            : juce::DocumentWindow ("Shed Live " JUCE_APPLICATION_VERSION_STRING, juce::Colour (0xff121214), juce::DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            live = new LiveComponent();
            setContentOwned (live, true);
            setResizable (true, true);
            setResizeLimits (760, 460, 10000, 10000);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
            live->grabKeyboardFocus();
        }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }

        LiveComponent* live = nullptr;
    };

    std::unique_ptr<MainWindow> window;
};

START_JUCE_APPLICATION (ShedLiveApplication)
