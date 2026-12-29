#include "Theme.h"
#include "MainComponent.h"
#include "RegionsEditor.h"
#include "LiveExport.h"
#include "Reaper.h"
#include "ExportDialog.h"
#include "PluginScanner.h"

using namespace juce;

enum MenuIds
{
    idNew = 1, idOpen, idSave, idSaveAs, idImport, idExport, idQuit,
    idAddAudio = 20, idAddMidi, idDeleteTrack,
    idSplit = 30, idDeleteClip, idSnap, idZoomIn, idZoomOut,
    idAudioSettings = 40, idPluginManager, idLamePath,
    idShortcuts = 50,
    idRegions = 60, idNewSong, idLiveExport, idLiveImport, idReaperImport, idReaperExport,
    idThemeSystem = 70, idThemeDark, idThemeLight, idAbout = 80,
    idUndo = 90, idRedo, idImportMidi, idOverdub, idMixer, idInsertClip, idAddBus
};

//==============================================================================
class PluginWindow : public DocumentWindow
{
public:
    PluginWindow (AudioPluginInstance& p, const String& trackName, std::function<void (PluginWindow*)> onClose)
        : DocumentWindow (trackName + " - " + p.getName(), shedtheme::panel(), DocumentWindow::closeButton),
          plugin (p), closeCallback (std::move (onClose))
    {
        setUsingNativeTitleBar (true);
        AudioProcessorEditor* ed = p.hasEditor() ? p.createEditorIfNeeded() : nullptr;
        if (ed == nullptr)
            ed = new GenericAudioProcessorEditor (p);
        setContentOwned (ed, true);
        setResizable (ed->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    ~PluginWindow() override { clearContentComponent(); }
    void closeButtonPressed() override { if (closeCallback) closeCallback (this); }

    AudioPluginInstance& plugin;
    std::function<void (PluginWindow*)> closeCallback;
};

//==============================================================================
class ExportJob : public ThreadWithProgressWindow
{
public:
    struct Job
    {
        std::vector<Engine::RenderTarget> targets;
        Engine::StemSource what;
        String label;
    };

    ExportJob (Engine& e, std::vector<Job> j, int quality, File lameExe, File folder)
        : ThreadWithProgressWindow ("Exporting", true, true),
          engine (e), jobs (std::move (j)), mp3Quality (quality), lame (std::move (lameExe)), outFolder (std::move (folder)) {}

    void run() override
    {
        for (size_t k = 0; k < jobs.size(); ++k)
        {
            if (threadShouldExit()) { cancelled = true; return; }
            setStatusMessage ("Rendering " + jobs[k].label + " (" + String ((int) k + 1) + "/" + String ((int) jobs.size()) + ")");
            String err;
            const bool ok = engine.render (jobs[k].targets, jobs[k].what, mp3Quality, lame,
                                           [this, k] (double p)
                                           {
                                               setProgress ((k + p) / (double) jobs.size());
                                               return ! threadShouldExit();
                                           }, err);
            if (! ok)
            {
                error = err;
                return;
            }
            written += (int) jobs[k].targets.size();
        }
    }

    void threadComplete (bool userPressedCancel) override
    {
        if (userPressedCancel || cancelled)
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Export", "Export cancelled.");
        else if (error.isNotEmpty())
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Export failed", error);
        else
        {
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Export done",
                                              String (written) + " file(s) written to\n" + outFolder.getFullPathName());
            outFolder.revealToUser();
        }
        delete this;
    }

    Engine& engine;
    std::vector<Job> jobs;
    int mp3Quality;
    File lame, outFolder;
    String error;
    bool cancelled = false;
    int written = 0;
};

//==============================================================================
static void noFocus (Component& c)
{
    c.setWantsKeyboardFocus (false);
    c.setMouseClickGrabsKeyboardFocus (false);
}

MainComponent::MainComponent (ApplicationProperties& props) : appProps (props), arrange (engine)
{
    engine.initialise (appProps.getUserSettings());
    engine.midiOverdub = appProps.getUserSettings()->getBoolValue ("midiOverdub", true);
    // plugins are loaded in a separate worker process while scanning, so one that crashes can't take Shed down
    engine.getKnownPlugins().setCustomScanner (pluginscan::createOutOfProcessScanner());
    engine.getDeviceManager().addChangeListener (this);
    engine.getKnownPlugins().addChangeListener (this);
    engine.addChangeListener (this);

    menuBar.setModel (this);
   #if ! JUCE_MAC
    addAndMakeVisible (menuBar);
   #endif

    auto setupButton = [this] (TextButton& b, const String& tip, std::function<void()> fn)
    {
        b.setTooltip (tip);
        b.onClick = std::move (fn);
        noFocus (b);
        addAndMakeVisible (b);
    };
    setupButton (rewindB, "Go to start (Home)", [this] { engine.setPosition (0); });
    setupButton (playB, "Play / pause (Space)", [this] { if (engine.isPlaying()) engine.stop(); else engine.play(); });
    setupButton (stopB, "Stop and return to start", [this] { const bool was = engine.isPlaying(); engine.stop(); if (! was) engine.setPosition (0); });
    setupButton (recB, "Record armed tracks (R)", [this] { engine.toggleRecord(); });
    setupButton (clickB, "Metronome (C)", [this] { engine.metronomeOn = clickB.getToggleState(); });
    setupButton (snapB, "Snap to grid (hold Shift while dragging to bypass)", [this] { arrange.snapEnabled = snapB.getToggleState(); });
    setupButton (mixerB, "Mixer: buses, sends, master FX, multi-out instruments (X)", [this] { showMixer(); });
    clickB.setClickingTogglesState (true);
    snapB.setClickingTogglesState (true);
    snapB.setToggleState (true, dontSendNotification);
    gridBox.addItemList ({ "Grid: auto", "Bar", "1/4", "1/8", "1/16", "1/32", "1/4 T", "1/8 T", "1/16 T" }, 1);
    gridBox.setTooltip ("Grid division for snapping and grid lines");
    gridBox.onChange = [this]
    {
        static const double divs[] = { 0.0, 4.0, 1.0, 0.5, 0.25, 0.125, 2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0 };
        const int i = jlimit (0, 8, gridBox.getSelectedId() - 1);
        arrange.gridDiv = divs[i];
        arrange.gridIndex = i;
        appProps.getUserSettings()->setValue ("grid", i);
        arrange.repaint();
    };
    gridBox.setSelectedId (appProps.getUserSettings()->getIntValue ("grid", 0) + 1, sendNotificationSync);
    gridBox.setWantsKeyboardFocus (false);
    addAndMakeVisible (gridBox);
    recB.setColour (TextButton::buttonOnColourId, Colours::red);
    playB.setColour (TextButton::buttonOnColourId, Colour (0xff2e8b57));
    clickB.setColour (TextButton::buttonOnColourId, shedtheme::accent());
    snapB.setColour (TextButton::buttonOnColourId, shedtheme::accent());

    timeLabel.setFont (FontOptions (Font::getDefaultMonospacedFontName(), 18.0f, Font::bold));
    timeLabel.setColour (Label::textColourId, Colour (0xff8fe388));
    timeLabel.setColour (Label::backgroundColourId, Colour (0xff111114));
    timeLabel.setJustificationType (Justification::centred);
    addAndMakeVisible (timeLabel);

    bpmLabel.setText ("BPM", dontSendNotification);
    bpmLabel.setJustificationType (Justification::centredRight);
    addAndMakeVisible (bpmLabel);
    bpmSlider.setSliderStyle (Slider::LinearBar);
    bpmSlider.setRange (20.0, 400.0, 0.1);
    bpmSlider.setValue (engine.getBpm(), dontSendNotification);
    bpmSlider.setTooltip ("Tempo - drag or double-click to type");
    bpmSlider.onValueChange = [this] { engine.setBpm (bpmSlider.getValue()); arrange.repaint(); };
    bpmSlider.setMouseClickGrabsKeyboardFocus (false);
    addAndMakeVisible (bpmSlider);

    masterLabel.setText ("Master", dontSendNotification);
    masterLabel.setJustificationType (Justification::centredRight);
    addAndMakeVisible (masterLabel);
    masterSlider.setSliderStyle (Slider::LinearHorizontal);
    masterSlider.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
    masterSlider.setRange (-60.0, 12.0, 0.1);
    masterSlider.setSkewFactorFromMidPoint (-12.0);
    masterSlider.setDoubleClickReturnValue (true, 0.0);
    masterSlider.setPopupDisplayEnabled (true, true, nullptr);
    masterSlider.setTextValueSuffix (" dB");
    masterSlider.onValueChange = [this] { engine.masterGainDb = (float) masterSlider.getValue(); };
    noFocus (masterSlider);
    addAndMakeVisible (masterSlider);

    cpuLabel.setFont (FontOptions (11.0f));
    cpuLabel.setColour (Label::textColourId, shedtheme::dim());
    addAndMakeVisible (cpuLabel);

    arrange.onOpenPianoRoll = [this] (MidiClip* c) { openPianoRoll (c); };
    arrange.onMidiClipAboutToBeDeleted = [this] (MidiClip* c) { closePianoRollFor (c); };
    arrange.onDeleteTrack = [this] (int i) { deleteTrack (i); };
    arrange.onGridChosen = [this] (int i) { gridBox.setSelectedId (i + 1, sendNotificationSync); };
    arrange.onSnapToggled = [this] { snapB.setToggleState (! snapB.getToggleState(), sendNotificationSync); };
    arrange.onReaperDropped = [this] (const File& f) { confirmDiscard ([this, f] { openReaperAsProject (f); }); };
    arrange.onOpenPlugin = [this] (Track& t, int s) { openPluginWindow (t, s); };
    arrange.onRemovePlugin = [this] (Track& t, int s) { removePlugin (t, s); };
    arrange.onToggleMultiOut = [this] (Track& t) { toggleMultiOut (t); };
    addAndMakeVisible (arrange);

    setWantsKeyboardFocus (true);

    // a friendly starting point
    engine.addTrack (TrackType::Audio);
    engine.addTrack (TrackType::Midi);
    arrange.selectTrack (0);

    setSize (1280, 780);
    updateTitle();
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
    menuBar.setModel (nullptr);
    mixer.reset();
    closeAllWindows();
    engine.getDeviceManager().removeChangeListener (this);
    engine.getKnownPlugins().removeChangeListener (this);
    engine.removeChangeListener (this);
    engine.shutdown();
}

//==============================================================================
void MainComponent::resized()
{
    auto r = getLocalBounds();
   #if ! JUCE_MAC
    menuBar.setBounds (r.removeFromTop (24));
   #endif
    auto bar = r.removeFromTop (46).reduced (8, 7);
    rewindB.setBounds (bar.removeFromLeft (38));
    bar.removeFromLeft (4);
    playB.setBounds (bar.removeFromLeft (60));
    bar.removeFromLeft (4);
    stopB.setBounds (bar.removeFromLeft (56));
    bar.removeFromLeft (4);
    recB.setBounds (bar.removeFromLeft (56));
    bar.removeFromLeft (12);
    timeLabel.setBounds (bar.removeFromLeft (250));
    bar.removeFromLeft (12);
    bpmLabel.setBounds (bar.removeFromLeft (40));
    bpmSlider.setBounds (bar.removeFromLeft (80));
    bar.removeFromLeft (8);
    clickB.setBounds (bar.removeFromLeft (56));
    bar.removeFromLeft (4);
    snapB.setBounds (bar.removeFromLeft (56));
    bar.removeFromLeft (4);
    gridBox.setBounds (bar.removeFromLeft (104).reduced (0, 2));
    bar.removeFromLeft (8);
    mixerB.setBounds (bar.removeFromLeft (60));

    bar.removeFromRight (30); // master meter, painted
    masterSlider.setBounds (bar.removeFromRight (150));
    masterLabel.setBounds (bar.removeFromRight (56));
    cpuLabel.setBounds (bar.removeFromRight (90));

    arrange.setBounds (r);
}

void MainComponent::paint (Graphics& g)
{
    g.fillAll (shedtheme::window());
    auto meter = Rectangle<int> (getWidth() - 34, (getHeight() - arrange.getHeight()) - 40, 22, 32);
    auto drawBar = [&] (Rectangle<int> b, float v)
    {
        const float db = Decibels::gainToDecibels (v, -60.0f);
        g.setColour (Colour (0xff0e0e10));
        g.fillRect (b);
        const int fill = (int) jmap (db, -60.0f, 6.0f, 0.0f, (float) b.getHeight());
        g.setColour (v > 1.0f ? Colours::red : (db > -6.0f ? Colours::yellow : Colour (0xff4cd964)));
        g.fillRect (b.withTop (b.getBottom() - fill));
    };
    drawBar (meter.removeFromLeft (10), masterMeterL);
    meter.removeFromLeft (2);
    drawBar (meter.removeFromLeft (10), masterMeterR);
}

void MainComponent::timerCallback()
{
    arrange.tick();

    const double sr = engine.getSampleRate();
    const double secs = engine.getPlayPosition() / sr;
    const double beats = engine.secondsToBeats (secs);
    const int bar = (int) (beats / 4.0) + 1;
    const int beat = (int) std::fmod (beats, 4.0) + 1;
    const int tick = (int) (std::fmod (beats, 1.0) * 100.0);
    const int mins = (int) (secs / 60.0);
    timeLabel.setText (String (bar) + "." + String (beat) + "." + String (tick).paddedLeft ('0', 2) + "   "
                           + String (mins) + ":" + String (std::fmod (secs, 60.0), 3).paddedLeft ('0', 6),
                       dontSendNotification);

    playB.setToggleState (engine.isPlaying(), dontSendNotification);
    recB.setToggleState (engine.isRecording(), dontSendNotification);
    playB.setButtonText (engine.isPlaying() ? "Pause" : "Play");

    if (std::abs (bpmSlider.getValue() - engine.getBpm()) > 0.01)
        bpmSlider.setValue (engine.getBpm(), dontSendNotification);
    if (! masterSlider.isMouseButtonDown() && std::abs (masterSlider.getValue() - engine.masterGainDb.load()) > 0.05)
        masterSlider.setValue (engine.masterGainDb.load(), dontSendNotification);

    static int cpuTick = 0;
    if (++cpuTick % 15 == 0)
    {
        auto* dev = engine.getDeviceManager().getCurrentAudioDevice();
        cpuLabel.setText (dev == nullptr ? "No audio device"
                                         : "DSP " + String (engine.getDeviceManager().getCpuUsage() * 100.0, 1) + "%",
                          dontSendNotification);
    }

    masterMeterL = jmax (engine.masterPeakL.exchange (0.0f), masterMeterL * 0.85f);
    masterMeterR = jmax (engine.masterPeakR.exchange (0.0f), masterMeterR * 0.85f);
    repaint (getWidth() - 40, 0, 40, getHeight() - arrange.getHeight());

    if (getPeer() != nullptr && getPeer()->isFocused() && Component::getCurrentlyFocusedComponent() == nullptr)
        grabKeyboardFocus();
}

void MainComponent::changeListenerCallback (ChangeBroadcaster* source)
{
    if (source == &engine.getDeviceManager())
    {
        if (auto xml = engine.getDeviceManager().createStateXml())
            appProps.getUserSettings()->setValue ("audioDevice", xml.get());
        appProps.saveIfNeeded();
    }
    else if (source == &engine.getKnownPlugins())
    {
        if (auto xml = engine.getKnownPlugins().createXml())
            appProps.getUserSettings()->setValue ("pluginList", xml.get());
        appProps.saveIfNeeded();
    }
    else if (source == &engine)
    {
        // close piano rolls whose clips have vanished (split, track deleted, etc.)
        for (int i = pianoRolls.size(); --i >= 0;)
            if (engine.findTrackForMidiClip (pianoRolls[i]->getClip()) == nullptr)
                pianoRolls.remove (i);
    }
}

bool MainComponent::keyPressed (const KeyPress& k)
{
    const auto mods = k.getModifiers();
    // Linux reports letter keys as lowercase key codes ('t'), Windows/Mac as uppercase ('T'), and with Ctrl
    // held the text character is a control code, so normalise letters to uppercase before matching.
    int code = k.getKeyCode();
    if (code >= 'a' && code <= 'z') code = code - 'a' + 'A';
    auto ch = CharacterFunctions::toLowerCase (k.getTextCharacter());
    if (ch < 32 && code >= 'A' && code <= 'Z') ch = (juce_wchar) (code - 'A' + 'a');

    // Reaper's default key bindings (Ctrl = Cmd on a Mac)
    if (mods.isCommandDown())
    {
        const bool shift = mods.isShiftDown(), alt = mods.isAltDown();
        if (code == 'R' && alt) { showExportDialog(); return true; }        // Ctrl+Alt+R: render
        if (code == 'R') { engine.toggleRecord(); return true; }            // Ctrl+R: record
        if (code == 'S') { saveProject (shift || alt); return true; }       // Ctrl+S / Ctrl+Alt+S (save as)
        if (code == 'O') { openProject(); return true; }
        if (code == 'N') { newProject(); return true; }
        if (code == 'T' && shift) { engine.addTrack (TrackType::Midi); return true; }
        if (code == 'T') { engine.addTrack (TrackType::Audio); return true; }  // Ctrl+T: new track
        if (code == 'M') { showMixer(); return true; }                      // Ctrl+M: mixer
        if (code == 'P') { showAudioSettings(); return true; }              // Ctrl+P: preferences
        if (code == 'E') { showExportDialog(); return true; }
        if (code == 'I') { importAudio(); return true; }
        if (code == 'Z') { doUndo (shift); return true; }
        if (code == 'Y') { doUndo (true); return true; }
        return false;
    }

    if (code == KeyPress::spaceKey) { togglePlayStop(); return true; }     // Space: play/stop (back to where play started)
    if (code == KeyPress::returnKey && ! engine.isPlaying()) { engine.play(); return true; }
    if (code == KeyPress::homeKey || ch == 'w') { engine.setPosition (0); arrange.repaint(); return true; }   // Home / W: start
    if (code == KeyPress::endKey)
    {
        engine.setPosition ((int64) (engine.getProjectEndSeconds() * engine.getSampleRate()));
        arrange.repaint();
        return true;
    }
    if (code == KeyPress::deleteKey || code == KeyPress::backspaceKey) { arrange.deleteSelectedClip(); return true; }
    if (mods.isShiftDown() && code == 'R') { arrange.regionFromSelection(); return true; }
    if (code == KeyPress::escapeKey) { arrange.clearTimeSelection(); arrange.clearClipSelection(); arrange.repaint(); return true; }
    if (ch == 'm') { arrange.addMarker(); return true; }
    if (ch == 'r') { engine.toggleRecord(); return true; }
    if (ch == 's') { arrange.splitAtPlayhead(); return true; }
    if (ch == 'c') { clickB.setToggleState (! clickB.getToggleState(), sendNotificationSync); return true; }
    if (ch == 'x') { showMixer(); return true; }
    if (ch == 'n' || code == KeyPress::insertKey) { insertMidiClip(); return true; }
    if (ch == '=' || ch == '+') { arrange.zoomBy (1.3); return true; }
    if (ch == '-' || ch == '_') { arrange.zoomBy (1.0 / 1.3); return true; }
    return false;
}

//==============================================================================
StringArray MainComponent::getMenuBarNames()
{
    return { "File", "Edit", "Track", "Songs", "Options", "Help" };
}

PopupMenu MainComponent::getMenuForIndex (int index, const String&)
{
    PopupMenu m;
    if (index == 0)
    {
        m.addItem (idNew, "New project\tCtrl+N");
        m.addItem (idOpen, "Open project...\tCtrl+O");
        m.addItem (idSave, "Save\tCtrl+S");
        m.addItem (idSaveAs, "Save as...\tCtrl+Shift+S");
        m.addSeparator();
        m.addItem (idImport, "Import audio file...\tCtrl+I");
        m.addItem (idImportMidi, "Import MIDI file...");
        m.addItem (idExport, "Export mix / stems...\tCtrl+E");
        m.addSeparator();
        m.addItem (idQuit, "Quit");
    }
    else if (index == 1)
    {
        m.addItem (idUndo, "Undo " + engine.getUndoName() + "\tCtrl+Z", engine.canUndo());
        m.addItem (idRedo, "Redo " + engine.getRedoName() + "\tCtrl+Shift+Z", engine.canRedo());
        m.addSeparator();
        m.addItem (idInsertClip, "Insert MIDI clip (time selection, or 4 bars)\tN");
        m.addItem (idSplit, "Split at playhead\tS");
        m.addItem (idDeleteClip, "Delete selected clip\tDel");
        m.addItem (idSnap, "Snap to grid", true, arrange.snapEnabled);
        m.addSeparator();
        m.addItem (idZoomIn, "Zoom in\t+");
        m.addItem (idZoomOut, "Zoom out\t-");
    }
    else if (index == 2)
    {
        m.addItem (idAddAudio, "Add audio track\tCtrl+T");
        m.addItem (idAddMidi, "Add MIDI track\tCtrl+Shift+T");
        m.addItem (idAddBus, "Add bus");
        m.addSeparator();
        m.addItem (idMixer, "Mixer\tCtrl+M / X");
        m.addSeparator();
        m.addItem (idDeleteTrack, "Delete selected track", arrange.getSelectedTrack() >= 0);
    }
    else if (index == 3)
    {
        m.addItem (idNewSong, "New song at playhead");
        m.addItem (idRegions, "Songs & markers...");
        m.addSeparator();
        m.addItem (idLiveExport, "Export to Shed Live...");
        m.addItem (idLiveImport, "Import Shed Live set / song...");
        m.addSeparator();
        m.addItem (idReaperImport, "Import Reaper session (.RPP)...");
        m.addItem (idReaperExport, "Export Reaper session (.RPP)...");
    }
    else if (index == 4)
    {
        const int th = appProps.getUserSettings()->getIntValue ("theme", 1);
        PopupMenu look;
        look.addItem (idThemeSystem, "Follow system", true, th == 0);
        look.addItem (idThemeDark, "Dark", true, th == 1);
        look.addItem (idThemeLight, "Light", true, th == 2);
        m.addSubMenu ("Appearance", look);
        m.addSeparator();
        m.addItem (idOverdub, "MIDI recording: overdub into existing clips", true, engine.midiOverdub.load());
        m.addSeparator();
        m.addItem (idAudioSettings, "Audio / MIDI settings...");
        m.addItem (idPluginManager, "Plugin manager (scan VST3/LV2/AU)...");
        m.addItem (idLamePath, "Set LAME encoder path (for MP3)...");
    }
    else if (index == 5)
    {
        m.addItem (idShortcuts, "Keyboard shortcuts");
        m.addItem (idAbout, "About Shed");
    }
    return m;
}

void MainComponent::menuItemSelected (int id, int)
{
    switch (id)
    {
        case idNew:           newProject(); break;
        case idOpen:          openProject(); break;
        case idSave:          saveProject (false); break;
        case idSaveAs:        saveProject (true); break;
        case idImport:        importAudio(); break;
        case idImportMidi:    importMidiFile(); break;
        case idMixer:         showMixer(); break;
        case idInsertClip:    insertMidiClip(); break;
        case idAddBus:        engine.addBus(); showMixer(); break;
        case idUndo:          doUndo (false); break;
        case idRedo:          doUndo (true); break;
        case idOverdub:
            engine.midiOverdub = ! engine.midiOverdub.load();
            appProps.getUserSettings()->setValue ("midiOverdub", engine.midiOverdub.load());
            appProps.saveIfNeeded();
            break;
        case idExport:        showExportDialog(); break;
        case idQuit:          requestQuit(); break;
        case idSplit:         arrange.splitAtPlayhead(); break;
        case idDeleteClip:    arrange.deleteSelectedClip(); break;
        case idSnap:          snapB.setToggleState (! snapB.getToggleState(), sendNotificationSync); break;
        case idZoomIn:        arrange.zoomBy (1.3); break;
        case idZoomOut:       arrange.zoomBy (1.0 / 1.3); break;
        case idAddAudio:      engine.addTrack (TrackType::Audio); break;
        case idAddMidi:       engine.addTrack (TrackType::Midi); break;
        case idDeleteTrack:   deleteTrack (arrange.getSelectedTrack()); break;
        case idAudioSettings: showAudioSettings(); break;
        case idPluginManager: showPluginManager(); break;
        case idLamePath:      chooseLamePath(); break;
        case idShortcuts:     showShortcuts(); break;
        case idAbout:
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "About Shed",
                "Shed " JUCE_APPLICATION_VERSION_STRING "\nA small DAW that pairs with Shed Live.\nGPLv3 - github.com/NixerX/shed");
            break;
        case idRegions:       RegionsEditor::openWindow (engine); break;
        case idNewSong:       newSongHere(); break;
        case idLiveExport:    showLiveExportDialog(); break;
        case idLiveImport:    importLiveSet(); break;
        case idReaperImport:  importReaper(); break;
        case idReaperExport:  exportReaper(); break;
        case idThemeSystem:   setTheme (0); break;
        case idThemeDark:     setTheme (1); break;
        case idThemeLight:    setTheme (2); break;
        default: break;
    }
}

//==============================================================================
void MainComponent::updateTitle()
{
    if (onTitleChange)
        onTitleChange ("Shed " JUCE_APPLICATION_VERSION_STRING " - " + (projectFile == File() ? String ("untitled") : projectFile.getFileNameWithoutExtension()));
}

void MainComponent::confirmDiscard (std::function<void()> then)
{
    if (engine.getTracks().isEmpty())
    {
        then();
        return;
    }

    AlertWindow::showAsync (MessageBoxOptions()
                                .withIconType (MessageBoxIconType::QuestionIcon)
                                .withTitle ("Shed")
                                .withMessage ("Save the current project first?")
                                .withButton ("Save")
                                .withButton ("Don't save")
                                .withButton ("Cancel")
                                .withAssociatedComponent (this),
                            [this, then] (int r)
                            {
                                if (r == 1) saveProject (false, then);
                                else if (r == 2) then();
                            });
}

void MainComponent::requestQuit()
{
    confirmDiscard ([] { JUCEApplication::getInstance()->quit(); });
}

void MainComponent::newProject()
{
    confirmDiscard ([this]
    {
        closeAllWindows();
        engine.clearProject();
        projectFile = File();
        bpmSlider.setValue (engine.getBpm(), dontSendNotification);
        masterSlider.setValue (0.0, dontSendNotification);
        updateTitle();
    });
}

void MainComponent::openProject()
{
    confirmDiscard ([this]
    {
        // no filter: some platform choosers hide .RPP/.rpp depending on case or registered types
        chooser = std::make_unique<FileChooser> ("Open a Shed project or a Reaper session (.rpp)", projectFile.getParentDirectory());
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                              [this] (const FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (! f.existsAsFile()) return;
                                  if (f.hasFileExtension ("rpp")) openReaperAsProject (f);
                                  else loadFrom (f);
                              });
    });
}

void MainComponent::loadFrom (const File& f)
{
    auto xml = XmlDocument::parse (f);
    if (xml == nullptr)
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Open", "Couldn't parse " + f.getFileName());
        return;
    }

    closeAllWindows();
    StringArray problems;
    MouseCursor::showWaitCursor();
    engine.loadProject (*xml, problems);
    MouseCursor::hideWaitCursor();
    projectFile = f;
    bpmSlider.setValue (engine.getBpm(), dontSendNotification);
    masterSlider.setValue (engine.masterGainDb.load(), dontSendNotification);
    clickB.setToggleState (engine.metronomeOn.load(), dontSendNotification);
    updateTitle();

    if (! problems.isEmpty())
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Some things didn't load",
                                          problems.joinIntoString ("\n"));
}

void MainComponent::saveProject (bool saveAs, std::function<void()> then)
{
    auto write = [this, then] (const File& f)
    {
        auto xml = engine.saveProject();
        if (! xml->writeTo (f))
        {
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Save", "Couldn't write " + f.getFullPathName());
            return;
        }
        projectFile = f;
        updateTitle();
        if (then) then();
    };

    if (projectFile != File() && ! saveAs)
    {
        write (projectFile);
        return;
    }

    auto start = projectFile != File() ? projectFile
                                       : File::getSpecialLocation (File::userMusicDirectory).getChildFile ("Shed").getChildFile ("Untitled.shed");
    start.getParentDirectory().createDirectory();
    chooser = std::make_unique<FileChooser> ("Save project", start, "*.shed");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting,
                          [write] (const FileChooser& fc)
                          {
                              auto f = fc.getResult();
                              if (f == File()) return;
                              write (f.withFileExtension (".shed"));
                          });
}

void MainComponent::importAudio()
{
    chooser = std::make_unique<FileChooser> ("Import audio", File(), engine.getAudioFormats().getWildcardForAllFormats());
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                          [this] (const FileChooser& fc)
                          {
                              if (fc.getResults().isEmpty()) return;
                              const double beat = engine.secondsToBeats (engine.getPlayPosition() / engine.getSampleRate());
                              arrange.importAudio (fc.getResults(), arrange.getSelectedTrack(), beat);
                          });
}

//==============================================================================
File MainComponent::findLame() const
{
    File saved (appProps.getUserSettings()->getValue ("lamePath"));
    if (saved.existsAsFile()) return saved;

    StringArray candidates { "/usr/bin/lame", "/usr/local/bin/lame", "/opt/homebrew/bin/lame",
                             "C:\\Program Files\\LAME\\lame.exe", "C:\\Program Files (x86)\\LAME\\lame.exe" };
    candidates.add (File::getSpecialLocation (File::currentExecutableFile).getSiblingFile ("lame.exe").getFullPathName());
    candidates.add (File::getSpecialLocation (File::currentExecutableFile).getSiblingFile ("lame").getFullPathName());

    for (auto dir : StringArray::fromTokens (SystemStats::getEnvironmentVariable ("PATH", {}), File::getSeparatorChar() == '\\' ? ";" : ":", {}))
    {
        candidates.add (File (dir).getChildFile ("lame").getFullPathName());
        candidates.add (File (dir).getChildFile ("lame.exe").getFullPathName());
    }

    for (auto& c : candidates)
        if (File::isAbsolutePath (c) && File (c).existsAsFile())
            return File (c);
    return {};
}

void MainComponent::chooseLamePath()
{
    chooser = std::make_unique<FileChooser> ("Locate the lame executable", findLame());
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                          [this] (const FileChooser& fc)
                          {
                              auto f = fc.getResult();
                              if (! f.existsAsFile()) return;
                              appProps.getUserSettings()->setValue ("lamePath", f.getFullPathName());
                              appProps.saveIfNeeded();
                          });
}

void MainComponent::showExportDialog()
{
    if (engine.getProjectEndSeconds() <= 0.0)
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Export", "Nothing to export yet - the project is empty.");
        return;
    }
    if (engine.isPlaying()) engine.stop();

    const auto defaultName = projectFile != File() ? projectFile.getFileNameWithoutExtension() : String ("Mix");
    ExportDialog::show (engine, defaultName, [safe = SafePointer<MainComponent> (this)] (const ExportSettings& st)
    {
        if (safe == nullptr) return;
        auto* self = safe.getComponent();
        bool anyStem = false;
        for (auto& sx : st.stems) anyStem = anyStem || sx.include;
        const bool stems = anyStem && (st.stemsWav || st.stemsMp3);
        if (! (st.mixWav || st.mixMp3 || stems)) return;

        const File lame = self->findLame();
        if ((st.mixMp3 || (stems && st.stemsMp3)) && ! lame.existsAsFile())
        {
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "MP3 export",
                "MP3 export uses the free 'lame' encoder, which I couldn't find.\n\n"
                "Linux: sudo apt install lame\nmacOS: brew install lame\n"
                "Windows: put lame.exe next to Shed.exe\n\nOr point to it with Options > Set LAME encoder path.");
            return;
        }

        auto start = self->projectFile != File() ? self->projectFile.getParentDirectory()
                                                 : File::getSpecialLocation (File::userMusicDirectory).getChildFile ("Shed");
        start.createDirectory();
        self->chooser = std::make_unique<FileChooser> ("Export to folder", start);
        self->chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                                    [safe, st, stems, lame] (const FileChooser& fc)
        {
            auto folder = fc.getResult();
            if (safe == nullptr || ! folder.isDirectory()) return;
            const auto base = st.name.isEmpty() ? String ("Mix") : st.name;

            std::vector<ExportJob::Job> jobs;
            if (st.mixWav || st.mixMp3)
            {
                ExportJob::Job j;
                j.label = "master mix";
                if (st.mixWav) j.targets.push_back ({ folder.getChildFile (base + ".wav"), false, false });
                if (st.mixMp3) j.targets.push_back ({ folder.getChildFile (base + ".mp3"), true, false });
                jobs.push_back (j);
            }
            if (stems)
                for (auto& sx : st.stems)
                {
                    if (! sx.include) continue;
                    const auto file = base + " - " + File::createLegalFileName (sx.label);
                    ExportJob::Job j;
                    j.what = sx.source;
                    j.label = sx.label;
                    if (st.stemsWav) j.targets.push_back ({ folder.getChildFile (file + ".wav"), false, sx.mono });
                    if (st.stemsMp3) j.targets.push_back ({ folder.getChildFile (file + ".mp3"), true, sx.mono });
                    jobs.push_back (j);
                }
            if (jobs.empty()) return;
            (new ExportJob (safe->engine, std::move (jobs), st.mp3Quality, lame, folder))->launchThread();
        });
    });
}

void MainComponent::showAudioSettings()
{
    auto* sel = new AudioDeviceSelectorComponent (engine.getDeviceManager(), 0, 64, 0, 2, true, false, true, false);
    sel->setSize (560, 560);
    DialogWindow::LaunchOptions o;
    o.content.setOwned (sel);
    o.dialogTitle = "Audio / MIDI Settings";
    o.dialogBackgroundColour = shedtheme::panel();
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::showPluginManager()
{
    auto deadMansPedal = appProps.getUserSettings()->getFile().getSiblingFile ("RecentlyCrashedPluginsList");
    auto* list = new PluginListComponent (engine.getFormatManager(), engine.getKnownPlugins(), deadMansPedal,
                                          appProps.getUserSettings(), true); // background thread; the loading happens in the worker process
    list->setSize (720, 520);
    DialogWindow::LaunchOptions o;
    o.content.setOwned (list);
    o.dialogTitle = "Plugin Manager - use 'Options...' > 'Scan for new or updated ... plug-ins'";
    o.dialogBackgroundColour = shedtheme::panel();
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::doUndo (bool redo)
{
    arrange.clearClipSelection();
    if (! (redo ? engine.redo() : engine.undo())) return;
    // close piano rolls whose clips the undo removed, before anything paints them
    for (int i = pianoRolls.size(); --i >= 0;)
        if (engine.findTrackForMidiClip (pianoRolls[i]->getClip()) == nullptr)
            pianoRolls.remove (i);
    arrange.repaint();
}

void MainComponent::importMidiFile()
{
    chooser = std::make_unique<FileChooser> ("Import MIDI file", File(), "*.mid;*.midi");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                          [this] (const FileChooser& fc)
                          {
                              if (fc.getResults().isEmpty()) return;
                              const double beat = engine.secondsToBeats (engine.getPlayPosition() / engine.getSampleRate());
                              arrange.importMidi (fc.getResults(), arrange.getSelectedTrack(), std::floor (beat / 4.0) * 4.0);
                          });
}

// Space like Reaper: play from the cursor; stop goes back to where playback started
void MainComponent::togglePlayStop()
{
    if (engine.isRecording()) { engine.toggleRecord(); return; }
    if (engine.isPlaying())
    {
        engine.stop();
        engine.setPosition (playStartPos);
    }
    else
    {
        playStartPos = engine.getPlayPosition();
        engine.play();
    }
    arrange.repaint();
}

// keys pressed in the mixer, plugin windows or anywhere else in Shed land here
bool MainComponent::keyPressed (const KeyPress& k, Component*)
{
    return keyPressed (k);
}

void MainComponent::showMixer()
{
    if (mixer == nullptr)
    {
        MixerHooks h;
        h.openPlugin = [this] (AudioPluginInstance* p, const String& owner) { openPluginEditor (p, owner); };
        h.closePlugin = [this] (AudioPluginInstance* p) { closePluginWindowFor (p); };
        h.toggleMultiOut = [this] (Track& t) { toggleMultiOut (t); };
        h.removeBus = [this] (int i) { removeBus (i); };
        mixer = std::make_unique<MixerWindow> (engine, std::move (h));
        mixer->addKeyListener (this);
    }
    mixer->setVisible (true);
    mixer->toFront (true);
}

void MainComponent::toggleMultiOut (Track& t)
{
    if (engine.indexOf (&t) < 0) return;
    if (! t.subOuts.isEmpty())
    {
        for (auto* so : t.subOuts) for (auto& s : so->fx) closePluginWindowFor (s.instance.get());
        engine.disableMultiOut (t);
        return;
    }
    String err;
    if (! engine.enableMultiOut (t, err))
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Multiple outputs", err);
        return;
    }
    showMixer();   // the new channels are in the mixer, under the track
}

void MainComponent::removeBus (int index)
{
    auto& buses = engine.getBuses();
    if (! isPositiveAndBelow (index, buses.size())) return;
    for (auto& s : buses[index]->fx) closePluginWindowFor (s.instance.get());
    engine.removeBus (index);
}

// N / Insert: a MIDI clip exactly the length of the time selection (or 4 bars at the playhead) on the selected track
void MainComponent::insertMidiClip()
{
    auto& tracks = engine.getTracks();
    Track* t = isPositiveAndBelow (arrange.getSelectedTrack(), tracks.size()) ? tracks[arrange.getSelectedTrack()] : nullptr;
    if (t == nullptr || t->type != TrackType::Midi)
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Insert MIDI clip",
                                          "Select a MIDI track first (click its header), then press N.");
        return;
    }
    double start, length;
    if (arrange.hasTimeSelection()) { start = arrange.selStart; length = arrange.selEnd - arrange.selStart; }
    else
    {
        start = std::floor (engine.secondsToBeats (engine.getPlayPosition() / engine.getSampleRate()) / 4.0) * 4.0;
        length = 16.0;
    }
    Engine::ScopedEdit undo (engine, "Insert MIDI clip");
    auto* c = engine.addMidiClip (*t, start, length);
    arrange.clearClipSelection();
    arrange.selection = { t, nullptr, c };
    arrange.repaint();
}

void MainComponent::showShortcuts()
{
    AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Shortcuts",
        "Space - play / pause\n"
        "R - record armed tracks\n"
        "Home - go to start\n"
        "S - split at playhead (or at both edges of the time selection)\n"
        "Del - delete selected clip(s)\n"
        "M - add a marker (playhead, or start of the selection)\n"
        "Shift+R - new song from the time selection\n"
        "Esc - clear selections\n"
        "C - metronome on/off\n"
        "+ / - (or Ctrl+wheel) - zoom\n"
        "Shift+wheel - scroll horizontally\n\n"
        "Drag on empty timeline - time selection\n"
        "Click a bar number, Shift+click another - select those bars\n"
        "Shift+click clips - select several\n"
        "Double-click an empty MIDI lane - new clip\n"
        "Double-click a MIDI clip - piano roll (PC / CC lanes at the bottom)\n"
        "Drag a clip's right edge - trim / extend\n"
        "Right-click the timeline - grid, snap, songs, markers\n\n"
        "Ctrl+T / Ctrl+Shift+T - add audio / MIDI track\n"
        "Ctrl+S save, Ctrl+O open, Ctrl+E export, Ctrl+I import\n"
        "Ctrl+Z undo, Ctrl+Shift+Z (or Ctrl+Y) redo\n"
        "N (or Insert) - new MIDI clip the length of the time selection (or 4 bars) on the selected MIDI track\n"
        "X - mixer (buses, sends, master FX, multi-out instruments)\n"
        "Drop .mid files on the lanes to import them\n\n"
        "Piano roll:\n"
        "Click empty space - add a note (drag to set its length)\n"
        "Ctrl+drag or right-drag - box select (add Shift to add to the selection)\n"
        "Ctrl+click - add / remove a note from the selection\n"
        "Drag notes - move the selection; drag a right edge - resize; Alt+drag - velocity\n"
        "Up/Down - transpose (Shift = octave); Left/Right - nudge by the grid (Shift = bar)\n"
        "Ctrl+A select all, Ctrl+C/X/V copy/cut/paste, Ctrl+D duplicate, Q quantize\n"
        "Right-click empty space or the Edit button - quantize settings, transpose, velocity,\n"
        "humanize, legato, export clip as .mid");
}

//==============================================================================
void MainComponent::openPianoRoll (MidiClip* c)
{
    if (c == nullptr) return;
    for (auto* w : pianoRolls)
        if (w->getClip() == c) { w->toFront (true); return; }

    pianoRolls.add (new PianoRollWindow (engine, *c, [safe = SafePointer<MainComponent> (this)] (PianoRollWindow* w)
    {
        MessageManager::callAsync ([safe, w]
        {
            if (safe != nullptr) safe->pianoRolls.removeObject (w);
        });
    },
    [safe = SafePointer<MainComponent> (this)] (bool redo) { if (safe != nullptr) safe->doUndo (redo); }));
}

void MainComponent::closePianoRollFor (MidiClip* c)
{
    for (int i = pianoRolls.size(); --i >= 0;)
        if (pianoRolls[i]->getClip() == c)
            pianoRolls.remove (i);
}

void MainComponent::openPluginWindow (Track& t, int slot)
{
    if (! isPositiveAndBelow (slot, (int) t.plugins.size()) || t.plugins[(size_t) slot].instance == nullptr) return;
    openPluginEditor (t.plugins[(size_t) slot].instance.get(), t.name);
}

void MainComponent::openPluginEditor (AudioPluginInstance* inst, const String& owner)
{
    if (inst == nullptr) return;
    for (auto* w : pluginWindows)
        if (&w->plugin == inst) { w->toFront (true); return; }

    pluginWindows.add (new PluginWindow (*inst, owner, [safe = SafePointer<MainComponent> (this)] (PluginWindow* w)
    {
        MessageManager::callAsync ([safe, w]
        {
            if (safe != nullptr) safe->pluginWindows.removeObject (w);
        });
    }));
    pluginWindows.getLast()->addKeyListener (this);
}

void MainComponent::closePluginWindowFor (AudioPluginInstance* inst)
{
    for (int i = pluginWindows.size(); --i >= 0;)
        if (&pluginWindows[i]->plugin == inst)
            pluginWindows.remove (i);
}

void MainComponent::removePlugin (Track& t, int slot)
{
    if (! isPositiveAndBelow (slot, (int) t.plugins.size())) return;
    if (slot == 0 && ! t.subOuts.isEmpty()) toggleMultiOut (t);   // its outputs go with the instrument
    closePluginWindowFor (t.plugins[(size_t) slot].instance.get());
    auto doomed = engine.takePlugin (t, slot);
    doomed.reset();
}

void MainComponent::deleteTrack (int index)
{
    auto& tracks = engine.getTracks();
    if (! isPositiveAndBelow (index, tracks.size())) return;
    auto& t = *tracks[index];
    for (auto* c : t.midiClips) closePianoRollFor (c);
    for (auto& s : t.plugins) closePluginWindowFor (s.instance.get());
    for (auto* so : t.subOuts) for (auto& s : so->fx) closePluginWindowFor (s.instance.get());
    arrange.selection = {};
    engine.removeTrack (index);
    if (mixer != nullptr) mixer->refreshNow();
}

void MainComponent::closeAllWindows()
{
    mixer.reset();   // a new project gets a fresh mixer
    RegionsEditor::closeWindow();
    pianoRolls.clear();
    pluginWindows.clear();
}

//==============================================================================
// Songs, Shed Live and Reaper
//==============================================================================
void MainComponent::setTheme (int mode)
{
    appProps.getUserSettings()->setValue ("theme", mode);
    appProps.saveIfNeeded();
    shedtheme::apply (mode);
    if (auto* top = getTopLevelComponent())
    {
        if (auto* w = dynamic_cast<DocumentWindow*> (top)) w->setBackgroundColour (shedtheme::window());
        top->sendLookAndFeelChange();
        top->repaint();
    }
    repaint();
}

void MainComponent::newSongHere()
{
    Region r;
    r.name = "Song " + String ((int) engine.getRegions().size() + 1);
    r.startSec = engine.getPlayPosition() / engine.getSampleRate();
    r.tempo[0].bpm = engine.getBpm();
    engine.getRegions().push_back (r);
    engine.sendChangeMessage();
    RegionsEditor::openWindow (engine);
}

void MainComponent::showLiveExportDialog()
{
    auto& regions = engine.getRegions();
    if (regions.empty())
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Export to Shed Live",
            "There are no songs yet. Use Songs > New song at playhead to mark where each song starts and ends.");
        return;
    }
    if (engine.isPlaying()) engine.stop();

    struct Opts { OwnedArray<ToggleButton> boxes; };
    auto opts = std::make_shared<Opts>();

    dialog = std::make_unique<AlertWindow> ("Export to Shed Live",
        "Tick the songs to export (in this order). Each song's tracks are rendered from its bar 1 into a Shed Live song folder.",
        MessageBoxIconType::NoIcon, this);
    for (auto& r : regions)
    {
        auto* b = opts->boxes.add (new ToggleButton (r.name));
        b->setSize (360, 24);
        b->setToggleState (true, dontSendNotification);
        dialog->addCustomComponent (b);
    }
    dialog->addTextEditor ("set", projectFile != File() ? projectFile.getFileNameWithoutExtension() : String ("My Set"),
                           "Set name (leave empty to export songs only):");
    dialog->addButton ("Choose folder & export", 1, KeyPress (KeyPress::returnKey));
    dialog->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));

    dialog->enterModalState (true, ModalCallbackFunction::create ([this, opts] (int r)
    {
        const auto setName = dialog->getTextEditorContents ("set").trim();
        std::vector<int> idx;
        for (int i = 0; i < opts->boxes.size(); ++i)
            if (opts->boxes[i]->getToggleState()) idx.push_back (i);
        MessageManager::callAsync ([this, opts] { dialog.reset(); });
        if (r != 1 || idx.empty()) return;

        auto start = File (appProps.getUserSettings()->getValue ("liveLibrary",
                           File::getSpecialLocation (File::userMusicDirectory).getChildFile ("Shed Live").getFullPathName()));
        start.createDirectory();
        chooser = std::make_unique<FileChooser> ("Export into this folder (your Shed Live library)", start);
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                              [this, idx, setName] (const FileChooser& fc)
        {
            auto folder = fc.getResult();
            if (! folder.isDirectory()) return;
            appProps.getUserSettings()->setValue ("liveLibrary", folder.getFullPathName());
            appProps.saveIfNeeded();
            liveexport::exportRegions (engine, idx, folder, setName);
        });
    }));
}

void MainComponent::importLiveSet()
{
    chooser = std::make_unique<FileChooser> ("Pick a Shed Live set (.json) or a song's .json file",
                                             File (appProps.getUserSettings()->getValue ("liveLibrary", File::getSpecialLocation (File::userMusicDirectory).getFullPathName())),
                                             "*.json");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                          [this] (const FileChooser& fc)
    {
        auto f = fc.getResult();
        if (! f.existsAsFile()) return;
        String report;
        const bool ok = liveexport::importLiveSet (engine, f, report);
        AlertWindow::showMessageBoxAsync (ok ? MessageBoxIconType::InfoIcon : MessageBoxIconType::WarningIcon, "Import from Shed Live", report);
    });
}

void MainComponent::importReaper()
{
    chooser = std::make_unique<FileChooser> ("Pick a Reaper project (.rpp) to add to this project", File::getSpecialLocation (File::userDocumentsDirectory));
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                          [this] (const FileChooser& fc)
    {
        auto f = fc.getResult();
        if (! f.existsAsFile()) return;
        String report;
        reaperMissing.clear();
        const bool ok = reaper::importProject (engine, f, report, &reaperMissing);
        bpmSlider.setValue (engine.getBpm(), dontSendNotification);
        showReaperReport ("Import Reaper session", report, ok);
    });
}

// Opens a Reaper session as a fresh, unsaved Shed project.
void MainComponent::openReaperAsProject (const File& f)
{
    closeAllWindows();
    engine.clearProject();
    projectFile = File();
    String report;
    reaperMissing.clear();
    const bool ok = reaper::importProject (engine, f, report, &reaperMissing);
    bpmSlider.setValue (engine.getBpm(), dontSendNotification);
    masterSlider.setValue (0.0, dontSendNotification);
    updateTitle();
    showReaperReport ("Open Reaper session", report + (ok ? "\nUse File > Save As to keep it as a Shed project." : ""), ok);
}

// The import result, with "Locate folder..." while audio files are missing.
void MainComponent::showReaperReport (const String& title, const String& text, bool ok)
{
    if (reaperMissing.empty())
    {
        AlertWindow::showMessageBoxAsync (ok ? MessageBoxIconType::InfoIcon : MessageBoxIconType::WarningIcon, title, text);
        return;
    }
    dialog = std::make_unique<AlertWindow> (title, text + "\n\n" + String ((int) reaperMissing.size())
                                            + " file(s) still missing. Locate folder... searches a folder (and its subfolders) for them by name.",
                                            MessageBoxIconType::WarningIcon, this);
    dialog->addButton ("Locate folder...", 1);
    dialog->addButton ("Skip", 0, KeyPress (KeyPress::escapeKey));
    dialog->enterModalState (true, ModalCallbackFunction::create ([this] (int r)
    {
        MessageManager::callAsync ([this] { dialog.reset(); });
        if (r != 1) { reaperMissing.clear(); return; }
        chooser = std::make_unique<FileChooser> ("Folder that has the missing audio", File::getSpecialLocation (File::userHomeDirectory));
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& fc)
        {
            auto folder = fc.getResult();
            if (! folder.isDirectory()) { reaperMissing.clear(); return; }
            MouseCursor::showWaitCursor();
            const int found = reaper::relinkMissing (engine, reaperMissing, folder);
            MouseCursor::hideWaitCursor();
            String msg = "Found " + String (found) + " file(s) in " + folder.getFullPathName() + ".";
            for (auto& m : reaperMissing) msg << "\nStill missing: " << m.file;
            showReaperReport ("Locate missing files", msg, true);
        });
    }));
}

void MainComponent::exportReaper()
{
    chooser = std::make_unique<FileChooser> ("Save as a Reaper project",
                                             (projectFile != File() ? projectFile.getParentDirectory() : File::getSpecialLocation (File::userDocumentsDirectory))
                                                 .getChildFile ((projectFile != File() ? projectFile.getFileNameWithoutExtension() : String ("Shed export")) + ".RPP"),
                                             "*.rpp;*.RPP");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
                          [this] (const FileChooser& fc)
    {
        auto f = fc.getResult();
        if (f == File()) return;
        if (! f.hasFileExtension ("rpp")) f = f.withFileExtension ("RPP");
        String report;
        const bool ok = reaper::exportProject (engine, f, report);
        AlertWindow::showMessageBoxAsync (ok ? MessageBoxIconType::InfoIcon : MessageBoxIconType::WarningIcon, "Export Reaper session", report);
    });
}
