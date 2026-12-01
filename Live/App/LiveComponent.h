#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "ShowController.h"

// Sends the engine's MIDI to the chosen output, delayed by the audio output latency
// so program changes land with the audio you actually hear.
class AppMidiSink : public shedlive::MidiSink
{
public:
    void setOutput (std::unique_ptr<juce::MidiOutput> o);
    juce::String getOutputName() const;
    void setLatencyMs (double ms) { latencyMs = ms; }
    void sendBlock (const juce::MidiBuffer&, int numSamples, double sampleRate) override;

private:
    juce::SpinLock lock;
    std::unique_ptr<juce::MidiOutput> out;
    std::atomic<double> latencyMs { 0.0 };
};

//==============================================================================
enum class Action { Play, Stop, PlayStop, Next, Previous, Continue, Count };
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
    void trigger (Action);

    // used by the settings panel
    juce::AudioDeviceManager& getDeviceManager() { return deviceManager; }
    AppMidiSink& getMidiSink() { return midiSink; }
    MidiBinding getBinding (Action a) const { return bindings[(size_t) a]; }
    void setBinding (Action, MidiBinding);
    void startLearning (Action a) { learning = (int) a; }
    int getLearning() const { return learning; }
    void saveMidiOutChoice (const juce::String& identifier);
    std::function<void()> onBindingsChanged;

private:
    // audio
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

    void refreshList();
    void refreshEditControls();
    void addProblems (const juce::StringArray&);
    bool canEdit();

    // actions
    void chooseOpenSet();
    void chooseNewSet();
    void chooseOpenSong();
    void chooseSongFromWavs();
    void chooseAddSong();
    void chooseAddInterlude();
    void saveSet();
    void moveItem (int delta);
    void removeItem();
    void showSettings();
    void toggleFullScreen();
    void addSongFolderToSet (const juce::File& folder);

    juce::ApplicationProperties props;
    juce::AudioFormatManager formats;
    shedlive::LiveEngine engine;
    juce::AudioDeviceManager deviceManager;
    AppMidiSink midiSink;
    std::unique_ptr<shedlive::ShowController> show;

    std::array<MidiBinding, (size_t) Action::Count> bindings;
    int learning = -1;

    juce::TextButton openSetBtn { "Open Set" }, newSetBtn { "New Set" }, openSongBtn { "Open Song" },
                     fromWavsBtn { "Song from WAVs" }, saveSetBtn { "Save Set" }, settingsBtn { "Settings" };
    juce::Label deviceLabel;

    juce::ListBox setList { "Set", this };
    juce::TextButton upBtn { "Up" }, downBtn { "Down" }, removeBtn { "Remove" },
                     addSongBtn { "+ Song" }, addInterludeBtn { "+ Interlude" };
    juce::ComboBox endBox;
    juce::Label endLabel { {}, "Ends:" };

    std::unique_ptr<ShowDisplay> display;
    juce::TextButton prevBtn { "<< Prev" }, stopBtn { "Stop" }, playBtn { "Play" },
                     continueBtn { "Continue" }, nextBtn { "Next >>" };

    std::unique_ptr<juce::FileChooser> chooser;
    juce::StringArray problems;
    int lastCursor = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LiveComponent)
};
