#include "LiveComponent.h"

using namespace shedlive;

namespace
{
const juce::Colour bg (0xff121214), panel (0xff1c1d21), text (0xffe8e8e8), dim (0xff8a8d96),
                   green (0xff3ddc84), amber (0xffffb020), red (0xffff4d4d), magenta (0xffd45cff),
                   cyan (0xff3ec7ff), accent (0xffff7a1a);

juce::String fmtTime (double s)
{
    const bool neg = s < 0;
    s = std::abs (s);
    const int m = (int) (s / 60.0), sec = (int) s % 60;
    return (neg ? "-" : "") + juce::String (m) + ":" + juce::String (sec).paddedLeft ('0', 2);
}

juce::FontOptions font (float h, bool bold = false)
{
    return juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain);
}

juce::FontOptions mono (float h)
{
    return juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), h, juce::Font::bold);
}
} // namespace

//==============================================================================
// AppMidiSink
//==============================================================================
void AppMidiSink::setOutput (std::unique_ptr<juce::MidiOutput> o)
{
    if (o != nullptr)
        o->startBackgroundThread();
    {
        juce::SpinLock::ScopedLockType sl (lock);
        std::swap (out, o);
    }
    // the old output (now in o) is closed here, outside the lock
}

juce::String AppMidiSink::getOutputName() const
{
    return out != nullptr ? out->getName() : juce::String ("(none)");
}

void AppMidiSink::sendBlock (const juce::MidiBuffer& events, int, double sampleRate)
{
    juce::SpinLock::ScopedTryLockType tl (lock);
    if (tl.isLocked() && out != nullptr)
        out->sendBlockOfMessages (events, juce::Time::getMillisecondCounterHiRes() + latencyMs.load(), sampleRate);
}

//==============================================================================
// MIDI bindings
//==============================================================================
juce::String actionName (Action a)
{
    switch (a)
    {
        case Action::Play:      return "Play";
        case Action::Stop:      return "Stop";
        case Action::PlayStop:  return "Play / Stop";
        case Action::Next:      return "Next song";
        case Action::Previous:  return "Previous song";
        case Action::Continue:  return "Continue (exit vamp)";
        case Action::Count:     break;
    }
    return {};
}

bool MidiBinding::matches (const juce::MidiMessage& m) const
{
    if (type == None || m.getChannel() != channel) return false;
    if (type == CC)   return m.isController() && m.getControllerNumber() == number && m.getControllerValue() >= 64;
    if (type == PC)   return m.isProgramChange() && m.getProgramChangeNumber() == number;
    if (type == Note) return m.isNoteOn() && m.getNoteNumber() == number;
    return false;
}

juce::String MidiBinding::describe() const
{
    switch (type)
    {
        case CC:   return "CC " + juce::String (number) + " (ch " + juce::String (channel) + ")";
        case PC:   return "PC " + juce::String (number + 1) + " (ch " + juce::String (channel) + ")";
        case Note: return "Note " + juce::MidiMessage::getMidiNoteName (number, true, true, 4)
                          + " (ch " + juce::String (channel) + ")";
        case None: break;
    }
    return "-";
}

juce::String MidiBinding::toString() const
{
    return juce::String ((int) type) + ":" + juce::String (channel) + ":" + juce::String (number);
}

MidiBinding MidiBinding::fromString (const juce::String& s)
{
    auto p = juce::StringArray::fromTokens (s, ":", "");
    MidiBinding b;
    if (p.size() == 3)
    {
        b.type = (Type) juce::jlimit (0, 3, p[0].getIntValue());
        b.channel = p[1].getIntValue();
        b.number = p[2].getIntValue();
    }
    return b;
}

MidiBinding MidiBinding::fromMessage (const juce::MidiMessage& m)
{
    MidiBinding b;
    b.channel = m.getChannel();
    if (m.isController())          { b.type = CC;   b.number = m.getControllerNumber(); }
    else if (m.isProgramChange())  { b.type = PC;   b.number = m.getProgramChangeNumber(); }
    else if (m.isNoteOn())         { b.type = Note; b.number = m.getNoteNumber(); }
    return b;
}

//==============================================================================
// The big status display
//==============================================================================
class ShowDisplay : public juce::Component
{
public:
    ShowController::Status status;
    juce::StringArray problems;
    bool playing = false;

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (panel);
        g.fillRoundedRectangle (r, 8.0f);
        auto area = r.reduced (18.0f, 14.0f);

        using P = ShowController::Phase;
        const auto& s = status;

        // ---- phase pill + beat light ----
        auto top = area.removeFromTop (40.0f);
        juce::Colour pc = dim;
        juce::String phaseText = ShowController::phaseName (s.phase);
        switch (s.phase)
        {
            case P::Cued:     pc = green.withMultipliedBrightness (0.7f); break;
            case P::CountIn:  pc = amber; break;
            case P::Playing:  pc = green; break;
            case P::Vamping:  pc = magenta; break;
            case P::Gap:      pc = cyan; phaseText << " " << juce::String (juce::jmax (0.0, s.gapRemainingSec), 1) << "s"; break;
            case P::Empty: case P::EndOfSet: break;
        }
        g.setFont (font (20.0f, true));
        const float pillW = juce::GlyphArrangement::getStringWidth (juce::Font (font (20.0f, true)), phaseText) + 30.0f;
        auto pill = top.removeFromLeft (pillW).reduced (0, 4);
        g.setColour (pc);
        g.fillRoundedRectangle (pill, pill.getHeight() / 2);
        g.setColour (juce::Colours::black);
        g.drawText (phaseText, pill, juce::Justification::centred);

        const bool counting = s.phase == P::CountIn || s.phase == P::Playing || s.phase == P::Vamping;
        auto light = top.removeFromRight (40.0f).reduced (2.0f);
        const bool lit = counting && s.barBeat.beatFraction < 0.18;
        g.setColour (lit ? (s.barBeat.beat == 1 ? red : green) : juce::Colours::white.withAlpha (0.08f));
        g.fillEllipse (light);

        if (s.bedName.isNotEmpty())
        {
            g.setColour (cyan);
            g.setFont (font (16.0f));
            g.drawText ("~ bed: " + s.bedName, top.reduced (12, 0), juce::Justification::centredLeft);
        }

        // ---- song name ----
        area.removeFromTop (6.0f);
        g.setColour (text);
        g.setFont (font (juce::jlimit (28.0f, 64.0f, getHeight() * 0.11f), true));
        g.drawFittedText (s.phase == P::EndOfSet ? juce::String ("End of set")
                                                 : s.phase == P::Empty ? juce::String ("Open a set to start") : s.songName,
                          area.removeFromTop (juce::jlimit (36.0f, 72.0f, getHeight() * 0.13f)).toNearestInt(),
                          juce::Justification::centredLeft, 1);

        // ---- bar.beat ----
        auto big = area.removeFromTop (juce::jlimit (60.0f, 150.0f, getHeight() * 0.27f));
        juce::String bb;
        if (s.phase == P::CountIn)
            bb = "IN " + juce::String (s.barBeat.beat);
        else if (s.phase == P::Cued || s.phase == P::Gap || s.phase == P::Playing || s.phase == P::Vamping)
            bb = juce::String (juce::jmax (1, s.barBeat.bar)) + "." + juce::String (s.barBeat.beat);
        g.setColour (s.phase == P::CountIn ? amber : text);
        g.setFont (mono (big.getHeight() * 0.9f));
        g.drawText (bb, big, juce::Justification::centredLeft);

        // ---- tempo / section ----
        auto row = area.removeFromTop (34.0f);
        g.setFont (font (24.0f, true));
        g.setColour (accent);
        juce::String tempo = juce::String (s.barBeat.bpm, 1) + " BPM   " + juce::String (s.barBeat.num) + "/" + juce::String (s.barBeat.den);
        g.drawText (tempo, row.removeFromLeft (row.getWidth() * 0.5f), juce::Justification::centredLeft);
        g.setColour (text);
        g.drawText (s.section, row, juce::Justification::centredRight);

        // ---- progress ----
        area.removeFromTop (8.0f);
        auto prog = area.removeFromTop (14.0f);
        g.setColour (juce::Colours::white.withAlpha (0.1f));
        g.fillRoundedRectangle (prog, 4.0f);
        if (s.lengthSec > 0)
        {
            const float frac = (float) juce::jlimit (0.0, 1.0, s.positionSec / s.lengthSec);
            g.setColour (s.phase == P::Vamping ? magenta : green);
            g.fillRoundedRectangle (prog.withWidth (prog.getWidth() * frac), 4.0f);
        }
        auto times = area.removeFromTop (26.0f);
        g.setFont (font (18.0f));
        g.setColour (dim);
        g.drawText (fmtTime (juce::jmax (0.0, s.positionSec)) + " / " + fmtTime (s.lengthSec), times, juce::Justification::centredLeft);
        g.drawText ("-" + fmtTime (juce::jmax (0.0, s.lengthSec - juce::jmax (0.0, s.positionSec))) + "   ends: "
                        + endModeToString (s.endMode).toUpperCase(),
                    times, juce::Justification::centredRight);

        // ---- vamp banner ----
        if (s.phase == P::Vamping)
        {
            area.removeFromTop (6.0f);
            auto ban = area.removeFromTop (36.0f);
            g.setColour (magenta.withAlpha (0.25f));
            g.fillRoundedRectangle (ban, 6.0f);
            g.setColour (magenta);
            g.setFont (font (22.0f, true));
            g.drawText (s.continuePending ? "LAST TIME THROUGH" : "VAMPING - hit CONTINUE to move on", ban, juce::Justification::centred);
        }

        // ---- next ----
        area.removeFromTop (10.0f);
        g.setFont (font (26.0f, true));
        g.setColour (dim);
        auto nx = area.removeFromTop (34.0f);
        g.drawText ("NEXT", nx.removeFromLeft (80.0f), juce::Justification::centredLeft);
        g.setColour (text);
        g.drawText (s.nextName.isNotEmpty() ? s.nextName : juce::String ("-"), nx, juce::Justification::centredLeft);

        // ---- problems ----
        if (! problems.isEmpty())
        {
            g.setFont (font (14.0f));
            g.setColour (amber);
            auto pr = area.removeFromBottom (juce::jmin (area.getHeight(), 18.0f * (float) problems.size()));
            for (int i = 0; i < problems.size(); ++i)
                g.drawText (problems[i], pr.removeFromTop (18.0f), juce::Justification::centredLeft);
        }
    }
};

//==============================================================================
// Settings window
//==============================================================================
class LearnRow : public juce::Component
{
public:
    LearnRow (LiveComponent& o, Action a) : owner (o), action (a)
    {
        name.setText (actionName (a), juce::dontSendNotification);
        addAndMakeVisible (name);
        addAndMakeVisible (value);
        addAndMakeVisible (learn);
        addAndMakeVisible (clear);
        learn.onClick = [this] { owner.startLearning (action); refresh(); };
        clear.onClick = [this] { owner.setBinding (action, {}); refresh(); };
        refresh();
    }
    void refresh()
    {
        const bool l = owner.getLearning() == (int) action;
        value.setText (l ? juce::String ("press a button...") : owner.getBinding (action).describe(), juce::dontSendNotification);
        value.setColour (juce::Label::textColourId, l ? amber : text);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        name.setBounds (r.removeFromLeft (200));
        clear.setBounds (r.removeFromRight (70).reduced (2));
        learn.setBounds (r.removeFromRight (80).reduced (2));
        value.setBounds (r);
    }

private:
    LiveComponent& owner;
    Action action;
    juce::Label name, value;
    juce::TextButton learn { "Learn" }, clear { "Clear" };
};

class ControllerPage : public juce::Component, private juce::Timer
{
public:
    explicit ControllerPage (LiveComponent& o) : owner (o)
    {
        info.setText ("Pick an action, hit Learn, then press the button on the drummer's controller. "
                      "Keys: Space = play/stop, Enter = play, Esc = stop, arrows = prev/next, C = continue, F11 = full screen.",
                      juce::dontSendNotification);
        info.setJustificationType (juce::Justification::topLeft);
        addAndMakeVisible (info);
        for (int i = 0; i < (int) Action::Count; ++i)
            addAndMakeVisible (rows.add (new LearnRow (owner, (Action) i)));
        startTimerHz (10);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        info.setBounds (r.removeFromTop (50));
        for (auto* row : rows)
            row->setBounds (r.removeFromTop (34));
    }

private:
    void timerCallback() override { for (auto* r : rows) r->refresh(); }
    LiveComponent& owner;
    juce::Label info;
    juce::OwnedArray<LearnRow> rows;
};

class AudioPage : public juce::Component
{
public:
    explicit AudioPage (LiveComponent& o)
        : owner (o), selector (o.getDeviceManager(), 0, 0, 2, 64, true, false, false, false)
    {
        addAndMakeVisible (selector);
        midiOutLabel.setText ("MIDI out (Kemper, switchers, lights):", juce::dontSendNotification);
        addAndMakeVisible (midiOutLabel);
        addAndMakeVisible (midiOutBox);

        devices = juce::MidiOutput::getAvailableDevices();
        midiOutBox.addItem ("(none)", 1);
        int selected = 1;
        for (int i = 0; i < devices.size(); ++i)
        {
            midiOutBox.addItem (devices[i].name, i + 2);
            if (devices[i].name == owner.getMidiSink().getOutputName())
                selected = i + 2;
        }
        midiOutBox.setSelectedId (selected, juce::dontSendNotification);
        midiOutBox.onChange = [this]
        {
            const int idx = midiOutBox.getSelectedId() - 2;
            if (idx >= 0 && idx < devices.size())
            {
                owner.getMidiSink().setOutput (juce::MidiOutput::openDevice (devices[idx].identifier));
                owner.saveMidiOutChoice (devices[idx].identifier);
            }
            else
            {
                owner.getMidiSink().setOutput (nullptr);
                owner.saveMidiOutChoice ({});
            }
        };
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        auto bottom = r.removeFromBottom (36);
        midiOutLabel.setBounds (bottom.removeFromLeft (280));
        midiOutBox.setBounds (bottom.reduced (2));
        selector.setBounds (r);
    }

private:
    LiveComponent& owner;
    juce::AudioDeviceSelectorComponent selector;
    juce::Label midiOutLabel;
    juce::ComboBox midiOutBox;
    juce::Array<juce::MidiDeviceInfo> devices;
};

class SettingsPanel : public juce::TabbedComponent
{
public:
    explicit SettingsPanel (LiveComponent& o) : juce::TabbedComponent (juce::TabbedButtonBar::TabsAtTop)
    {
        addTab ("Audio / MIDI", panel, new AudioPage (o), true);
        addTab ("Drummer controller", panel, new ControllerPage (o), true);
        setSize (640, 600);
    }
};

//==============================================================================
// LiveComponent
//==============================================================================
LiveComponent::LiveComponent()
{
    juce::PropertiesFile::Options opts;
    opts.applicationName = "ShedLive";
    opts.filenameSuffix = ".settings";
    opts.osxLibrarySubFolder = "Application Support";
    opts.folderName = "ShedLive";
    props.setStorageParameters (opts);
    auto* settings = props.getUserSettings();

    formats.registerBasicFormats();

    // audio: ask for up to 64 outs, restore the last device
    auto state = settings->getXmlValue ("audioState");
    deviceManager.initialise (0, 64, state.get(), true);
    deviceManager.addChangeListener (this);

    // MIDI in: listen to everything that's plugged in
    for (auto& d : juce::MidiInput::getAvailableDevices())
        deviceManager.setMidiInputDeviceEnabled (d.identifier, true);
    deviceManager.addMidiInputDeviceCallback ({}, this);

    // MIDI out
    auto outId = settings->getValue ("midiOut");
    if (outId.isNotEmpty())
        for (auto& d : juce::MidiOutput::getAvailableDevices())
            if (d.identifier == outId)
                midiSink.setOutput (juce::MidiOutput::openDevice (d.identifier));
    engine.setMidiSink (&midiSink);

    for (int i = 0; i < (int) Action::Count; ++i)
        bindings[(size_t) i] = MidiBinding::fromString (settings->getValue ("bind" + juce::String (i)));

    show = std::make_unique<ShowController> (engine, formats);
    show->onChange = [this] { refreshList(); };

    // ---- UI ----
    display = std::make_unique<ShowDisplay>();
    addAndMakeVisible (*display);

    for (auto* b : { &openSetBtn, &newSetBtn, &openSongBtn, &fromWavsBtn, &saveSetBtn, &settingsBtn,
                     &upBtn, &downBtn, &removeBtn, &addSongBtn, &addInterludeBtn,
                     &prevBtn, &stopBtn, &playBtn, &continueBtn, &nextBtn })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (*b);
    }
    openSetBtn.onClick = [this] { chooseOpenSet(); };
    newSetBtn.onClick = [this] { chooseNewSet(); };
    openSongBtn.onClick = [this] { chooseOpenSong(); };
    fromWavsBtn.onClick = [this] { chooseSongFromWavs(); };
    saveSetBtn.onClick = [this] { saveSet(); };
    settingsBtn.onClick = [this] { showSettings(); };
    upBtn.onClick = [this] { moveItem (-1); };
    downBtn.onClick = [this] { moveItem (1); };
    removeBtn.onClick = [this] { removeItem(); };
    addSongBtn.onClick = [this] { chooseAddSong(); };
    addInterludeBtn.onClick = [this] { chooseAddInterlude(); };

    prevBtn.onClick = [this] { trigger (Action::Previous); };
    stopBtn.onClick = [this] { trigger (Action::Stop); };
    playBtn.onClick = [this] { trigger (Action::Play); };
    continueBtn.onClick = [this] { trigger (Action::Continue); };
    nextBtn.onClick = [this] { trigger (Action::Next); };

    playBtn.setColour (juce::TextButton::buttonColourId, green.withMultipliedBrightness (0.55f));
    stopBtn.setColour (juce::TextButton::buttonColourId, red.withMultipliedBrightness (0.5f));
    continueBtn.setColour (juce::TextButton::buttonColourId, magenta.withMultipliedBrightness (0.45f));

    deviceLabel.setColour (juce::Label::textColourId, dim);
    deviceLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (deviceLabel);

    setList.setRowHeight (40);
    setList.setColour (juce::ListBox::backgroundColourId, panel);
    setList.setWantsKeyboardFocus (false);
    addAndMakeVisible (setList);

    endBox.addItem ("Song default", 1);
    endBox.addItem ("Stop", 2);
    endBox.addItem ("Segue", 3);
    endBox.addItem ("Gap", 4);
    endBox.addItem ("Vamp", 5);
    endBox.setWantsKeyboardFocus (false);
    endBox.onChange = [this]
    {
        if (! canEdit()) return;
        auto& set = show->getSet();
        const int c = show->getStatus().cursor;
        if (c < 0 || c >= (int) set.items.size()) return;
        auto& it = set.items[(size_t) c];
        const int id = endBox.getSelectedId();
        it.overrideEnd = id > 1;
        if (id == 2) it.end = EndMode::Stop;
        if (id == 3) it.end = EndMode::Segue;
        if (id == 4) it.end = EndMode::Gap;
        if (id == 5) it.end = EndMode::Vamp;
        show->setEdited();
    };
    addAndMakeVisible (endBox);
    addAndMakeVisible (endLabel);

    setWantsKeyboardFocus (true);
    setSize (1200, 760);

    deviceManager.addAudioCallback (this);
    changeListenerCallback (&deviceManager);

    // straight back into the last set - so a box that boots into Shed Live is ready to go
    auto last = juce::File (settings->getValue ("lastSet"));
    if (last.existsAsFile())
        openSet (last);

    startTimerHz (30);
}

LiveComponent::~LiveComponent()
{
    stopTimer();
    deviceManager.removeAudioCallback (this);
    deviceManager.removeMidiInputDeviceCallback ({}, this);
    deviceManager.removeChangeListener (this);
    engine.setMidiSink (nullptr);
    show.reset();
    deviceManager.closeAudioDevice();
    setList.setModel (nullptr);
}

//==============================================================================
void LiveComponent::audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outputs, int numOutputs,
                                                      int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    engine.process (outputs, numOutputs, numSamples);
}

void LiveComponent::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    engine.reset();
    engine.prepare (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
    midiSink.setLatencyMs (1000.0 * (device->getOutputLatencyInSamples() + device->getCurrentBufferSizeSamples())
                           / device->getCurrentSampleRate());

    // songs were loaded for the old rate / block size: reload on the message thread
    juce::Component::SafePointer<LiveComponent> safe (this);
    juce::MessageManager::callAsync ([safe]
    {
        if (safe != nullptr && safe->show != nullptr)
            safe->show->reloadAll();
    });
}

void LiveComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (auto* d = deviceManager.getCurrentAudioDevice())
        deviceLabel.setText (d->getName() + "  |  " + juce::String (d->getActiveOutputChannels().countNumberOfSetBits())
                                 + " outs @ " + juce::String ((int) d->getCurrentSampleRate()) + " Hz  |  MIDI out: "
                                 + midiSink.getOutputName(),
                             juce::dontSendNotification);
    else
        deviceLabel.setText ("No audio device - open Settings", juce::dontSendNotification);

    if (auto xml = deviceManager.createStateXml())
        props.getUserSettings()->setValue ("audioState", xml.get());
}

void LiveComponent::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m)
{
    if (m.isActiveSense() || m.isMidiClock() || m.isSysEx() || m.isNoteOff())
        return;
    juce::Component::SafePointer<LiveComponent> safe (this);
    juce::MessageManager::callAsync ([safe, m]
    {
        if (safe != nullptr)
            safe->handleMidiOnMessageThread (m);
    });
}

void LiveComponent::handleMidiOnMessageThread (const juce::MidiMessage& m)
{
    if (learning >= 0)
    {
        auto b = MidiBinding::fromMessage (m);
        if (b.type != MidiBinding::None && ! (m.isController() && m.getControllerValue() < 64))
        {
            setBinding ((Action) learning, b);
            learning = -1;
        }
        return;
    }
    for (int i = 0; i < (int) Action::Count; ++i)
        if (bindings[(size_t) i].matches (m))
            trigger ((Action) i);
}

void LiveComponent::setBinding (Action a, MidiBinding b)
{
    // one button = one action
    if (b.type != MidiBinding::None)
        for (int i = 0; i < (int) Action::Count; ++i)
            if (bindings[(size_t) i].toString() == b.toString())
            {
                bindings[(size_t) i] = {};
                props.getUserSettings()->setValue ("bind" + juce::String (i), juce::String());
            }
    bindings[(size_t) a] = b;
    props.getUserSettings()->setValue ("bind" + juce::String ((int) a), b.type == MidiBinding::None ? juce::String() : b.toString());
    if (onBindingsChanged) onBindingsChanged();
}

void LiveComponent::saveMidiOutChoice (const juce::String& id)
{
    props.getUserSettings()->setValue ("midiOut", id);
    changeListenerCallback (&deviceManager);
}

//==============================================================================
void LiveComponent::trigger (Action a)
{
    switch (a)
    {
        case Action::Play:     show->play(); break;
        case Action::Stop:     show->stop(); break;
        case Action::PlayStop: show->playStop(); break;
        case Action::Next:     show->next(); break;
        case Action::Previous: show->previous(); break;
        case Action::Continue: show->continueVamp(); break;
        case Action::Count:    break;
    }
}

bool LiveComponent::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::spaceKey)                                 { trigger (Action::PlayStop); return true; }
    if (k == juce::KeyPress::returnKey)                                { trigger (Action::Play); return true; }
    if (k == juce::KeyPress::escapeKey)                                { trigger (Action::Stop); return true; }
    if (k == juce::KeyPress::rightKey || k == juce::KeyPress::downKey) { trigger (Action::Next); return true; }
    if (k == juce::KeyPress::leftKey || k == juce::KeyPress::upKey)    { trigger (Action::Previous); return true; }
    if (k.getTextCharacter() == 'c' || k.getTextCharacter() == 'C')    { trigger (Action::Continue); return true; }
    if (k == juce::KeyPress (juce::KeyPress::F11Key))                  { toggleFullScreen(); return true; }
    return false;
}

void LiveComponent::timerCallback()
{
    show->poll();
    addProblems (show->takeProblems());

    auto st = show->getStatus();
    display->status = st;
    display->problems = problems;
    display->playing = engine.isPlaying();
    display->repaint();

    const bool playing = engine.isPlaying();
    for (auto* b : { &upBtn, &downBtn, &removeBtn, &addSongBtn, &addInterludeBtn, &openSetBtn, &newSetBtn,
                     &openSongBtn, &fromWavsBtn, &prevBtn, &nextBtn })
        b->setEnabled (! playing);
    endBox.setEnabled (! playing);
    continueBtn.setEnabled (playing);

    if (st.cursor != lastCursor)
        refreshList();
}

void LiveComponent::addProblems (const juce::StringArray& p)
{
    for (auto& s : p)
    {
        DBG ("Shed Live: " << s);
        problems.add (s);
    }
    while (problems.size() > 4)
        problems.remove (0);
}

//==============================================================================
void LiveComponent::paint (juce::Graphics& g)
{
    g.fillAll (bg);
}

void LiveComponent::resized()
{
    auto r = getLocalBounds().reduced (8);

    auto bar = r.removeFromTop (34);
    for (auto* b : { &openSetBtn, &newSetBtn, &openSongBtn, &fromWavsBtn, &saveSetBtn, &settingsBtn })
    {
        b->setBounds (bar.removeFromLeft (b == &fromWavsBtn ? 130 : 96).reduced (2, 0));
    }
    deviceLabel.setBounds (bar.reduced (6, 0));
    r.removeFromTop (8);

    auto transport = r.removeFromBottom (juce::jlimit (56, 90, getHeight() / 9));
    const int w = transport.getWidth() / 5;
    for (auto* b : { &prevBtn, &stopBtn, &playBtn, &continueBtn, &nextBtn })
        b->setBounds (transport.removeFromLeft (w).reduced (4, 0));
    r.removeFromBottom (8);

    auto left = r.removeFromLeft (juce::jlimit (240, 420, getWidth() / 3));
    r.removeFromLeft (8);

    auto edit2 = left.removeFromBottom (30);
    endLabel.setBounds (edit2.removeFromLeft (50));
    endBox.setBounds (edit2.reduced (2, 0));
    left.removeFromBottom (4);
    auto edit1 = left.removeFromBottom (30);
    const int ew = edit1.getWidth() / 5;
    for (auto* b : { &upBtn, &downBtn, &removeBtn, &addSongBtn, &addInterludeBtn })
        b->setBounds (edit1.removeFromLeft (ew).reduced (2, 0));
    left.removeFromBottom (6);
    setList.setBounds (left);

    display->setBounds (r);
}

//==============================================================================
// Set list
//==============================================================================
int LiveComponent::getNumRows()
{
    return (int) show->getSet().items.size();
}

void LiveComponent::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool)
{
    auto& items = show->getSet().items;
    if (row < 0 || row >= (int) items.size()) return;
    auto& it = items[(size_t) row];
    const auto st = show->getStatus();
    const bool isCursor = row == st.cursor;

    if (isCursor)
    {
        g.setColour ((engine.isPlaying() ? green : accent).withAlpha (0.25f));
        g.fillRect (0, 0, w, h);
        g.setColour (engine.isPlaying() ? green : accent);
        g.fillRect (0, 0, 4, h);
    }

    const bool interlude = it.type == SetItem::Type::Interlude;
    g.setColour (dim);
    g.setFont (font (16.0f));
    g.drawText (juce::String (row + 1), 8, 0, 30, h, juce::Justification::centredLeft);

    g.setColour (interlude ? cyan : text);
    g.setFont (juce::FontOptions (18.0f, interlude ? juce::Font::italic : juce::Font::bold));
    g.drawText ((interlude ? "~ " : "") + it.displayName, 40, 0, w - 120, h, juce::Justification::centredLeft);

    if (! interlude)
    {
        auto end = endModeToString (show->effectiveEnd (row)).toUpperCase();
        g.setFont (font (12.0f, it.overrideEnd));
        g.setColour (it.overrideEnd ? accent : dim);
        g.drawText (end, w - 76, 0, 70, h, juce::Justification::centredRight);
    }
}

void LiveComponent::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    if (! engine.isPlaying())
        show->select (row);
}

void LiveComponent::refreshList()
{
    setList.updateContent();
    setList.repaint();
    const int c = show->getStatus().cursor;
    lastCursor = c;
    if (c >= 0 && c < getNumRows())
        setList.scrollToEnsureRowIsOnscreen (c);
    refreshEditControls();
}

void LiveComponent::refreshEditControls()
{
    auto& items = show->getSet().items;
    const int c = show->getStatus().cursor;
    if (c < 0 || c >= (int) items.size() || items[(size_t) c].type != SetItem::Type::Song)
    {
        endBox.setSelectedId (0, juce::dontSendNotification);
        return;
    }
    auto& it = items[(size_t) c];
    int id = 1;
    if (it.overrideEnd)
        id = it.end == EndMode::Stop ? 2 : it.end == EndMode::Segue ? 3 : it.end == EndMode::Gap ? 4 : 5;
    endBox.setSelectedId (id, juce::dontSendNotification);
}

bool LiveComponent::canEdit()
{
    return ! engine.isPlaying();
}

//==============================================================================
// File actions
//==============================================================================
void LiveComponent::openSet (const juce::File& f)
{
    juce::String err;
    if (show->loadSet (f, err))
    {
        props.getUserSettings()->setValue ("lastSet", f.getFullPathName());
        problems.clear();
        addProblems (show->takeProblems());
    }
    else
        addProblems ({ err });
    refreshList();
}

void LiveComponent::chooseOpenSet()
{
    chooser = std::make_unique<juce::FileChooser> ("Open a set", juce::File(), "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult().existsAsFile())
                                  openSet (fc.getResult());
                          });
}

void LiveComponent::chooseNewSet()
{
    chooser = std::make_unique<juce::FileChooser> ("Save the new set as...", juce::File(), "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto f = fc.getResult();
                              if (f == juce::File()) return;
                              if (! f.hasFileExtension ("json")) f = f.withFileExtension ("json");
                              show->loadSongsAsSet ({}, f);
                              juce::String err;
                              if (show->getSet().save (err))
                                  props.getUserSettings()->setValue ("lastSet", f.getFullPathName());
                              else
                                  addProblems ({ err });
                              refreshList();
                          });
}

void LiveComponent::chooseOpenSong()
{
    chooser = std::make_unique<juce::FileChooser> ("Open a song folder", juce::File());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto d = fc.getResult();
                              if (! d.isDirectory()) return;
                              if (! d.getChildFile (SongDef::fileName).existsAsFile())
                              {
                                  addProblems ({ d.getFileName() + " has no song.json - use 'Song from WAVs' first" });
                                  return;
                              }
                              show->loadSongsAsSet ({ d }, d.getParentDirectory().getChildFile (d.getFileName() + " (set).json"));
                              refreshList();
                          });
}

void LiveComponent::chooseSongFromWavs()
{
    chooser = std::make_unique<juce::FileChooser> ("Pick a folder of rendered stems", juce::File());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto d = fc.getResult();
                              if (! d.isDirectory()) return;

                              juce::String msg;
                              if (d.getChildFile (SongDef::fileName).existsAsFile())
                                  msg = "That folder already has a song.json, so I left it alone.";
                              else
                              {
                                  auto def = SongDef::fromWavFolder (d, [this] (const juce::File& f)
                                  {
                                      std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (f));
                                      return r != nullptr ? (int) r->numChannels : 1;
                                  });
                                  juce::String err;
                                  if (! def.save (err))
                                  {
                                      addProblems ({ err });
                                      return;
                                  }
                                  msg = "Made song.json with " + juce::String ((int) def.stems.size()) + " stems, click on out "
                                        + outsToString (def.click.outs)
                                        + ".\nTempo is set to 120 BPM 4/4 - edit song.json for the real tempo map, markers and end mode.";
                              }

                              if (show->getSet().file != juce::File())
                                  addSongFolderToSet (d);
                              else
                                  show->loadSongsAsSet ({ d }, d.getParentDirectory().getChildFile (d.getFileName() + " (set).json"));
                              refreshList();
                              juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, d.getFileName(), msg);
                          });
}

void LiveComponent::addSongFolderToSet (const juce::File& folder)
{
    auto& set = show->getSet();
    SetItem it;
    it.path = relativePathForSet (folder, set.file);
    SongDef d; juce::String err;
    it.displayName = d.load (folder, err) ? d.name : folder.getFileName();
    const int at = juce::jlimit (0, (int) set.items.size(), show->getStatus().cursor + 1);
    set.items.insert (set.items.begin() + at, it);
    show->setEdited();
}

void LiveComponent::chooseAddSong()
{
    if (! canEdit()) return;
    if (show->getSet().file == juce::File())
    {
        addProblems ({ "Make or open a set first (New Set)" });
        return;
    }
    chooser = std::make_unique<juce::FileChooser> ("Add a song folder", show->getSet().file.getParentDirectory());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto d = fc.getResult();
                              if (d.isDirectory() && d.getChildFile (SongDef::fileName).existsAsFile())
                                  addSongFolderToSet (d);
                              else if (d.isDirectory())
                                  addProblems ({ d.getFileName() + " has no song.json - use 'Song from WAVs' first" });
                          });
}

void LiveComponent::chooseAddInterlude()
{
    if (! canEdit()) return;
    if (show->getSet().file == juce::File())
    {
        addProblems ({ "Make or open a set first (New Set)" });
        return;
    }
    chooser = std::make_unique<juce::FileChooser> ("Add an interlude (audio file, loops until the next song)",
                                                   show->getSet().file.getParentDirectory(), formats.getWildcardForAllFormats());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto f = fc.getResult();
                              if (! f.existsAsFile()) return;
                              auto& set = show->getSet();
                              SetItem it;
                              it.type = SetItem::Type::Interlude;
                              it.path = relativePathForSet (f, set.file);
                              it.displayName = f.getFileNameWithoutExtension();
                              const int at = juce::jlimit (0, (int) set.items.size(), show->getStatus().cursor + 1);
                              set.items.insert (set.items.begin() + at, it);
                              show->setEdited();
                          });
}

void LiveComponent::saveSet()
{
    auto& set = show->getSet();
    if (set.file == juce::File())
    {
        chooseNewSet();
        return;
    }
    juce::String err;
    if (set.save (err))
    {
        props.getUserSettings()->setValue ("lastSet", set.file.getFullPathName());
        addProblems ({ "Saved " + set.file.getFileName() });
    }
    else
        addProblems ({ err });
}

void LiveComponent::moveItem (int delta)
{
    if (! canEdit()) return;
    auto& items = show->getSet().items;
    const int c = show->getStatus().cursor;
    const int t = c + delta;
    if (c < 0 || c >= (int) items.size() || t < 0 || t >= (int) items.size()) return;
    std::swap (items[(size_t) c], items[(size_t) t]);
    show->select (t);
    show->setEdited();
}

void LiveComponent::removeItem()
{
    if (! canEdit()) return;
    auto& items = show->getSet().items;
    const int c = show->getStatus().cursor;
    if (c < 0 || c >= (int) items.size()) return;
    items.erase (items.begin() + c);
    if (! items.empty())
        show->select (juce::jmin (c, (int) items.size() - 1));
    show->setEdited();
}

void LiveComponent::showSettings()
{
    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (new SettingsPanel (*this));
    o.dialogTitle = "Shed Live settings";
    o.dialogBackgroundColour = bg;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}

void LiveComponent::toggleFullScreen()
{
    auto& desk = juce::Desktop::getInstance();
    if (desk.getKioskModeComponent() != nullptr)
        desk.setKioskModeComponent (nullptr);
    else if (auto* top = getTopLevelComponent())
        desk.setKioskModeComponent (top, false);
}
