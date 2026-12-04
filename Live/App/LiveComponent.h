#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "ShowController.h"

// Sends the engine's MIDI out, per channel, to the right device: the song's own route for
// that channel, else the default map from Settings, else the main MIDI output. Delayed by the
// audio output latency so program changes land with the audio you actually hear.
class AppMidiSink : public shedlive::MidiSink
{
public:
    AppMidiSink();
    void setMainOutput (const juce::String& deviceName);          // "" = none
    void setDefaultRoutes (const std::array<juce::String, 16>&);
    void setClockOutput (const juce::String& deviceName);            // "" = main out
    juce::String getClockOutput() const { return clockName; }
    void ensureOpen (const juce::StringArray& deviceNames);       // message thread
    juce::String getMainOutput() const { return mainName; }
    const std::array<juce::String, 16>& getDefaultRoutes() const { return defaultRoutes; }
    void setLatencyMs (double ms) { latencyMs = ms; }
    void sendBlock (const juce::MidiBuffer&, int numSamples, double sampleRate,
                    const std::array<juce::String, 16>* routes) override;

private:
    juce::MidiOutput* find (const juce::String& name) const;

    juce::SpinLock lock;
    std::map<juce::String, std::unique_ptr<juce::MidiOutput>> outputs;  // by device name
    juce::String mainName, clockName;
    std::array<juce::String, 16> defaultRoutes;
    std::atomic<double> latencyMs { 0.0 };
    std::array<juce::MidiBuffer, 8> scratch;
};

//==============================================================================
enum class Action { Play, Stop, PlayStop, Next, Previous, Continue, NextSection, PrevSection, Count };
juce::String actionName (Action);

struct MidiBinding
{
    enum Type { None, CC, PC, Note };
    Type type = None;
    int channel = 0, number = 0;
    bool matches (const juce::MidiMessage&) const;
    juce::String describe() const;
    juce::String toString() const;
    static MidiBinding fromString (const juce::String&);
    static MidiBinding fromMessage (const juce::MidiMessage&);
};

class ShowDisplay;

//==============================================================================
class LiveComponent : public juce::Component,
                      public juce::DragAndDropContainer,
                      public juce::DragAndDropTarget,
                      public juce::FileDragAndDropTarget,
                      private juce::AudioIODeviceCallback,
                      private juce::MidiInputCallback,
                      private juce::ChangeListener,
                      private juce::ListBoxModel,
                      private juce::Timer
{
public:
    LiveComponent();
    ~LiveComponent() override;

    void resized() override;
    void paint (juce::Graphics&) override;
    bool keyPressed (const juce::KeyPress&) override;

    void openSet (const juce::File&);
    void setTheme (int mode);   // 0 follow system, 1 dark, 2 light
    void trigger (Action);

    // ---- used by the settings pages ----
    juce::AudioDeviceManager& getDeviceManager() { return deviceManager; }
    AppMidiSink& getMidiSink() { return midiSink; }
    juce::PropertiesFile& getSettings() { return *props.getUserSettings(); }
    MidiBinding getBinding (Action a) const { return bindings[(size_t) a]; }
    void setBinding (Action, MidiBinding);
    void startLearning (Action a) { learning = (int) a; }
    int getLearning() const { return learning; }
    void midiSettingsChanged();     // main out / routing map edited
    void defaultsChanged();         // default click/cue outs edited
    juce::File getLibraryDir() const;
    void setLibraryDir (const juce::File&);
    static juce::StringArray midiOutputNames();
    shedlive::LoadDefaults readDefaults();
    bool isLocked() const { return locked; }

    // drag and drop
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void fileDragMove (const juce::StringArray&, int x, int y) override;
    void fileDragExit (const juce::StringArray&) override;
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int x, int y) override;

private:
    // audio / midi
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;
    void handleMidiOnMessageThread (const juce::MidiMessage&);
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    // set list
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    juce::var getDragSourceDescription (const juce::SparseSet<int>& rows) override;

    void refreshList();
    void refreshEditControls();
    void addProblems (const juce::StringArray&);
    bool canEdit (bool complain = true);
    int insertionIndexAt (juce::Point<int> posInThis);
    void openRouteDevices();

    // actions
    void chooseOpenSet();
    void chooseNewSet();
    void chooseImportSong();
    void chooseAddSong();
    void chooseAddInterlude();
    void saveSet (bool quiet = false);
    void removeItem();
    void showSettings();
    void toggleFullScreen();
    void setLocked (bool);
    void showManual();
    void addSongFolderToSet (const juce::File& folder, int index);
    void addInterludeToSet (const juce::File& audio, int index);
    void importSong (const juce::File& folderOrFile, const juce::Array<juce::File>& extraFiles, int insertAt);
    void editSong (int row);
    void renameItem (int row);
    void editCurrentField (int field);  // 0 name, 1 bpm, 2 time sig
    bool modifySongAt (int row, const std::function<bool (shedlive::SongDef&)>& change);
    void askText (const juce::String& title, const juce::String& message, const juce::String& value,
                  std::function<void (juce::String)> onOk);

    juce::ApplicationProperties props;
    juce::AudioFormatManager formats;
    shedlive::LiveEngine engine;
    juce::AudioDeviceManager deviceManager;
    AppMidiSink midiSink;
    std::unique_ptr<shedlive::ShowController> show;

    std::array<MidiBinding, (size_t) Action::Count> bindings;
    int learning = -1;

    juce::TextButton openSetBtn { "Open Set" }, newSetBtn { "New Set" }, importBtn { "Import Song" },
                     saveSetBtn { "Save Set" }, settingsBtn { "Settings" }, lockBtn { "Lock" }, helpBtn { "Help" };
    bool locked = false;
    juce::Label deviceLabel;

    juce::ListBox setList { "Set", this };
    juce::TextButton editBtn { "Edit Song" }, removeBtn { "Remove" },
                     addSongBtn { "+ Song" }, addInterludeBtn { "+ Interlude" };
    juce::ComboBox endBox;
    juce::Label endLabel { {}, "Ends:" };
    juce::Label dropHint;

    std::unique_ptr<ShowDisplay> display;
    juce::TextButton prevBtn { "<< Prev" }, stopBtn { "Stop" }, playBtn { "Play" },
                     continueBtn { "Continue" }, nextBtn { "Next >>" };

    std::unique_ptr<juce::FileChooser> chooser;
    juce::StringArray problems;
    int lastCursor = -1;
    int dropIndicator = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LiveComponent)
};
