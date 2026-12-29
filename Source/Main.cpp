#include "MainComponent.h"
#include "Theme.h"
#include "FlatLook.h"
#include "PluginScanner.h"

using namespace juce;

class ShedLookAndFeel : public FlatLook
{
public:
    ShedLookAndFeel() { shedtheme::style (*this, true); }
};

class ShedApplication : public JUCEApplication
{
public:
    const String getApplicationName() override { return "Shed"; }
    const String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const String& commandLine) override
    {
        // launched by Shed as a plugin-scanning worker: no window, just scan what it's asked to
        if (pluginscan::startWorkerIfRequested (commandLine))
            return;

        LookAndFeel::setDefaultLookAndFeel (&lnf);

        PropertiesFile::Options o;
        o.applicationName = "Shed";
        o.filenameSuffix = ".settings";
        o.folderName = "Shed";
        o.osxLibrarySubFolder = "Application Support";
        props.setStorageParameters (o);

        shedtheme::apply (props.getUserSettings()->getIntValue ("theme", 1));
        window = std::make_unique<MainWindow> (props);

        auto arg = commandLine.unquoted().trim();
        if (arg.endsWithIgnoreCase (".shed") && File::isAbsolutePath (arg) && File (arg).existsAsFile())
            window->openOnStart (File (arg));
    }

    void shutdown() override
    {
        pluginscan::shutdownWorker();
        window.reset();
        props.closeFiles();
        LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

    void systemRequestedQuit() override
    {
        if (window != nullptr) window->content->requestQuit();
        else quit();
    }

    class MainWindow : public DocumentWindow
    {
    public:
        explicit MainWindow (ApplicationProperties& props)
            : DocumentWindow ("Shed", shedtheme::window(), DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            content = new MainComponent (props);
            addKeyListener (content);   // shortcuts work even when nothing inside has keyboard focus
            content->onTitleChange = [this] (const String& t) { setName (t); };
            setContentOwned (content, true);
           #if JUCE_MAC
            MenuBarModel::setMacMainMenu (content);
           #endif
            setResizable (true, true);
            setResizeLimits (900, 500, 10000, 10000);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
            content->grabKeyboardFocus();
            setName ("Shed " JUCE_APPLICATION_VERSION_STRING " - untitled");
        }

        ~MainWindow() override
        {
            removeKeyListener (content);
           #if JUCE_MAC
            MenuBarModel::setMacMainMenu (nullptr);
           #endif
            clearContentComponent();
        }

        void openOnStart (const File& f) { content->loadFrom (f); }

        void closeButtonPressed() override { content->requestQuit(); }

        MainComponent* content = nullptr;
    };

private:
    ShedLookAndFeel lnf;
    ApplicationProperties props;
    std::unique_ptr<MainWindow> window;
};

START_JUCE_APPLICATION (ShedApplication)
