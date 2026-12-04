#include "LiveComponent.h"
#include "SongEditor.h"
#include "BinaryData.h"

using namespace shedlive;

namespace
{
juce::Colour bg (0xff121214), panel (0xff1c1d21), text (0xffe8e8e8), dim (0xff8a8d96),
                   green (0xff3ddc84), amber (0xffffb020), red (0xffff4d4d), magenta (0xffd45cff),
                   cyan (0xff3ec7ff), accent (0xffff7a1a);

// 0 = follow the system, 1 = dark, 2 = light
void applyTheme (int mode)
{
    const bool dark = mode == 1 || (mode == 0 && juce::Desktop::getInstance().isDarkModeActive()) || mode < 0 || mode > 2;
    if (dark)
    {
        bg = juce::Colour (0xff121214); panel = juce::Colour (0xff1c1d21); text = juce::Colour (0xffe8e8e8); dim = juce::Colour (0xff8a8d96);
        green = juce::Colour (0xff3ddc84); amber = juce::Colour (0xffffb020); red = juce::Colour (0xffff4d4d); magenta = juce::Colour (0xffd45cff);
        cyan = juce::Colour (0xff3ec7ff); accent = juce::Colour (0xffff7a1a);
    }
    else
    {
        bg = juce::Colour (0xfff1f1f3); panel = juce::Colour (0xffe1e2e7); text = juce::Colour (0xff1b1c20); dim = juce::Colour (0xff626672);
        green = juce::Colour (0xff17a050); amber = juce::Colour (0xffd98200); red = juce::Colour (0xffd92b2b); magenta = juce::Colour (0xff9a2fc8);
        cyan = juce::Colour (0xff1b86bd); accent = juce::Colour (0xffe0620a);
    }
    if (auto* v4 = dynamic_cast<juce::LookAndFeel_V4*> (&juce::LookAndFeel::getDefaultLookAndFeel()))
        v4->setColourScheme (dark ? juce::LookAndFeel_V4::getDarkColourScheme() : juce::LookAndFeel_V4::getLightColourScheme());
    if (auto* v4 = dynamic_cast<juce::LookAndFeel_V4*> (&juce::LookAndFeel::getDefaultLookAndFeel()))
    {
        v4->setColour (juce::Slider::trackColourId, accent);
        v4->setColour (juce::Slider::thumbColourId, dark ? juce::Colour (0xffd0d0d8) : juce::Colour (0xff4a4d55));
        v4->setColour (juce::Slider::backgroundColourId, dark ? juce::Colour (0xff4a4a52) : juce::Colour (0xffb7bdc7));
    }
}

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

juce::String bpmText (double bpm)
{
    auto s = juce::String (bpm, 2);
    return s.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
}

const juce::String rowDragPrefix = "shedlive-row:";
} // namespace

//==============================================================================
// AppMidiSink
//==============================================================================
AppMidiSink::AppMidiSink()
{
    for (auto& b : scratch)
        b.ensureSize (4096);
}

juce::MidiOutput* AppMidiSink::find (const juce::String& name) const
{
    if (name.isEmpty()) return nullptr;
    auto it = outputs.find (name);
    return it != outputs.end() ? it->second.get() : nullptr;
}

void AppMidiSink::ensureOpen (const juce::StringArray& names)
{
    for (auto& n : names)
    {
        if (n.isEmpty()) continue;
        {
            juce::SpinLock::ScopedLockType sl (lock);
            if (outputs.count (n) > 0) continue;
        }
        for (auto& d : juce::MidiOutput::getAvailableDevices())
            if (d.name == n)
                if (auto o = juce::MidiOutput::openDevice (d.identifier))
                {
                    o->startBackgroundThread();
                    juce::SpinLock::ScopedLockType sl (lock);
                    outputs[n] = std::move (o);
                }
    }
}

void AppMidiSink::setMainOutput (const juce::String& name)
{
    ensureOpen ({ name });
    juce::SpinLock::ScopedLockType sl (lock);
    mainName = name;
}

void AppMidiSink::setClockOutput (const juce::String& name)
{
    ensureOpen ({ name });
    juce::SpinLock::ScopedLockType sl (lock);
    clockName = name;
}

void AppMidiSink::setDefaultRoutes (const std::array<juce::String, 16>& r)
{
    juce::StringArray names;
    for (auto& n : r) names.add (n);
    ensureOpen (names);
    juce::SpinLock::ScopedLockType sl (lock);
    defaultRoutes = r;
}

void AppMidiSink::sendBlock (const juce::MidiBuffer& events, int, double sampleRate,
                             const std::array<juce::String, 16>* routes)
{
    juce::SpinLock::ScopedTryLockType tl (lock);
    if (! tl.isLocked())
        return;

    std::array<juce::MidiOutput*, 8> dest {};
    size_t used = 0;
    for (auto& b : scratch) b.clear();

    for (const auto m : events)
    {
        const auto& msg = m.getMessage();
        const int ch = msg.getChannel();
        juce::MidiOutput* out = nullptr;
        if (msg.isMidiClock() || msg.isMidiStart() || msg.isMidiStop() || msg.isMidiContinue())
            out = find (clockName);
        else if (ch >= 1 && ch <= 16)
        {
            if (routes != nullptr) out = find ((*routes)[(size_t) ch - 1]);
            if (out == nullptr)    out = find (defaultRoutes[(size_t) ch - 1]);
        }
        if (out == nullptr) out = find (mainName);
        if (out == nullptr) continue;

        size_t i = 0;
        while (i < used && dest[i] != out) ++i;
        if (i == used)
        {
            if (used == dest.size()) continue;
            dest[used++] = out;
        }
        scratch[i].addEvent (m.getMessage(), m.samplePosition);
    }

    const double when = juce::Time::getMillisecondCounterHiRes() + latencyMs.load();
    for (size_t i = 0; i < used; ++i)
        dest[i]->sendBlockOfMessages (scratch[i], when, sampleRate);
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
        case Action::NextSection: return "Jump to next section";
        case Action::PrevSection: return "Jump to previous section";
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
// The big status display. Double-click the song name, the BPM or the time signature to edit them.
//==============================================================================
class ShowDisplay : public juce::Component
{
public:
    ShowController::Status status;
    juce::StringArray problems;
    std::function<void (int field)> onEditField;   // 0 name, 1 bpm, 2 time sig
    std::function<void (int section)> onJump;       // click a section chip while playing

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown() || ! onJump) return;
        for (size_t i = 0; i < chipAreas.size(); ++i)
            if (chipAreas[i].contains (e.getPosition().toFloat()))
                onJump ((int) i);
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! onEditField) return;
        const auto p = e.getPosition().toFloat();
        if (nameArea.contains (p))  onEditField (0);
        else if (bpmArea.contains (p)) onEditField (1);
        else if (sigArea.contains (p)) onEditField (2);
    }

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
            case P::Empty:    phaseText = s.hasSet ? "EMPTY SET" : "NO SET"; break;
            case P::EndOfSet: break;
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
        nameArea = area.removeFromTop (juce::jlimit (36.0f, 72.0f, getHeight() * 0.13f));
        juce::String title = s.songName;
        if (s.phase == P::EndOfSet) title = "End of set";
        const bool emptyMsg = s.phase == P::Empty;
        if (emptyMsg) title = s.hasSet ? "Add songs with + Song or Import Song" : "Open or make a set to start";
        // shrink the font to fit instead of squashing the glyphs sideways
        float titleH = emptyMsg ? juce::jmin (26.0f, nameArea.getHeight() * 0.6f) : juce::jlimit (28.0f, 64.0f, getHeight() * 0.11f);
        if (emptyMsg) g.setColour (dim);
        for (; titleH > 14.0f; titleH -= 2.0f)
            if (juce::GlyphArrangement::getStringWidth (juce::Font (font (titleH, ! emptyMsg)), title) <= nameArea.getWidth())
                break;
        g.setFont (font (titleH, ! emptyMsg));
        g.drawText (title, nameArea.toNearestInt(), juce::Justification::centredLeft, true);

        // ---- bar.beat, with the countdown ring on the right ----
        auto big = area.removeFromTop (juce::jlimit (60.0f, 150.0f, getHeight() * 0.27f));
        if (s.ringTotalSec > 0 && s.phase != P::Empty && s.phase != P::EndOfSet)
        {
            auto ring = big.removeFromRight (big.getHeight()).reduced (6.0f);
            const float frac = (float) juce::jlimit (0.0, 1.0, s.ringRemainingSec / s.ringTotalSec);
            const auto col = s.ringRemainingSec <= s.alertSec ? red : s.ringRemainingSec <= s.warnSec ? amber : green;
            const float th = ring.getWidth() * 0.11f;
            juce::Path bgArc, arc;
            bgArc.addCentredArc (ring.getCentreX(), ring.getCentreY(), ring.getWidth() / 2 - th / 2, ring.getHeight() / 2 - th / 2,
                                 0.0f, 0.0f, juce::MathConstants<float>::twoPi, true);
            g.setColour (juce::Colours::white.withAlpha (0.08f));
            g.strokePath (bgArc, juce::PathStrokeType (th));
            if (frac > 0.0f)
            {
                arc.addCentredArc (ring.getCentreX(), ring.getCentreY(), ring.getWidth() / 2 - th / 2, ring.getHeight() / 2 - th / 2,
                                   0.0f, 0.0f, juce::MathConstants<float>::twoPi * frac, true);
                g.setColour (col);
                g.strokePath (arc, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
            g.setColour (s.ringRemainingSec <= s.warnSec ? col : text);
            g.setFont (mono (ring.getHeight() * 0.24f));
            g.drawText (fmtTime (s.ringRemainingSec), ring, juce::Justification::centred);
            big.removeFromRight (10.0f);
        }
        juce::String bb;
        if (s.phase == P::CountIn)
            bb = "IN " + juce::String (s.barBeat.beat);
        else if (s.phase == P::Cued || s.phase == P::Gap || s.phase == P::Playing || s.phase == P::Vamping)
            bb = juce::String (juce::jmax (1, s.barBeat.bar)) + "." + juce::String (s.barBeat.beat);
        g.setColour (s.phase == P::CountIn ? amber : text);
        g.setFont (mono (big.getHeight() * 0.9f));
        g.drawText (bb, big, juce::Justification::centredLeft);

        // ---- tempo / sig / section ----
        auto row = area.removeFromTop (34.0f);
        g.setFont (font (24.0f, true));
        g.setColour (accent);
        const bool showTempo = s.phase != P::Empty && s.phase != P::EndOfSet;
        const juce::String bpmStr = showTempo ? bpmText (s.barBeat.bpm) + " BPM" : juce::String();
        const juce::String sigStr = showTempo ? juce::String (s.barBeat.num) + "/" + juce::String (s.barBeat.den) : juce::String();
        const float bw = juce::GlyphArrangement::getStringWidth (juce::Font (font (24.0f, true)), bpmStr) + 24.0f;
        bpmArea = row.removeFromLeft (bw);
        g.drawText (bpmStr, bpmArea, juce::Justification::centredLeft);
        sigArea = row.removeFromLeft (80.0f);
        g.drawText (sigStr, sigArea, juce::Justification::centredLeft);
        g.setColour (text);
        g.drawText (s.section, row, juce::Justification::centredRight);

        // ---- sections: click one while playing to jump there on the next bar ----
        chipAreas.clear();
        if (! s.sections.isEmpty() && showTempo)
        {
            area.removeFromTop (6.0f);
            auto chips = area.removeFromTop (30.0f);
            g.setFont (font (15.0f, true));
            for (int i = 0; i < s.sections.size(); ++i)
            {
                const float w = juce::GlyphArrangement::getStringWidth (juce::Font (font (15.0f, true)), s.sections[i]) + 22.0f;
                if (w > chips.getWidth()) break;
                auto chip = chips.removeFromLeft (w).reduced (0, 2);
                chips.removeFromLeft (6.0f);
                const bool cur = i == s.sectionIndex, pending = i == s.pendingJumpIndex;
                g.setColour (pending ? cyan : cur ? accent : juce::Colours::white.withAlpha (0.08f));
                g.fillRoundedRectangle (chip, 6.0f);
                g.setColour (pending || cur ? juce::Colours::black : text);
                g.drawText (s.sections[i], chip, juce::Justification::centred);
                chipAreas.push_back (chip);
            }
        }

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
        if (showTempo)
        {
            g.drawText (fmtTime (juce::jmax (0.0, s.positionSec)) + " / " + fmtTime (s.lengthSec), times, juce::Justification::centredLeft);
            g.drawText ("-" + fmtTime (juce::jmax (0.0, s.lengthSec - juce::jmax (0.0, s.positionSec))) + "   ends: "
                            + endModeToString (s.endMode).toUpperCase(),
                        times, juce::Justification::centredRight);
        }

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

        // ---- hint + problems ----
        if (s.phase == P::Cued)
        {
            g.setFont (font (13.0f));
            g.setColour (dim.withAlpha (0.7f));
            g.drawText ("double-click the name, BPM or time signature to change it",
                        area.removeFromTop (20.0f), juce::Justification::centredLeft);
        }
        if (! problems.isEmpty())
        {
            g.setFont (font (14.0f));
            g.setColour (amber);
            auto pr = area.removeFromBottom (juce::jmin (area.getHeight(), 18.0f * (float) problems.size()));
            for (int i = 0; i < problems.size(); ++i)
                g.drawText (problems[i], pr.removeFromTop (18.0f), juce::Justification::centredLeft);
        }
    }

private:
    juce::Rectangle<float> nameArea, bpmArea, sigArea;
    std::vector<juce::Rectangle<float>> chipAreas;
};

//==============================================================================
// Settings pages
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
        info.setText ("The playback controller is whatever runs the show: a foot controller, pads, a keyboard. "
                      "Hit Learn next to an action, then press the button on the controller.\n"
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
        info.setBounds (r.removeFromTop (70));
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
        : selector (o.getDeviceManager(), 0, 0, 2, 64, true, false, false, false)
    {
        addAndMakeVisible (selector);
    }
    void resized() override { selector.setBounds (getLocalBounds().reduced (8)); }

private:
    juce::AudioDeviceSelectorComponent selector;
};

class MidiOutPage : public juce::Component
{
public:
    explicit MidiOutPage (LiveComponent& o) : owner (o)
    {
        names = LiveComponent::midiOutputNames();
        info.setText ("Main MIDI out gets anything a channel isn't routed for. Route channels to their own devices below "
                      "(Kemper on 1, switcher on 2, lights on 10...). A song can override any channel in its editor.",
                      juce::dontSendNotification);
        info.setJustificationType (juce::Justification::topLeft);
        addAndMakeVisible (info);
        mainLabel.setText ("Main MIDI out", juce::dontSendNotification);
        addAndMakeVisible (mainLabel);
        fill (mainBox, owner.getMidiSink().getMainOutput(), "(none)");
        mainBox.onChange = [this] { apply(); };
        addAndMakeVisible (mainBox);

        clockLabel.setText ("MIDI clock", juce::dontSendNotification);
        addAndMakeVisible (clockLabel);
        clockMode.addItemList ({ "Off", "While playing", "Always" }, 1);
        clockMode.setSelectedId (owner.getSettings().getIntValue ("midiClockMode", 1) + 1, juce::dontSendNotification);
        clockMode.onChange = [this] { apply(); };
        addAndMakeVisible (clockMode);
        fill (clockOut, owner.getMidiSink().getClockOutput(), "(main out)");
        clockOut.onChange = [this] { apply(); };
        addAndMakeVisible (clockOut);

        const auto& routes = owner.getMidiSink().getDefaultRoutes();
        for (int ch = 0; ch < 16; ++ch)
        {
            auto* l = labels.add (new juce::Label ({}, "Ch " + juce::String (ch + 1)));
            addAndMakeVisible (l);
            auto* b = boxes.add (new juce::ComboBox());
            fill (*b, routes[(size_t) ch], "(main out)");
            b->onChange = [this] { apply(); };
            addAndMakeVisible (b);
        }
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        info.setBounds (r.removeFromTop (54));
        auto m = r.removeFromTop (32);
        mainLabel.setBounds (m.removeFromLeft (120));
        mainBox.setBounds (m.removeFromLeft (300).reduced (0, 2));
        auto c = r.removeFromTop (32);
        clockLabel.setBounds (c.removeFromLeft (120));
        clockMode.setBounds (c.removeFromLeft (140).reduced (0, 2));
        c.removeFromLeft (8);
        clockOut.setBounds (c.removeFromLeft (220).reduced (0, 2));
        r.removeFromTop (10);
        const int colW = r.getWidth() / 2;
        for (int ch = 0; ch < 16; ++ch)
        {
            const int col = ch / 8, rowI = ch % 8;
            juce::Rectangle<int> cell (r.getX() + col * colW, r.getY() + rowI * 32, colW - 10, 30);
            labels[ch]->setBounds (cell.removeFromLeft (50));
            boxes[ch]->setBounds (cell.reduced (0, 2));
        }
    }

private:
    void fill (juce::ComboBox& b, const juce::String& current, const juce::String& noneText)
    {
        b.addItem (noneText, 1);
        int sel = 1;
        for (int i = 0; i < names.size(); ++i)
        {
            b.addItem (names[i], i + 2);
            if (names[i] == current) sel = i + 2;
        }
        if (current.isNotEmpty() && sel == 1)
        {
            b.addItem (current + " (not connected)", 999);
            sel = 999;
        }
        b.setSelectedId (sel, juce::dontSendNotification);
    }
    juce::String read (const juce::ComboBox& b) const
    {
        const int id = b.getSelectedId();
        if (id >= 2 && id < 999) return names[id - 2];
        if (id == 999) return b.getText().upToLastOccurrenceOf (" (not connected)", false, false);
        return {};
    }
    void apply()
    {
        auto& s = owner.getSettings();
        s.setValue ("midiMain", read (mainBox));
        s.setValue ("midiClockMode", clockMode.getSelectedId() - 1);
        s.setValue ("midiClockOut", read (clockOut));
        for (int ch = 0; ch < 16; ++ch)
            s.setValue ("midiRoute" + juce::String (ch + 1), read (*boxes[ch]));
        owner.midiSettingsChanged();
    }

    LiveComponent& owner;
    juce::StringArray names;
    juce::Label info, mainLabel, clockLabel;
    juce::ComboBox mainBox, clockMode, clockOut;
    juce::OwnedArray<juce::Label> labels;
    juce::OwnedArray<juce::ComboBox> boxes;
};

class DefaultsPage : public juce::Component
{
public:
    explicit DefaultsPage (LiveComponent& o) : owner (o)
    {
        auto& s = owner.getSettings();
        info.setText ("Songs use these unless their own editor says otherwise. Outputs are 1-based, like the mixer: "
                      "\"17\" or \"17-18\".", juce::dontSendNotification);
        info.setJustificationType (juce::Justification::topLeft);
        addAndMakeVisible (info);
        for (auto* l : { &clickLabel, &cueLabel, &libLabel }) addAndMakeVisible (l);
        clickLabel.setText ("Click output", juce::dontSendNotification);
        cueLabel.setText ("Cue output", juce::dontSendNotification);
        libLabel.setText ("Song library", juce::dontSendNotification);
        SongEditor::fillOutBox (clickOut, s.getValue ("defaultClickOut", "17"), "none");
        SongEditor::fillOutBox (cueOut, s.getValue ("defaultCueOut", ""), "same as click");
        clickOut.onChange = cueOut.onChange = [this]
        {
            owner.getSettings().setValue ("defaultClickOut", clickOut.getText().trim());
            owner.getSettings().setValue ("defaultCueOut", cueOut.getText().trim());
            owner.defaultsChanged();
        };
        addAndMakeVisible (clickOut);
        addAndMakeVisible (cueOut);

        // click level for every song (added to each song's own level), and the default secondary click
        levelLabel.setText ("Click level (all songs)", juce::dontSendNotification);
        sec2Label.setText ("Secondary click (songs that don't set one)", juce::dontSendNotification);
        for (auto* l : { &levelLabel, &sec2Label }) addAndMakeVisible (l);
        SongEditor::fillOutBox (sec2Out, s.getValue ("sec2Out", ""), "same as main");
        sec2Pattern.addItemList ({ "Auto", "1 per beat", "2 per beat", "3 per beat", "4 per beat" }, 1);
        sec2Pattern.setSelectedId (juce::jlimit (0, 4, s.getIntValue ("sec2Subdiv", 2)) + 1, juce::dontSendNotification);
        sec2.setToggleState (s.getBoolValue ("sec2", false), juce::dontSendNotification);
        auto setupFader = [this] (juce::Slider& f, juce::TextEditor& box, const juce::String& key, const juce::String& def, double lo, double hi)
        {
            f.setRange (lo, hi, 0.1);
            f.setDoubleClickReturnValue (true, 0.0);
            f.setValue (owner.getSettings().getValue (key, def).getDoubleValue(), juce::dontSendNotification);
            box.setText (juce::String (f.getValue(), 1), juce::dontSendNotification);
            f.onValueChange = [&f, &box, this, key] { box.setText (juce::String (f.getValue(), 1), juce::dontSendNotification);
                                                       owner.getSettings().setValue (key, f.getValue()); owner.defaultsChanged(); };
            box.onReturnKey = box.onFocusLost = [&f, &box] { f.setValue (juce::jlimit (f.getMinimum(), f.getMaximum(), box.getText().getDoubleValue())); };
            addAndMakeVisible (f);
            addAndMakeVisible (box);
        };
        setupFader (levelFader, levelBox, "clickTrimDb", "0", -6.0, 6.0);
        setupFader (sec2Fader, sec2Box, "sec2Db", "-12", -30.0, 6.0);
        auto saveSec2 = [this]
        {
            auto& st = owner.getSettings();
            st.setValue ("sec2", sec2.getToggleState());
            st.setValue ("sec2Out", sec2Out.getText().trim());
            st.setValue ("sec2Subdiv", sec2Pattern.getSelectedId() - 1);
            owner.defaultsChanged();
        };
        sec2.onClick = saveSec2;
        sec2Out.onChange = saveSec2;
        sec2Pattern.onChange = saveSec2;
        for (auto* c : std::initializer_list<juce::Component*> { &sec2, &sec2Out, &sec2Pattern }) addAndMakeVisible (c);

        countLabel.setText ("Count-in", juce::dontSendNotification);
        addAndMakeVisible (countLabel);
        for (int i = 0; i <= 8; ++i) countIn.addItem (juce::String (i) + (i == 1 ? " bar" : " bars"), i + 1);
        countIn.setSelectedId (s.getIntValue ("defaultCountIn", 1) + 1, juce::dontSendNotification);
        addAndMakeVisible (countIn);
        ringLabel.setText ("Countdown ring: yellow / red at (s)", juce::dontSendNotification);
        addAndMakeVisible (ringLabel);
        warn.setText (s.getValue ("warnSec", "30"), juce::dontSendNotification);
        alert.setText (s.getValue ("alertSec", "10"), juce::dontSendNotification);
        addAndMakeVisible (warn);
        addAndMakeVisible (alert);
        ram.setToggleState (s.getBoolValue ("ramPreload", true), juce::dontSendNotification);
        addAndMakeVisible (ram);
        auto save = [this]
        {
            auto& st = owner.getSettings();
            st.setValue ("defaultCountIn", countIn.getSelectedId() - 1);
            st.setValue ("warnSec", warn.getText().trim());
            st.setValue ("alertSec", alert.getText().trim());
            st.setValue ("ramPreload", ram.getToggleState());
            owner.defaultsChanged();
        };
        countIn.onChange = save;
        warn.onTextChange = alert.onTextChange = save;
        ram.onClick = save;
        libPath.setText (owner.getLibraryDir().getFullPathName(), juce::dontSendNotification);
        libPath.setColour (juce::Label::textColourId, dim);
        addAndMakeVisible (libPath);
        addAndMakeVisible (libBtn);
        themeLabel.setText ("Appearance", juce::dontSendNotification);
        themeBox.addItemList ({ "Follow system", "Dark", "Light" }, 1);
        themeBox.setSelectedId (owner.getSettings().getIntValue ("theme", 1) + 1, juce::dontSendNotification);
        themeBox.onChange = [this] { owner.setTheme (themeBox.getSelectedId() - 1); };
        addAndMakeVisible (themeLabel);
        addAndMakeVisible (themeBox);
        libBtn.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Song library folder", owner.getLibraryDir());
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      if (! fc.getResult().isDirectory()) return;
                                      owner.setLibraryDir (fc.getResult());
                                      libPath.setText (fc.getResult().getFullPathName(), juce::dontSendNotification);
                                  });
        };
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        info.setBounds (r.removeFromTop (44));
        auto a = r.removeFromTop (34);
        clickLabel.setBounds (a.removeFromLeft (120)); clickOut.setBounds (a.removeFromLeft (100).reduced (0, 3));
        auto lv = r.removeFromTop (34);
        levelLabel.setBounds (lv.removeFromLeft (160)); levelFader.setBounds (lv.removeFromLeft (180).reduced (0, 3));
        levelBox.setBounds (lv.removeFromLeft (56).reduced (0, 3));
        auto b = r.removeFromTop (34);
        cueLabel.setBounds (b.removeFromLeft (120)); cueOut.setBounds (b.removeFromLeft (100).reduced (0, 3));
        sec2Label.setBounds (r.removeFromTop (24));
        auto s2 = r.removeFromTop (34);
        sec2.setBounds (s2.removeFromLeft (60)); sec2Out.setBounds (s2.removeFromLeft (100).reduced (0, 3)); s2.removeFromLeft (6);
        sec2Fader.setBounds (s2.removeFromLeft (150).reduced (0, 3)); sec2Box.setBounds (s2.removeFromLeft (56).reduced (0, 3)); s2.removeFromLeft (6);
        sec2Pattern.setBounds (s2.removeFromLeft (120).reduced (0, 3));
        auto ci = r.removeFromTop (34);
        countLabel.setBounds (ci.removeFromLeft (120)); countIn.setBounds (ci.removeFromLeft (120).reduced (0, 3));
        auto rr = r.removeFromTop (34);
        ringLabel.setBounds (rr.removeFromLeft (240)); warn.setBounds (rr.removeFromLeft (50).reduced (0, 3));
        rr.removeFromLeft (6); alert.setBounds (rr.removeFromLeft (50).reduced (0, 3));
        ram.setBounds (r.removeFromTop (34));
        r.removeFromTop (12);
        auto c = r.removeFromTop (34);
        libLabel.setBounds (c.removeFromLeft (120)); libBtn.setBounds (c.removeFromLeft (100).reduced (0, 3));
        libPath.setBounds (r.removeFromTop (30));
        auto th = r.removeFromTop (34);
        themeLabel.setBounds (th.removeFromLeft (120)); themeBox.setBounds (th.removeFromLeft (160).reduced (0, 3));
    }

private:
    LiveComponent& owner;
    juce::Label info, clickLabel, cueLabel, libLabel, libPath, countLabel, ringLabel, themeLabel;
    juce::ComboBox themeBox;
    juce::ComboBox clickOut, cueOut, sec2Out, sec2Pattern;
    juce::TextEditor warn, alert, levelBox, sec2Box;
    juce::Slider levelFader { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox },
                 sec2Fader { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::ToggleButton sec2 { "On" };
    juce::Label levelLabel, sec2Label;
    juce::ComboBox countIn;
    juce::ToggleButton ram { "Load songs into RAM (instant starts, gapless jumps, no disk hiccups; uses more memory)" };
    juce::TextButton libBtn { "Choose..." };
    std::unique_ptr<juce::FileChooser> chooser;
};

class SettingsPanel : public juce::TabbedComponent
{
public:
    explicit SettingsPanel (LiveComponent& o) : juce::TabbedComponent (juce::TabbedButtonBar::TabsAtTop)
    {
        addTab ("Audio", panel, new AudioPage (o), true);
        addTab ("MIDI out", panel, new MidiOutPage (o), true);
        addTab ("Playback controller", panel, new ControllerPage (o), true);
        addTab ("Defaults", panel, new DefaultsPage (o), true);
        setSize (700, 720);
    }
};

//==============================================================================
// LiveComponent
//==============================================================================
juce::StringArray LiveComponent::midiOutputNames()
{
    juce::StringArray n;
    for (auto& d : juce::MidiOutput::getAvailableDevices())
        n.add (d.name);
    return n;
}

LoadDefaults LiveComponent::readDefaults()
{
    auto& s = getSettings();
    LoadDefaults d;
    d.clickOuts = outsFromString (s.getValue ("defaultClickOut", "17"));
    d.cueOuts = outsFromString (s.getValue ("defaultCueOut", ""));
    d.countInBars = juce::jlimit (0, 8, s.getIntValue ("defaultCountIn", 1));
    d.ramPreload = s.getBoolValue ("ramPreload", true);
    d.warnSec = s.getValue ("warnSec", "30").getDoubleValue();
    d.alertSec = s.getValue ("alertSec", "10").getDoubleValue();
    d.clickTrimDb = (float) juce::jlimit (-6.0, 6.0, s.getValue ("clickTrimDb", "0").getDoubleValue());
    d.secondary = s.getBoolValue ("sec2", false);
    d.outs2 = outsFromString (s.getValue ("sec2Out", ""));
    d.gainDb2 = (float) s.getValue ("sec2Db", "-12").getDoubleValue();
    d.subdiv2 = juce::jlimit (0, 4, s.getIntValue ("sec2Subdiv", 2));
    d.hz2 = 800.0f;
    if (auto* dev = deviceManager.getCurrentAudioDevice())
        d.numOutputs = dev->getActiveOutputChannels().getHighestBit() + 1;
    return d;
}

LiveComponent::LiveComponent()
{
    juce::PropertiesFile::Options opts;
    opts.applicationName = "ShedLive";
    opts.filenameSuffix = ".settings";
    opts.osxLibrarySubFolder = "Application Support";
    opts.folderName = "ShedLive";
    props.setStorageParameters (opts);
    auto& settings = getSettings();
    applyTheme (settings.getIntValue ("theme", 1));

    formats.registerBasicFormats();

    // audio: ask for up to 64 outs, restore the last device
    auto state = settings.getXmlValue ("audioState");
    deviceManager.initialise (0, 64, state.get(), true);
    deviceManager.addChangeListener (this);

    // MIDI in: listen to everything that's plugged in
    for (auto& d : juce::MidiInput::getAvailableDevices())
        deviceManager.setMidiInputDeviceEnabled (d.identifier, true);
    deviceManager.addMidiInputDeviceCallback ({}, this);

    // MIDI out (v0.1 stored a device identifier under "midiOut")
    auto mainOut = settings.getValue ("midiMain");
    if (mainOut.isEmpty() && settings.getValue ("midiOut").isNotEmpty())
        for (auto& d : juce::MidiOutput::getAvailableDevices())
            if (d.identifier == settings.getValue ("midiOut"))
                mainOut = d.name;
    midiSink.setMainOutput (mainOut);
    std::array<juce::String, 16> routes;
    for (int ch = 0; ch < 16; ++ch)
        routes[(size_t) ch] = settings.getValue ("midiRoute" + juce::String (ch + 1));
    midiSink.setDefaultRoutes (routes);
    midiSink.setClockOutput (settings.getValue ("midiClockOut"));
    engine.setMidiClockMode (settings.getIntValue ("midiClockMode", 1));
    engine.setMidiSink (&midiSink);

    for (int i = 0; i < (int) Action::Count; ++i)
        bindings[(size_t) i] = MidiBinding::fromString (settings.getValue ("bind" + juce::String (i)));

    show = std::make_unique<ShowController> (engine, formats);
    show->onChange = [this] { refreshList(); };
    show->setDefaults (readDefaults());

    // ---- UI ----
    display = std::make_unique<ShowDisplay>();
    display->onEditField = [this] (int f) { if (! locked) editCurrentField (f); };
    display->onJump = [this] (int i) { show->jumpToSection (i); };
    addAndMakeVisible (*display);

    for (auto* b : { &openSetBtn, &newSetBtn, &importBtn, &saveSetBtn, &settingsBtn, &lockBtn, &helpBtn,
                     &editBtn, &removeBtn, &addSongBtn, &addInterludeBtn,
                     &prevBtn, &stopBtn, &playBtn, &continueBtn, &nextBtn })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (*b);
    }
    openSetBtn.onClick = [this] { chooseOpenSet(); };
    newSetBtn.onClick = [this] { chooseNewSet(); };
    importBtn.onClick = [this] { chooseImportSong(); };
    saveSetBtn.onClick = [this] { saveSet(); };
    settingsBtn.onClick = [this] { showSettings(); };
    lockBtn.onClick = [this] { setLocked (! locked); };
    helpBtn.onClick = [this] { showManual(); };
    lockBtn.setClickingTogglesState (false);
    editBtn.onClick = [this] { editSong (show->getStatus().cursor); };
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

    dropHint.setText ("drag to reorder - drop song folders, stems or audio here - double-click to rename",
                      juce::dontSendNotification);
    dropHint.setColour (juce::Label::textColourId, dim.withAlpha (0.7f));
    dropHint.setFont (font (12.0f));
    addAndMakeVisible (dropHint);

    setList.setRowHeight (40);
    setList.setColour (juce::ListBox::backgroundColourId, panel);
    setList.setWantsKeyboardFocus (false);
    addAndMakeVisible (setList);

    endBox.addItemList ({ "Song default", "Stop", "Segue", "Gap", "Vamp" }, 1);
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
        saveSet (true);
    };
    addAndMakeVisible (endBox);
    addAndMakeVisible (endLabel);

    setWantsKeyboardFocus (true);
    setSize (1200, 760);

    deviceManager.addAudioCallback (this);
    changeListenerCallback (&deviceManager);

    setLocked (settings.getBoolValue ("locked", false));

    // straight back into the last set, so a box that boots into Shed Live is ready to go
    auto last = juce::File (settings.getValue ("lastSet"));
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
    juce::String midi = midiSink.getMainOutput().isNotEmpty() ? midiSink.getMainOutput() : juce::String ("none");
    if (auto* d = deviceManager.getCurrentAudioDevice())
        SongEditor::setOutputCount (d->getActiveOutputChannels().getHighestBit() + 1);
    if (auto* d = deviceManager.getCurrentAudioDevice())
        deviceLabel.setText (d->getTypeName() + ": " + d->getName() + "  |  " + juce::String (d->getActiveOutputChannels().countNumberOfSetBits())
                                 + " outs @ " + juce::String ((int) d->getCurrentSampleRate()) + " Hz  |  MIDI: " + midi,
                             juce::dontSendNotification);
    else
        deviceLabel.setText ("No audio device - open Settings", juce::dontSendNotification);

    if (auto xml = deviceManager.createStateXml())
        getSettings().setValue ("audioState", xml.get());
}

void LiveComponent::midiSettingsChanged()
{
    auto& s = getSettings();
    midiSink.setMainOutput (s.getValue ("midiMain"));
    std::array<juce::String, 16> routes;
    for (int ch = 0; ch < 16; ++ch)
        routes[(size_t) ch] = s.getValue ("midiRoute" + juce::String (ch + 1));
    midiSink.setDefaultRoutes (routes);
    midiSink.setClockOutput (s.getValue ("midiClockOut"));
    engine.setMidiClockMode (s.getIntValue ("midiClockMode", 1));
    changeListenerCallback (&deviceManager);
}

void LiveComponent::defaultsChanged()
{
    show->setDefaults (readDefaults());
    if (! engine.isPlaying())
        show->reloadAll();
}

juce::File LiveComponent::getLibraryDir() const
{
    auto p = const_cast<LiveComponent*> (this)->getSettings().getValue ("libraryDir");
    if (p.isNotEmpty() && juce::File::isAbsolutePath (p))
        return juce::File (p);
    // no library chosen yet: a "Songs" folder next to the open set
    auto set = show != nullptr ? show->getSet().file : juce::File();
    if (set != juce::File())
    {
        for (auto* n : { "Songs", "songs" })
            if (set.getSiblingFile (n).isDirectory())
                return set.getSiblingFile (n);
        return set.getSiblingFile ("Songs");
    }
    return {};
}

void LiveComponent::setLibraryDir (const juce::File& d)
{
    getSettings().setValue ("libraryDir", d.getFullPathName());
}

void LiveComponent::openRouteDevices()
{
    // make sure any device a loaded song routes to is open
    if (auto* d = show->getCurrentSongDef())
    {
        juce::StringArray names;
        for (auto& r : d->midiRoutes) names.add (r);
        midiSink.ensureOpen (names);
    }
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
                getSettings().setValue ("bind" + juce::String (i), juce::String());
            }
    bindings[(size_t) a] = b;
    getSettings().setValue ("bind" + juce::String ((int) a), b.type == MidiBinding::None ? juce::String() : b.toString());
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
        case Action::NextSection: show->nextSection(); break;
        case Action::PrevSection: show->previousSection(); break;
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
    if (k.getTextCharacter() == ']')                                   { trigger (Action::NextSection); return true; }
    if (k.getTextCharacter() == '[')                                   { trigger (Action::PrevSection); return true; }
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
    display->repaint();

    const bool playing = engine.isPlaying();
    for (auto* b : { &editBtn, &removeBtn, &addSongBtn, &addInterludeBtn, &openSetBtn, &newSetBtn,
                     &importBtn, &saveSetBtn, &settingsBtn })
        b->setEnabled (! playing && ! locked);
    prevBtn.setEnabled (! playing);
    nextBtn.setEnabled (! playing);
    endBox.setEnabled (! playing && ! locked);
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
void LiveComponent::setTheme (int mode)
{
    getSettings().setValue ("theme", mode);
    getSettings().saveIfNeeded();
    applyTheme (mode);
    if (auto* top = getTopLevelComponent())
    {
        if (auto* w = dynamic_cast<juce::DocumentWindow*> (top)) w->setBackgroundColour (bg);
        top->sendLookAndFeelChange();
        top->repaint();
    }
    repaint();
}

void LiveComponent::paint (juce::Graphics& g)
{
    g.fillAll (bg);
}

void LiveComponent::resized()
{
    auto r = getLocalBounds().reduced (8);

    auto bar = r.removeFromTop (34);
    for (auto* b : { &openSetBtn, &newSetBtn, &importBtn, &saveSetBtn, &settingsBtn })
        b->setBounds (bar.removeFromLeft (b == &importBtn ? 116 : 96).reduced (2, 0));
    bar.removeFromLeft (10);
    lockBtn.setBounds (bar.removeFromLeft (110).reduced (2, 0));
    helpBtn.setBounds (bar.removeFromLeft (70).reduced (2, 0));
    deviceLabel.setBounds (bar.reduced (6, 0));
    r.removeFromTop (8);

    auto transport = r.removeFromBottom (juce::jlimit (56, 90, getHeight() / 9));
    const int w = transport.getWidth() / 5;
    for (auto* b : { &prevBtn, &stopBtn, &playBtn, &continueBtn, &nextBtn })
        b->setBounds (transport.removeFromLeft (w).reduced (4, 0));
    r.removeFromBottom (8);

    auto left = r.removeFromLeft (juce::jlimit (260, 440, getWidth() / 3));
    r.removeFromLeft (8);

    auto edit2 = left.removeFromBottom (30);
    endLabel.setBounds (edit2.removeFromLeft (50));
    endBox.setBounds (edit2.reduced (2, 0));
    left.removeFromBottom (4);
    auto edit1 = left.removeFromBottom (30);
    const int ew = edit1.getWidth() / 4;
    for (auto* b : { &editBtn, &removeBtn, &addSongBtn, &addInterludeBtn })
        b->setBounds (edit1.removeFromLeft (ew).reduced (2, 0));
    left.removeFromBottom (2);
    dropHint.setBounds (left.removeFromBottom (18));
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
    if (dropIndicator == row)
    {
        g.setColour (cyan);
        g.fillRect (0, 0, w, 3);
    }
    if (dropIndicator == (int) items.size() && row == (int) items.size() - 1)
    {
        g.setColour (cyan);
        g.fillRect (0, h - 3, w, 3);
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

void LiveComponent::listBoxItemClicked (int row, const juce::MouseEvent& e)
{
    if (engine.isPlaying())
        return;
    show->select (row);

    if (e.mods.isPopupMenu() && ! locked)
    {
        juce::PopupMenu m;
        const bool isSong = row < getNumRows() && show->getSet().items[(size_t) row].type == SetItem::Type::Song;
        if (isSong) m.addItem (1, "Edit song...");
        m.addItem (2, "Rename...");
        m.addSeparator();
        m.addItem (3, "Remove from set");
        juce::Component::SafePointer<LiveComponent> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options(), [safe, row] (int r)
        {
            if (safe == nullptr) return;
            if (r == 1) safe->editSong (row);
            if (r == 2) safe->renameItem (row);
            if (r == 3) safe->removeItem();
        });
    }
}

void LiveComponent::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    if (! engine.isPlaying() && ! locked)
        renameItem (row);
}

juce::var LiveComponent::getDragSourceDescription (const juce::SparseSet<int>& rows)
{
    if (engine.isPlaying() || locked || rows.isEmpty())
        return {};
    return rowDragPrefix + juce::String (rows[0]);
}

int LiveComponent::insertionIndexAt (juce::Point<int> posInThis)
{
    auto p = setList.getLocalPoint (this, posInThis);
    const int idx = setList.getInsertionIndexForPosition (p.x, p.y);
    return idx < 0 ? getNumRows() : juce::jlimit (0, getNumRows(), idx);
}

bool LiveComponent::isInterestedInDragSource (const SourceDetails& d)
{
    return d.description.toString().startsWith (rowDragPrefix);
}

void LiveComponent::itemDropped (const SourceDetails& d)
{
    dropIndicator = -1;
    if (! canEdit()) return;
    const int from = d.description.toString().fromFirstOccurrenceOf (rowDragPrefix, false, false).getIntValue();
    int to = insertionIndexAt (d.localPosition);
    auto& items = show->getSet().items;
    if (from < 0 || from >= (int) items.size()) return;
    auto item = items[(size_t) from];
    items.erase (items.begin() + from);
    if (to > from) --to;
    to = juce::jlimit (0, (int) items.size(), to);
    items.insert (items.begin() + to, item);
    show->select (to);
    show->setEdited();
    saveSet (true);
}

void LiveComponent::itemDragMove (const SourceDetails& d)
{
    dropIndicator = insertionIndexAt (d.localPosition);
    setList.repaint();
}

void LiveComponent::itemDragExit (const SourceDetails&)
{
    dropIndicator = -1;
    setList.repaint();
}

void LiveComponent::fileDragMove (const juce::StringArray&, int x, int y)
{
    dropIndicator = insertionIndexAt ({ x, y });
    setList.repaint();
}

void LiveComponent::fileDragExit (const juce::StringArray&)
{
    dropIndicator = -1;
    setList.repaint();
}

bool LiveComponent::isInterestedInFileDrag (const juce::StringArray&)
{
    return ! engine.isPlaying() && ! locked;
}

void LiveComponent::filesDropped (const juce::StringArray& paths, int x, int y)
{
    dropIndicator = -1;
    setList.repaint();
    if (! canEdit()) return;
    int at = insertionIndexAt ({ x, y });

    juce::Array<juce::File> looseAudio;
    for (auto& p : paths)
    {
        juce::File f (p);
        if (f.hasFileExtension ("json") && ! f.isDirectory())
        {
            SetDef probe; juce::String err;
            if (probe.load (f, err) && ! probe.items.empty()) { openSet (f); return; }
        }
        if (f.isDirectory())
        {
            if (show->getSet().file == juce::File()) { addProblems ({ "Make or open a set first (New Set)" }); return; }
            if (SongDef::isSongFolder (f)) addSongFolderToSet (f, at++);
            else importSong (f, {}, at++);
        }
        else if (formats.findFormatForFileExtension (f.getFileExtension()) != nullptr)
            looseAudio.add (f);
    }

    if (looseAudio.isEmpty()) return;
    if (show->getSet().file == juce::File()) { addProblems ({ "Make or open a set first (New Set)" }); return; }
    if (looseAudio.size() == 1)
    {
        // one audio file: interlude or a full mix? ask
        auto f = looseAudio[0];
        juce::PopupMenu m;
        m.addItem (1, "Add " + f.getFileName() + " as an interlude (loops between songs)");
        m.addItem (2, "Import " + f.getFileName() + " as a song (full mix)");
        juce::Component::SafePointer<LiveComponent> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options(), [safe, f, at] (int r)
        {
            if (safe == nullptr) return;
            if (r == 1) safe->addInterludeToSet (f, at);
            if (r == 2) safe->importSong (f.getParentDirectory(), { f }, at);
        });
    }
    else
        importSong (looseAudio[0].getParentDirectory(), looseAudio, at);  // several files = the stems of one song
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
    openRouteDevices();
}

void LiveComponent::refreshEditControls()
{
    auto& items = show->getSet().items;
    const int c = show->getStatus().cursor;
    const bool song = c >= 0 && c < (int) items.size() && items[(size_t) c].type == SetItem::Type::Song;
    editBtn.setEnabled (song && ! engine.isPlaying());
    if (! song)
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

bool LiveComponent::canEdit (bool complain)
{
    if (locked)
    {
        if (complain) addProblems ({ "Show is locked - hit Unlock to edit" });
        return false;
    }
    if (engine.isPlaying())
    {
        if (complain) addProblems ({ "Stop playback to edit" });
        return false;
    }
    return true;
}

//==============================================================================
// Editing songs
//==============================================================================
void LiveComponent::askText (const juce::String& title, const juce::String& message, const juce::String& value,
                             std::function<void (juce::String)> onOk)
{
    auto* w = new juce::AlertWindow (title, message, juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("v", value);
    w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    if (auto* te = w->getTextEditor ("v"))
        te->setSelectAllWhenFocused (true);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([w, onOk] (int r)
    {
        if (r == 1 && onOk)
            onOk (w->getTextEditorContents ("v"));
    }), true);
}

bool LiveComponent::modifySongAt (int row, const std::function<bool (SongDef&)>& change)
{
    auto& set = show->getSet();
    if (row < 0 || row >= (int) set.items.size() || set.items[(size_t) row].type != SetItem::Type::Song)
        return false;
    SongDef d;
    juce::String err;
    if (! d.load (set.resolve (set.items[(size_t) row]), err)) { addProblems ({ err }); return false; }
    if (! change (d)) return false;
    if (! d.save (err)) { addProblems ({ err }); return false; }
    set.items[(size_t) row].displayName = d.name;
    show->setEdited();
    return true;
}

void LiveComponent::editCurrentField (int field)
{
    if (! canEdit()) return;
    const int row = show->getStatus().cursor;
    const auto* cur = show->getCurrentSongDef();
    if (cur == nullptr) return;

    if (field == 0)
    {
        renameItem (row);
        return;
    }

    const auto seg = cur->tempo.front();
    if (cur->tempo.size() > 1)
        addProblems ({ cur->name + " has tempo changes: this edits the first one. Use Edit Song for the rest." });

    if (field == 1)
    {
        askText ("Tempo", "BPM for " + cur->name + " (counted the way you feel it)", bpmText (seg.bpm),
                 [this, row] (juce::String v)
                 {
                     const double bpm = v.getDoubleValue();
                     if (bpm < 10 || bpm > 999) { addProblems ({ "That's not a tempo: " + v }); return; }
                     modifySongAt (row, [bpm] (SongDef& d) { d.tempo.front().bpm = bpm; return true; });
                 });
    }
    else
    {
        askText ("Time signature", "Time signature for " + cur->name + ", e.g. 4/4, 3/4, 6/8, 7/8",
                 juce::String (seg.num) + "/" + juce::String (seg.den),
                 [this, row] (juce::String v)
                 {
                     const int n = v.upToFirstOccurrenceOf ("/", false, false).getIntValue();
                     const int dd = v.fromFirstOccurrenceOf ("/", false, false).getIntValue();
                     if (n < 1 || n > 32 || (dd != 2 && dd != 4 && dd != 8 && dd != 16))
                     {
                         addProblems ({ "That's not a time signature: " + v });
                         return;
                     }
                     modifySongAt (row, [n, dd] (SongDef& d)
                     {
                         auto& t = d.tempo.front();
                         // keep the same speed of quarter notes when the beat unit changes
                         const double quarterBpm = t.bpm * pulseQuarters (t.pulse);
                         t.num = n; t.den = dd;
                         t.pulse = defaultPulseFor (n, dd);
                         t.bpm = std::round (quarterBpm / pulseQuarters (t.pulse) * 100.0) / 100.0;
                         return true;
                     });
                 });
    }
}

void LiveComponent::renameItem (int row)
{
    if (! canEdit()) return;
    auto& items = show->getSet().items;
    if (row < 0 || row >= (int) items.size()) return;
    const auto current = items[(size_t) row].displayName;
    const bool isSong = items[(size_t) row].type == SetItem::Type::Song;
    askText ("Rename", isSong ? "Song name (renames the song everywhere it's used)" : "Interlude name", current,
             [this, row, isSong] (juce::String v)
             {
                 v = v.trim();
                 if (v.isEmpty()) return;
                 if (isSong)
                     modifySongAt (row, [v] (SongDef& d) { d.name = v; return true; });
                 else
                 {
                     show->getSet().items[(size_t) row].displayName = v;
                     show->setEdited();
                 }
                 saveSet (true);
             });
}

void LiveComponent::editSong (int row)
{
    if (! canEdit()) return;
    auto& set = show->getSet();
    if (row < 0 || row >= (int) set.items.size() || set.items[(size_t) row].type != SetItem::Type::Song) return;
    SongDef d;
    juce::String err;
    if (! d.load (set.resolve (set.items[(size_t) row]), err)) { addProblems ({ err }); return; }

    auto* ed = new SongEditor (formats, d, false, midiOutputNames());
    juce::Component::SafePointer<LiveComponent> safe (this);
    ed->onSaved = [safe, row] (const SongDef& saved)
    {
        if (safe == nullptr) return;
        auto& items = safe->show->getSet().items;
        if (row < (int) items.size())
            items[(size_t) row].displayName = saved.name;
        safe->show->setEdited();
        safe->saveSet (true);
    };
    SongEditor::openWindow (ed, "Edit song - " + d.name);
}

void LiveComponent::importSong (const juce::File& folder, const juce::Array<juce::File>& onlyFiles, int insertAt)
{
    if (! canEdit()) return;
    SongDef d;
    if (onlyFiles.isEmpty())
        d = SongDef::fromWavFolder (folder, [this] (const juce::File& f)
        {
            std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (f));
            return r != nullptr ? (int) r->numChannels : 1;
        });
    else
    {
        d.folder = folder;
        d.name = onlyFiles.size() == 1 ? onlyFiles[0].getFileNameWithoutExtension() : folder.getFileName();
        int out = 0;
        for (auto& f : onlyFiles)
        {
            std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (f));
            const int ch = r != nullptr ? juce::jlimit (1, 2, (int) r->numChannels) : 1;
            StemDef s;
            s.name = f.getFileNameWithoutExtension().replaceCharacter ('_', ' ');
            s.file = f.getFullPathName();
            for (int c = 0; c < ch; ++c) s.outs.push_back (out++);
            d.stems.push_back (s);
        }
    }
    if (d.stems.empty())
    {
        addProblems ({ "No audio files (WAV, AIFF, FLAC) in " + folder.getFileName() });
        return;
    }

    auto* ed = new SongEditor (formats, d, true, midiOutputNames());
    juce::Component::SafePointer<LiveComponent> safe (this);
    ed->getLibraryDir = [safe] { return safe != nullptr ? safe->getLibraryDir() : juce::File(); };
    ed->onLibraryDirChosen = [safe] (const juce::File& dir) { if (safe != nullptr) safe->setLibraryDir (dir); };
    ed->onSaved = [safe, insertAt] (const SongDef& saved)
    {
        if (safe == nullptr) return;
        if (safe->show->getSet().file != juce::File())
            safe->addSongFolderToSet (saved.folder, insertAt);
        else
            safe->show->loadSongsAsSet ({ saved.folder }, saved.folder.getParentDirectory().getSiblingFile (saved.name + " (set).json"));
        safe->refreshList();
    };
    SongEditor::openWindow (ed, "Import song - " + folder.getFileName());
}

//==============================================================================
// File actions
//==============================================================================
void LiveComponent::openSet (const juce::File& f)
{
    juce::String err;
    if (show->loadSet (f, err))
    {
        getSettings().setValue ("lastSet", f.getFullPathName());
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
    chooser = std::make_unique<juce::FileChooser> ("Save the new set as... (put it in your show folder)", juce::File(), "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto f = fc.getResult();
                              if (f == juce::File()) return;
                              if (! f.hasFileExtension ("json")) f = f.withFileExtension ("json");
                              show->loadSongsAsSet ({}, f);
                              saveSet (true);
                              getSettings().setValue ("lastSet", f.getFullPathName());
                              refreshList();
                          });
}

void LiveComponent::chooseImportSong()
{
    if (! canEdit()) return;
    chooser = std::make_unique<juce::FileChooser> ("Import a song: pick its folder of stems (or a full mix)", juce::File(),
                                                   formats.getWildcardForAllFormats());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories
                              | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto f = fc.getResult();
                              const int at = juce::jlimit (0, getNumRows(), show->getStatus().cursor + 1);
                              if (f.isDirectory())
                              {
                                  if (SongDef::isSongFolder (f) && show->getSet().file != juce::File())
                                      addSongFolderToSet (f, at);
                                  else
                                      importSong (f, {}, at);
                              }
                              else if (f.existsAsFile())
                                  importSong (f.getParentDirectory(), { f }, at);
                          });
}

void LiveComponent::addSongFolderToSet (const juce::File& folder, int index)
{
    auto& set = show->getSet();
    SetItem it;
    it.path = relativePathForSet (folder, set.file);
    SongDef d; juce::String err;
    it.displayName = d.load (folder, err) ? d.name : folder.getFileName();
    index = juce::jlimit (0, (int) set.items.size(), index);
    set.items.insert (set.items.begin() + index, it);
    show->select (index);
    show->setEdited();
    saveSet (true);
}

void LiveComponent::addInterludeToSet (const juce::File& f, int index)
{
    auto& set = show->getSet();
    SetItem it;
    it.type = SetItem::Type::Interlude;
    it.path = relativePathForSet (f, set.file);
    it.displayName = f.getFileNameWithoutExtension();
    index = juce::jlimit (0, (int) set.items.size(), index);
    set.items.insert (set.items.begin() + index, it);
    show->setEdited();
    saveSet (true);
}

void LiveComponent::chooseAddSong()
{
    if (! canEdit()) return;
    if (show->getSet().file == juce::File())
    {
        addProblems ({ "Make or open a set first (New Set)" });
        return;
    }
    chooser = std::make_unique<juce::FileChooser> ("Add a song folder", getLibraryDir());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto d = fc.getResult();
                              if (! d.isDirectory()) return;
                              const int at = juce::jlimit (0, getNumRows(), show->getStatus().cursor + 1);
                              if (SongDef::isSongFolder (d))
                                  addSongFolderToSet (d, at);
                              else
                                  importSong (d, {}, at);   // not set up yet: go through the import editor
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
                              if (fc.getResult().existsAsFile())
                                  addInterludeToSet (fc.getResult(), show->getStatus().cursor + 1);
                          });
}

void LiveComponent::saveSet (bool quiet)
{
    auto& set = show->getSet();
    if (set.file == juce::File())
    {
        if (! quiet) chooseNewSet();
        return;
    }
    juce::String err;
    if (set.save (err))
    {
        getSettings().setValue ("lastSet", set.file.getFullPathName());
        if (! quiet) addProblems ({ "Saved " + set.file.getFileName() });
    }
    else
        addProblems ({ err });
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
    saveSet (true);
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

void LiveComponent::setLocked (bool l)
{
    locked = l;
    getSettings().setValue ("locked", l);
    lockBtn.setButtonText (l ? "Unlock" : "Lock");
    lockBtn.setColour (juce::TextButton::buttonColourId, l ? red.withMultipliedBrightness (0.55f)
                                                           : getLookAndFeel().findColour (juce::TextButton::buttonColourId));
    lockBtn.setTooltip (l ? "Show lock is on: playback works, editing is off" : "Lock the show: no editing, drag and drop or settings");
    dropHint.setText (l ? "SHOW LOCKED - playback only" : "drag to reorder - drop song folders, stems or audio here - double-click to rename",
                      juce::dontSendNotification);
    dropHint.setColour (juce::Label::textColourId, l ? red : dim.withAlpha (0.7f));
}

void LiveComponent::showManual()
{
    auto* ed = new juce::TextEditor();
    ed->setMultiLine (true);
    ed->setReadOnly (true);
    ed->setScrollbarsShown (true);
    ed->setFont (juce::FontOptions (16.0f));
    ed->setText ("Shed Live version " JUCE_APPLICATION_VERSION_STRING "\n\n" + juce::String::fromUTF8 (BinaryData::ShedLiveManual_md, BinaryData::ShedLiveManual_mdSize));
    ed->setColour (juce::TextEditor::backgroundColourId, panel);
    ed->setSize (820, 700);
    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (ed);
    o.dialogTitle = "Shed Live " JUCE_APPLICATION_VERSION_STRING " manual";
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
