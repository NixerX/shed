#include "Theme.h"
#include "ArrangeView.h"
#include "MidiIO.h"
#include "RegionsEditor.h"

using namespace juce;

static void noFocus (Component& c)
{
    c.setWantsKeyboardFocus (false);
    c.setMouseClickGrabsKeyboardFocus (false);
}

//==============================================================================
class TrackHeader : public Component
{
public:
    TrackHeader (ArrangeView& av, Engine& e, Track& tr) : view (av), engine (e), t (tr)
    {
        name.setText (t.name, dontSendNotification);
        name.setEditable (false, true, false);
        name.setFont (FontOptions (14.0f, Font::bold));
        name.onTextChange = [this] { t.name = name.getText(); };
        addAndMakeVisible (name);

        auto setupToggle = [this] (TextButton& b, const String& text, Colour on, bool& flag, const String& tip)
        {
            b.setButtonText (text);
            b.setClickingTogglesState (true);
            b.setToggleState (flag, dontSendNotification);
            b.setColour (TextButton::buttonOnColourId, on);
            b.setTooltip (tip);
            b.onClick = [this, &b, &flag] { flag = b.getToggleState(); engine.sendChangeMessage(); };
            noFocus (b);
            addAndMakeVisible (b);
        };
        setupToggle (muteB, "M", Colour (0xffd9534f), t.mute, "Mute");
        setupToggle (soloB, "S", Colour (0xffe0b020), t.solo, "Solo");
        setupToggle (armB, "R", Colour (0xffc0392b), t.armed, "Arm for recording");
        if (t.type == TrackType::Audio)
            setupToggle (monB, "I", Colour (0xff3a8fd9), t.monitor, "Input monitoring (through FX)");

        vol.setSliderStyle (Slider::LinearHorizontal);
        vol.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
        vol.setRange (-60.0, 12.0, 0.1);
        vol.setSkewFactorFromMidPoint (-12.0);
        vol.setValue (t.volumeDb, dontSendNotification);
        vol.setDoubleClickReturnValue (true, 0.0);
        vol.setPopupDisplayEnabled (true, true, nullptr);
        vol.setTextValueSuffix (" dB");
        vol.onValueChange = [this] { t.volumeDb = (float) vol.getValue(); };
        noFocus (vol);
        addAndMakeVisible (vol);

        pan.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
        pan.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
        pan.setRange (-1.0, 1.0, 0.01);
        pan.setValue (t.pan, dontSendNotification);
        pan.setDoubleClickReturnValue (true, 0.0);
        pan.setPopupDisplayEnabled (true, true, nullptr);
        pan.onValueChange = [this] { t.pan = (float) pan.getValue(); };
        noFocus (pan);
        addAndMakeVisible (pan);

        fx.onClick = [this] { showFxMenu(); };
        noFocus (fx);
        addAndMakeVisible (fx);

        if (t.type == TrackType::Audio)
        {
            input.setTooltip ("Recording input");
            input.addItem ("In 1+2", 1);
            int numIns = 2;
            if (auto* dev = engine.getDeviceManager().getCurrentAudioDevice())
                numIns = jmax (2, dev->getActiveInputChannels().countNumberOfSetBits());
            for (int i = 0; i < numIns; ++i)
                input.addItem ("In " + String (i + 1), i + 2);
            input.setSelectedId (t.inputChannel < 0 ? 1 : t.inputChannel + 2, dontSendNotification);
            input.onChange = [this] { t.inputChannel = input.getSelectedId() == 1 ? -1 : input.getSelectedId() - 2; };
            noFocus (input);
            addAndMakeVisible (input);
        }

        refresh();
    }

    void refresh()
    {
        int n = (int) t.plugins.size();
        if (t.type == TrackType::Midi && n > 0 && t.plugins[0].instance != nullptr)
            fx.setButtonText (t.plugins[0].instance->getName() + (n > 1 ? " +" + String (n - 1) : String()));
        else
            fx.setButtonText (n == 0 ? (t.type == TrackType::Midi ? "+ Instrument" : "FX") : "FX (" + String (n) + ")");
        muteB.setToggleState (t.mute, dontSendNotification);
        soloB.setToggleState (t.solo, dontSendNotification);
        armB.setToggleState (t.armed, dontSendNotification);
        monB.setToggleState (t.monitor, dontSendNotification);
        name.setText (t.name, dontSendNotification);
        repaint();
    }

    void updateMeter()
    {
        // follow changes made in the mixer
        if (! vol.isMouseButtonDown() && std::abs (vol.getValue() - t.volumeDb) > 0.05) vol.setValue (t.volumeDb, dontSendNotification);
        if (! pan.isMouseButtonDown() && std::abs (pan.getValue() - t.pan) > 0.005) pan.setValue (t.pan, dontSendNotification);
        if (muteB.getToggleState() != t.mute) muteB.setToggleState (t.mute, dontSendNotification);
        if (soloB.getToggleState() != t.solo) soloB.setToggleState (t.solo, dontSendNotification);
        const float l = t.peakL.exchange (0.0f), r = t.peakR.exchange (0.0f);
        meterL = jmax (l, meterL * 0.85f);
        meterR = jmax (r, meterR * 0.85f);
        repaint (getWidth() - 14, 0, 14, getHeight());
    }

    void paint (Graphics& g) override
    {
        const bool sel = view.getSelectedTrack() == engine.indexOf (&t);
        g.fillAll (sel ? shedtheme::headerSel() : shedtheme::header());
        g.setColour (t.colour);
        g.fillRect (0, 0, 5, getHeight());
        g.setColour (Colours::black.withAlpha (0.5f));
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

        g.setColour (shedtheme::dim());
        g.setFont (11.0f);
        g.drawText (t.type == TrackType::Audio ? "AUDIO" : "MIDI", 10, getHeight() - 22, 40, 14, Justification::left);

        // meters
        auto drawMeter = [&] (int x, float v)
        {
            const int h = getHeight() - 10;
            const float db = Decibels::gainToDecibels (v, -60.0f);
            const int fill = (int) jmap (db, -60.0f, 6.0f, 0.0f, (float) h);
            g.setColour (Colour (0xff1c1c20));
            g.fillRect (x, 5, 5, h);
            g.setColour (v > 1.0f ? Colours::red : (db > -6.0f ? Colours::yellow : Colour (0xff4cd964)));
            g.fillRect (x, 5 + h - fill, 5, fill);
        };
        drawMeter (getWidth() - 13, meterL);
        drawMeter (getWidth() - 7, meterR);
    }

    void resized() override
    {
        const int w = getWidth() - 18;
        name.setBounds (8, 4, w - 8 - 4 * 23, 20);
        int x = w - 4 * 23;
        for (auto* b : { &muteB, &soloB, &armB, &monB })
        {
            b->setBounds (x, 4, 21, 20);
            x += 23;
        }
        vol.setBounds (8, 32, w - 50, 22);
        pan.setBounds (w - 40, 23, 40, 40); // V4 rotary draws reduced by 10px
        fx.setBounds (52, 61, t.type == TrackType::Audio ? w - 52 - 84 : w - 52, 21);
        input.setBounds (w - 80, 61, 80, 21);
    }

    void mouseDown (const MouseEvent& e) override
    {
        view.selectTrack (engine.indexOf (&t));
        if (e.mods.isPopupMenu())
        {
            PopupMenu m;
            m.addItem (1, "Rename");
            m.addItem (3, t.type == TrackType::Audio ? "Shed Live output..." : "Shed Live MIDI channel and device...");
            if (t.type == TrackType::Midi) m.addItem (4, "Export track as MIDI file...", ! t.midiClips.isEmpty());
            if (t.type == TrackType::Midi)
                m.addItem (5, "Multiple outputs (one mixer channel per instrument output)", ! t.plugins.empty(), ! t.subOuts.isEmpty());
            m.addSeparator();
            m.addItem (2, "Delete track");
            m.showMenuAsync (PopupMenu::Options(), [safe = SafePointer<TrackHeader> (this)] (int r)
            {
                if (safe == nullptr) return;
                if (r == 1) safe->name.showEditor();
                if (r == 2 && safe->view.onDeleteTrack) safe->view.onDeleteTrack (safe->engine.indexOf (&safe->t));
                if (r == 3) safe->askLiveSetting();
                if (r == 5 && safe->view.onToggleMultiOut) safe->view.onToggleMultiOut (safe->t);
                if (r == 4)
                {
                    std::vector<const MidiClip*> clips (safe->t.midiClips.begin(), safe->t.midiClips.end());
                    safe->view.exportMidi (clips, 0.0, safe->t.name);
                }
            });
        }
    }

    // Per-track setting for Shed Live: the stem's output (audio) or the MIDI channel (MIDI)
    void askLiveSetting()
    {
        const bool audio = t.type == TrackType::Audio;
        auto* w = new AlertWindow (audio ? "Shed Live output" : "Shed Live MIDI channel",
                                   audio ? "Which Shed Live output should this track's stem go to? Examples: 3-4, 17.\nLeave empty for automatic (pairs in track order)."
                                         : "MIDI channel (1-16) for this track's notes when exporting to Shed Live.",
                                   MessageBoxIconType::NoIcon);
        w->addTextEditor ("v", audio ? t.liveOut : String (t.midiChannel), "");
        if (! audio)
        {
            StringArray devs { "Shed Live default (Settings > MIDI out)" };
            for (auto& d : MidiOutput::getAvailableDevices()) devs.add (d.name);
            if (t.liveMidiDevice.isNotEmpty() && ! devs.contains (t.liveMidiDevice)) devs.add (t.liveMidiDevice);
            w->addComboBox ("dev", devs, "MIDI device in Shed Live (this computer's devices; type-in names must match the show computer)");
            auto* cb = w->getComboBoxComponent ("dev");
            cb->setEditableText (true);
            if (t.liveMidiDevice.isEmpty()) cb->setSelectedItemIndex (0, dontSendNotification);
            else cb->setText (t.liveMidiDevice, dontSendNotification);
        }
        w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([safe = SafePointer<TrackHeader> (this), w] (int r)
        {
            if (r == 1 && safe != nullptr)
            {
                const auto v = w->getTextEditorContents ("v").trim();
                if (safe->t.type == TrackType::Audio) safe->t.liveOut = v;
                else
                {
                    safe->t.midiChannel = jlimit (1, 16, v.getIntValue());
                    auto* cb = w->getComboBoxComponent ("dev");
                    safe->t.liveMidiDevice = cb->getSelectedItemIndex() == 0 ? String() : cb->getText().trim();
                }
            }
            delete w;
        }), false);
    }

    void showFxMenu()
    {
        PopupMenu m;
        for (int i = 0; i < (int) t.plugins.size(); ++i)
        {
            auto& slot = t.plugins[(size_t) i];
            if (slot.instance == nullptr) continue;
            PopupMenu sub;
            sub.addItem (1000 + i * 10 + 1, "Show editor");
            sub.addItem (1000 + i * 10 + 2, "Bypass", true, slot.bypassed);
            sub.addItem (1000 + i * 10 + 3, "Remove");
            m.addSubMenu (String (i + 1) + ". " + slot.instance->getName(), sub);
        }
        if (! t.plugins.empty()) m.addSeparator();

        auto types = engine.getKnownPlugins().getTypes();
        if (t.type == TrackType::Audio)
        {
            Array<PluginDescription> effects;
            for (auto& d : types) if (! d.isInstrument) effects.add (d);
            types = effects;
        }

        PopupMenu add;
        KnownPluginList::addToMenu (add, types, KnownPluginList::sortByManufacturer);
        if (types.isEmpty())
            m.addItem (1, "No plugins found - use Options > Plugin Manager to scan", false, false);
        else
            m.addSubMenu (t.type == TrackType::Midi && t.plugins.empty() ? "Add instrument" : "Add plugin", add);

        m.showMenuAsync (PopupMenu::Options().withTargetComponent (fx),
                         [safe = SafePointer<TrackHeader> (this), types] (int r)
        {
            if (safe == nullptr || r == 0) return;
            safe->handleFxResult (r, types);
        });
    }

    void handleFxResult (int r, const Array<PluginDescription>& types)
    {
        if (r >= 1000 && r < 1000 + 10 * (int) t.plugins.size())
        {
            const int slot = (r - 1000) / 10, action = (r - 1000) % 10;
            if (action == 1 && view.onOpenPlugin) view.onOpenPlugin (t, slot);
            if (action == 2) { t.plugins[(size_t) slot].bypassed = ! t.plugins[(size_t) slot].bypassed; t.needNotesOff = true; }
            if (action == 3 && view.onRemovePlugin) view.onRemovePlugin (t, slot);
            refresh();
            return;
        }

        const int idx = KnownPluginList::getIndexChosenByMenu (types, r);
        if (idx < 0) return;

        String err;
        MouseCursor::showWaitCursor();
        auto* inst = engine.addPlugin (t, types.getReference (idx), err);
        MouseCursor::hideWaitCursor();
        if (inst == nullptr)
        {
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Plugin failed to load", err);
            return;
        }
        refresh();
        if (view.onOpenPlugin) view.onOpenPlugin (t, (int) t.plugins.size() - 1);
    }

    ArrangeView& view;
    Engine& engine;
    Track& t;
    Label name;
    TextButton muteB, soloB, armB, monB, fx;
    Slider vol, pan;
    ComboBox input;
    float meterL = 0.0f, meterR = 0.0f;
};

//==============================================================================
// The ruler: Songs (regions) / Markers / Tempo rows above the bar numbers.
//   Songs row:   drag on empty space to make a song, drag a song to move it, drag its edges to resize,
//                double-click to edit, right-click for rename / delete.
//   Markers row: double-click inside a song to add one, drag to move (whole bars, Shift = free),
//                right-click to rename, make vamp, delete.
//   Tempo row:   double-click inside a song to add a tempo / time-signature change on that bar,
//                right-click a change to edit or delete it.
//   Bars row:    click or drag to move the playhead.
class RulerBar : public Component
{
public:
    RulerBar (ArrangeView& av, Engine& e) : view (av), engine (e) {}

    static constexpr int songsBottom = 16, markersBottom = 32, tempoBottom = 46;
    enum Row { Songs, Markers, Tempo, Bars };
    static Row rowAt (int y) { return y < songsBottom ? Songs : y < markersBottom ? Markers : y < tempoBottom ? Tempo : Bars; }

    void paint (Graphics& g) override
    {
        g.fillAll (shedtheme::ruler());
        const auto line = shedtheme::text().withAlpha (0.12f);
        g.setColour (line);
        for (int y : { songsBottom, markersBottom, tempoBottom })
            g.drawHorizontalLine (y, 0.0f, (float) getWidth());

        // bar numbers
        const double ppb = view.pixelsPerBeat;
        int barStep = 1;
        while (barStep * 4 * ppb < 60.0) barStep *= 2;
        const int firstBar = (int) std::floor (view.scrollBeats / 4.0);
        g.setFont (11.0f);
        for (int bar = firstBar; ; ++bar)
        {
            const double x = view.beatToX (bar * 4.0);
            if (x > getWidth()) break;
            if (bar < 0) continue;
            if (bar % barStep == 0)
            {
                g.setColour (shedtheme::dim());
                g.drawVerticalLine ((int) x, (float) tempoBottom + 4, (float) getHeight());
                g.setColour (shedtheme::text());
                g.drawText (String (bar + 1), (int) x + 3, tempoBottom + 1, 40, 14, Justification::left);
            }
            else if (ppb * 4 > 8)
            {
                g.setColour (shedtheme::dim().withAlpha (0.4f));
                g.drawVerticalLine ((int) x, (float) tempoBottom + 10, (float) getHeight());
            }
        }

        auto& regions = engine.getRegions();
        for (int i = 0; i < (int) regions.size(); ++i)
        {
            auto& r = regions[(size_t) i];
            const double x0 = secToX (r.startSec), x1 = secToX (endOf (r));
            if (x1 < 0 || x0 > getWidth()) continue;
            const bool sel = i == dragRegion;
            g.setColour (shedtheme::accent().withAlpha (sel ? 0.55f : 0.32f));
            g.fillRect ((float) x0, 1.0f, (float) jmax (3.0, x1 - x0), (float) songsBottom - 2);
            g.setColour (shedtheme::accent());
            g.fillRect ((float) x0, 0.0f, 2.0f, (float) getHeight());
            g.fillRect ((float) x1 - 1, 0.0f, 1.0f, (float) songsBottom);
            g.setColour (shedtheme::text());
            g.setFont (11.0f);
            g.drawText (r.name, (int) x0 + 5, 1, (int) jmax (20.0, x1 - x0 - 8), songsBottom - 2, Justification::centredLeft, true);

            for (auto& m : r.markers)
            {
                const double mx = secToX (r.startSec + r.barToSec (m.bar));
                if (mx < -100 || mx > getWidth()) continue;
                g.setColour (m.vamp ? Colour (0xffd45cff) : Colour (0xff3ec7ff));
                g.fillRect ((float) mx, (float) songsBottom, 2.0f, (float) (markersBottom - songsBottom));
                g.setColour (shedtheme::text());
                g.setFont (10.5f);
                g.drawText (m.name + (m.vamp ? " (vamp)" : ""), (int) mx + 4, songsBottom + 1, 120, markersBottom - songsBottom - 2,
                            Justification::centredLeft, true);
            }

            for (auto& s : r.tempo)
            {
                const double tx = secToX (r.startSec + r.barToSec (s.bar));
                if (tx < -100 || tx > getWidth()) continue;
                g.setColour (Colour (0xff3ddc84));
                g.fillRect ((float) tx, (float) markersBottom, 2.0f, (float) (tempoBottom - markersBottom));
                g.setColour (shedtheme::text());
                g.setFont (10.5f);
                g.drawText (String (s.bpm, s.bpm == std::floor (s.bpm) ? 0 : 2) + "  " + String (s.num) + "/" + String (s.den),
                            (int) tx + 4, markersBottom, 90, tempoBottom - markersBottom, Justification::centredLeft, true);
            }
        }

        // time selection
        if (view.hasTimeSelection())
        {
            const float a = (float) view.beatToX (view.selStart), b = (float) view.beatToX (view.selEnd);
            g.setColour (shedtheme::text().withAlpha (0.16f));
            g.fillRect (a, (float) tempoBottom, b - a, (float) (getHeight() - tempoBottom));
        }

        // a song being drawn
        if (drawing)
        {
            g.setColour (shedtheme::accent().withAlpha (0.4f));
            const double a = secToX (jmin (drawA, drawB)), b = secToX (jmax (drawA, drawB));
            g.fillRect ((float) a, 1.0f, (float) (b - a), (float) songsBottom - 2);
        }

        const double px = view.beatToX (engine.secondsToBeats (engine.getPlayPosition() / engine.getSampleRate()));
        Path tri;
        tri.addTriangle ((float) px - 6, (float) tempoBottom + 2, (float) px + 6, (float) tempoBottom + 2, (float) px, (float) getHeight());
        g.setColour (Colour (0xffff5050));
        g.fillPath (tri);
    }

    //==========================================================================
    void mouseDown (const MouseEvent& e) override
    {
        mode = None;
        drawing = false;
        dragRegion = -1;
        downRow = rowAt (e.y);
        if (downRow == Bars)
        {
            // click a bar number to start there; Shift+click another to select those whole bars
            const int bar = (int) std::floor (jmax (0.0, view.xToBeat (e.x)) / 4.0);
            if (e.mods.isShiftDown() && view.barAnchor >= 0)
            {
                view.setTimeSelection (jmin (view.barAnchor, bar) * 4.0, (jmax (view.barAnchor, bar) + 1) * 4.0);
                view.repaint();
                return;
            }
            view.barAnchor = bar;
            mode = Seek;
            seek (e);
            return;
        }

        const int ri = regionAtX (e.x);
        if (e.mods.isPopupMenu()) { popup (e, ri); return; }

        if (downRow == Songs)
        {
            if (ri >= 0)
            {
                auto& r = engine.getRegions()[(size_t) ri];
                const double x0 = secToX (r.startSec), x1 = secToX (endOf (r));
                dragRegion = ri;
                origStart = r.startSec;
                origEnd = endOf (r);
                mode = std::abs (e.x - x0) <= 5 ? MoveStart : std::abs (e.x - x1) <= 5 ? MoveEnd : MoveRegion;
            }
            else
            {
                mode = DrawRegion;
                drawing = true;
                drawA = drawB = snapSec (xToSec (e.x), e.mods.isShiftDown());
            }
        }
        else if (downRow == Markers && ri >= 0)
        {
            auto& r = engine.getRegions()[(size_t) ri];
            for (int k = 0; k < (int) r.markers.size(); ++k)
                if (std::abs (secToX (r.startSec + r.barToSec (r.markers[(size_t) k].bar)) - e.x) <= 5)
                {
                    mode = MoveMarker;
                    dragRegion = ri;
                    dragIndex = k;
                    break;
                }
        }
        repaint();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        const bool free = e.mods.isShiftDown();
        auto& regions = engine.getRegions();
        switch (mode)
        {
            case Seek: seek (e); return;
            case DrawRegion:
                drawB = snapSec (xToSec (e.x), free);
                break;
            case MoveRegion:
            case MoveStart:
            case MoveEnd:
            {
                if (dragRegion < 0 || dragRegion >= (int) regions.size()) return;
                auto& r = regions[(size_t) dragRegion];
                const double delta = xToSec (e.x) - xToSec (e.getMouseDownX());
                if (mode == MoveRegion)
                {
                    const double s = jmax (0.0, snapSec (origStart + delta, free));
                    r.startSec = s;
                    r.endSec = s + (origEnd - origStart);
                }
                else if (mode == MoveStart)
                {
                    r.startSec = jlimit (0.0, origEnd - 0.1, snapSec (origStart + delta, free));
                    r.endSec = origEnd;
                }
                else
                    r.endSec = jmax (r.startSec + 0.1, snapSec (origEnd + delta, free));
                break;
            }
            case MoveMarker:
            {
                if (dragRegion < 0 || dragRegion >= (int) regions.size()) return;
                auto& r = regions[(size_t) dragRegion];
                if (dragIndex < 0 || dragIndex >= (int) r.markers.size()) return;
                double bar = r.secToBar (xToSec (e.x) - r.startSec);
                bar = free ? std::round (bar * 100.0) / 100.0 : std::round (bar);
                r.markers[(size_t) dragIndex].bar = jmax (1.0, bar);
                break;
            }
            default: return;
        }
        changed (false);
    }

    void mouseUp (const MouseEvent&) override
    {
        auto& regions = engine.getRegions();
        if (mode == DrawRegion && drawing)
        {
            drawing = false;
            const double a = jmin (drawA, drawB), b = jmax (drawA, drawB);
            if (b - a > 0.2)
            {
                Region r;
                r.name = "Song " + String ((int) regions.size() + 1);
                r.startSec = a;
                r.endSec = b;
                r.tempo[0].bpm = engine.getBpm();
                regions.push_back (r);
                sortRegions();
            }
        }
        if (mode == MoveMarker && dragRegion >= 0 && dragRegion < (int) regions.size())
        {
            auto& ms = regions[(size_t) dragRegion].markers;
            std::sort (ms.begin(), ms.end(), [] (auto& x, auto& y) { return x.bar < y.bar; });
        }
        if (mode == MoveRegion || mode == MoveStart || mode == MoveEnd) sortRegions();
        const bool edited = mode != Seek && mode != None;
        mode = None;
        dragRegion = -1;
        if (edited) changed (true);
        repaint();
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        const int ri = regionAtX (e.x);
        const auto row = rowAt (e.y);
        if (row == Songs && ri >= 0) { RegionsEditor::openWindow (engine, ri); return; }
        if (ri < 0) return;
        auto& r = engine.getRegions()[(size_t) ri];
        const double bar = r.secToBar (xToSec (e.x) - r.startSec);
        if (row == Markers)
        {
            r.markers.push_back ({ jmax (1.0, std::round (bar)), "Section " + String ((int) r.markers.size() + 1), false });
            std::sort (r.markers.begin(), r.markers.end(), [] (auto& x, auto& y) { return x.bar < y.bar; });
            changed (true);
        }
        else if (row == Tempo)
            editTempo (ri, jmax (1, (int) std::lround (bar)));
    }

private:
    enum Mode { None, Seek, DrawRegion, MoveRegion, MoveStart, MoveEnd, MoveMarker };

    double xToSec (double x) const { return engine.beatsToSeconds (jmax (0.0, view.xToBeat (x))); }
    double secToX (double s) const { return view.beatToX (engine.secondsToBeats (s)); }
    double endOf (const Region& r) const { return r.endSec > r.startSec ? r.endSec : jmax (r.startSec + 1.0, engine.getProjectEndSeconds()); }
    double snapSec (double s, bool free) const
    {
        if (free) return jmax (0.0, s);
        return engine.beatsToSeconds (view.snapBeat (engine.secondsToBeats (jmax (0.0, s)), true));
    }

    int regionAtX (int x) const
    {
        auto& rs = engine.getRegions();
        for (int i = (int) rs.size() - 1; i >= 0; --i)
        {
            const double x0 = secToX (rs[(size_t) i].startSec), x1 = secToX (endOf (rs[(size_t) i]));
            if (x >= x0 - 5 && x <= x1 + 5) return i;
        }
        return -1;
    }

    void sortRegions()
    {
        auto& rs = engine.getRegions();
        std::stable_sort (rs.begin(), rs.end(), [] (auto& a, auto& b) { return a.startSec < b.startSec; });
    }

    void seek (const MouseEvent& e)
    {
        if (engine.isRecording()) return;
        double beat = jmax (0.0, view.xToBeat (e.x));
        if (! e.mods.isShiftDown()) beat = view.snapBeat (beat);
        engine.setPosition ((int64) (engine.beatsToSeconds (beat) * engine.getSampleRate()));
        view.repaint();
    }

    void changed (bool final)
    {
        repaint();
        if (final)
        {
            engine.sendChangeMessage();
            RegionsEditor::refresh();
        }
    }

    // ---- dialogs and menus ----
    void askText (const String& title, const String& label, const String& value, std::function<void (String)> done)
    {
        auto* w = new AlertWindow (title, {}, MessageBoxIconType::NoIcon);
        w->addTextEditor ("v", value, label);
        w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([w, done] (int r)
        {
            if (r == 1) done (w->getTextEditorContents ("v").trim());
            delete w;
        }), false);
    }

    void editTempo (int ri, int bar)
    {
        auto& r = engine.getRegions()[(size_t) ri];
        shedlive::TempoSegment cur = r.tempo.front();
        for (auto& s : r.tempo) if (s.bar <= bar) cur = s;
        auto* w = new AlertWindow ("Tempo at bar " + String (bar), {}, MessageBoxIconType::NoIcon);
        w->addTextEditor ("bpm", String (cur.bpm, cur.bpm == std::floor (cur.bpm) ? 0 : 3), "BPM");
        w->addTextEditor ("sig", String (cur.num) + "/" + String (cur.den), "Time signature (4/4, 3/4, 6/8, 7/8...)");
        w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([safe = SafePointer<RulerBar> (this), w, ri, bar] (int res)
        {
            const auto bpm = w->getTextEditorContents ("bpm").trim();
            auto sig = w->getTextEditorContents ("sig").trim();
            delete w;
            if (res != 1 || safe == nullptr || ri >= (int) safe->engine.getRegions().size() || bpm.getDoubleValue() <= 0.0) return;
            if (! sig.containsChar ('/')) sig = "4/4";
            auto& rr = safe->engine.getRegions()[(size_t) ri];
            auto parsed = songmap::tempoFromText (String (bar) + " " + bpm + " " + sig).front();
            parsed.bar = bar;
            bool replaced = false;
            for (auto& s : rr.tempo) if (s.bar == bar) { s = parsed; replaced = true; }
            if (! replaced) rr.tempo.push_back (parsed);
            std::sort (rr.tempo.begin(), rr.tempo.end(), [] (auto& x, auto& y) { return x.bar < y.bar; });
            rr.tempo.front().bar = 1;
            safe->changed (true);
        }), false);
    }

    void popup (const MouseEvent& e, int ri)
    {
        PopupMenu m;
        auto& rs = engine.getRegions();
        const auto row = rowAt (e.y);
        SafePointer<RulerBar> safe (this);
        const int x = e.x;

        if (ri < 0)
        {
            m.addItem ("New song here (or drag in the Songs row)", [safe, x]
            {
                if (safe == nullptr) return;
                Region r;
                r.name = "Song " + String ((int) safe->engine.getRegions().size() + 1);
                r.startSec = safe->snapSec (safe->xToSec (x), false);
                r.tempo[0].bpm = safe->engine.getBpm();
                safe->engine.getRegions().push_back (r);
                safe->sortRegions();
                safe->changed (true);
            });
            m.showMenuAsync (PopupMenu::Options());
            return;
        }

        auto& r = rs[(size_t) ri];
        int markerIdx = -1, tempoIdx = -1;
        for (int k = 0; k < (int) r.markers.size(); ++k)
            if (std::abs (secToX (r.startSec + r.barToSec (r.markers[(size_t) k].bar)) - x) <= 6) markerIdx = k;
        for (int k = 0; k < (int) r.tempo.size(); ++k)
            if (std::abs (secToX (r.startSec + r.barToSec (r.tempo[(size_t) k].bar)) - x) <= 40) tempoIdx = k;

        if (row == Markers && markerIdx >= 0)
        {
            const auto& mk = r.markers[(size_t) markerIdx];
            m.addSectionHeader ("Marker: " + mk.name);
            m.addItem ("Rename...", [safe, ri, markerIdx, name = mk.name]
            {
                if (safe == nullptr) return;
                safe->askText ("Rename marker", "Name", name, [safe, ri, markerIdx] (String v)
                {
                    if (safe == nullptr || v.isEmpty()) return;
                    auto& rr = safe->engine.getRegions();
                    if (ri < (int) rr.size() && markerIdx < (int) rr[(size_t) ri].markers.size())
                        rr[(size_t) ri].markers[(size_t) markerIdx].name = v;
                    safe->changed (true);
                });
            });
            m.addItem ("Vamp (loop until Continue)", true, mk.vamp, [safe, ri, markerIdx]
            {
                if (safe == nullptr) return;
                auto& mm = safe->engine.getRegions()[(size_t) ri].markers[(size_t) markerIdx];
                mm.vamp = ! mm.vamp;
                safe->changed (true);
            });
            m.addItem ("Delete marker", [safe, ri, markerIdx]
            {
                if (safe == nullptr) return;
                auto& ms = safe->engine.getRegions()[(size_t) ri].markers;
                ms.erase (ms.begin() + markerIdx);
                safe->changed (true);
            });
        }
        else if (row == Tempo)
        {
            const double bar = r.secToBar (xToSec (x) - r.startSec);
            const int clickedBar = jmax (1, (int) std::lround (bar));
            if (tempoIdx >= 0)
            {
                const int tb = r.tempo[(size_t) tempoIdx].bar;
                m.addItem ("Edit tempo at bar " + String (tb) + "...", [safe, ri, tb] { if (safe != nullptr) safe->editTempo (ri, tb); });
                if (tb > 1)
                    m.addItem ("Delete tempo change", [safe, ri, tempoIdx]
                    {
                        if (safe == nullptr) return;
                        auto& ts = safe->engine.getRegions()[(size_t) ri].tempo;
                        if (tempoIdx < (int) ts.size()) ts.erase (ts.begin() + tempoIdx);
                        safe->changed (true);
                    });
            }
            m.addItem ("Add tempo change at bar " + String (clickedBar) + "...", [safe, ri, clickedBar] { if (safe != nullptr) safe->editTempo (ri, clickedBar); });
        }
        else
        {
            m.addSectionHeader ("Song: " + r.name);
            m.addItem ("Rename...", [safe, ri, name = r.name]
            {
                if (safe == nullptr) return;
                safe->askText ("Rename song", "Name", name, [safe, ri] (String v)
                {
                    if (safe == nullptr || v.isEmpty() || ri >= (int) safe->engine.getRegions().size()) return;
                    safe->engine.getRegions()[(size_t) ri].name = v;
                    safe->changed (true);
                });
            });
            m.addItem ("Add marker here", [safe, ri, x]
            {
                if (safe == nullptr) return;
                auto& rr = safe->engine.getRegions()[(size_t) ri];
                const double b = std::round (rr.secToBar (safe->xToSec (x) - rr.startSec));
                rr.markers.push_back ({ jmax (1.0, b), "Section " + String ((int) rr.markers.size() + 1), false });
                std::sort (rr.markers.begin(), rr.markers.end(), [] (auto& p, auto& q) { return p.bar < q.bar; });
                safe->changed (true);
            });
            m.addItem ("Songs & markers...", [safe, ri] { if (safe != nullptr) RegionsEditor::openWindow (safe->engine, ri); });
            m.addSeparator();
            m.addItem ("Delete song", [safe, ri]
            {
                if (safe == nullptr) return;
                auto& rr = safe->engine.getRegions();
                if (ri < (int) rr.size()) rr.erase (rr.begin() + ri);
                safe->changed (true);
            });
        }
        m.showMenuAsync (PopupMenu::Options());
    }

    ArrangeView& view;
    Engine& engine;
    Mode mode = None;
    Row downRow = Bars;
    int dragRegion = -1, dragIndex = -1;
    double origStart = 0, origEnd = 0, drawA = 0, drawB = 0;
    bool drawing = false;
};

//==============================================================================
class LaneCanvas : public Component
{
public:
    LaneCanvas (ArrangeView& av, Engine& e) : view (av), engine (e) {}

    struct Hit
    {
        int track = -1;
        AudioClip* audio = nullptr;
        MidiClip* midi = nullptr;
        bool rightEdge = false;
        bool clip() const { return audio != nullptr || midi != nullptr; }
    };

    int rowTop (int i) const { return i * ArrangeView::trackHeight - view.scrollY; }
    int trackAtY (int y) const
    {
        const int i = (y + view.scrollY) / ArrangeView::trackHeight;
        return (y + view.scrollY) >= 0 && i < engine.getTracks().size() ? i : -1;
    }

    Rectangle<float> clipRect (int track, double startBeat, double lenBeats) const
    {
        const float x0 = (float) view.beatToX (startBeat);
        const float x1 = (float) view.beatToX (startBeat + lenBeats);
        return { x0, (float) rowTop (track) + 3.0f, jmax (2.0f, x1 - x0), (float) ArrangeView::trackHeight - 7.0f };
    }

    Hit hitClip (Point<int> p) const
    {
        Hit h;
        h.track = trackAtY (p.y);
        if (h.track < 0) return h;
        auto& t = *engine.getTracks()[h.track];
        const auto pf = p.toFloat();

        for (int i = t.audioClips.size(); --i >= 0;)
        {
            auto* c = t.audioClips[i];
            auto r = clipRect (h.track, engine.secondsToBeats (c->start), engine.secondsToBeats (c->length));
            if (r.contains (pf)) { h.audio = c; h.rightEdge = pf.x > r.getRight() - 6; return h; }
        }
        for (int i = t.midiClips.size(); --i >= 0;)
        {
            auto* c = t.midiClips[i];
            auto r = clipRect (h.track, c->start, c->length);
            if (r.contains (pf)) { h.midi = c; h.rightEdge = pf.x > r.getRight() - 6; return h; }
        }
        return h;
    }

    void paint (Graphics& g) override
    {
        auto& tracks = engine.getTracks();
        g.fillAll (shedtheme::lane());

        for (int i = 0; i < tracks.size(); ++i)
        {
            const int y = rowTop (i);
            if (y > getHeight() || y + ArrangeView::trackHeight < 0) continue;
            g.setColour (i == view.getSelectedTrack() ? shedtheme::laneSel() : (i % 2 ? shedtheme::laneOdd() : shedtheme::laneEven()));
            g.fillRect (0, y, getWidth(), ArrangeView::trackHeight);
            g.setColour (Colours::black.withAlpha (0.4f));
            g.drawHorizontalLine (y + ArrangeView::trackHeight - 1, 0.0f, (float) getWidth());
        }

        // grid
        const double ppb = view.pixelsPerBeat;
        int barStep = 1;
        while (barStep * 4 * ppb < 24.0) barStep *= 2;
        const int contentBottom = jmin (getHeight(), rowTop (tracks.size()));
        for (int beat = (int) std::floor (view.scrollBeats); ; ++beat)
        {
            const double x = view.beatToX (beat);
            if (x > getWidth()) break;
            if (beat < 0) continue;
            const bool isBar = beat % 4 == 0;
            if (isBar && (beat / 4) % barStep == 0)
                g.setColour (shedtheme::text().withAlpha (0.13f));
            else if (! isBar && ppb >= 12)
                g.setColour (shedtheme::text().withAlpha (0.06f));
            else
                continue;
            g.drawVerticalLine ((int) x, 0.0f, (float) contentBottom);
        }

        // the chosen grid division, when there's room to draw it
        if (view.gridDiv > 0.0 && view.gridDiv < 4.0 && view.gridDiv * ppb >= 6.0)
        {
            g.setColour (shedtheme::text().withAlpha (0.035f));
            const double startB = std::floor (view.scrollBeats / view.gridDiv) * view.gridDiv;
            for (int k = 0; ; ++k)
            {
                const double b = startB + k * view.gridDiv;
                const double x = view.beatToX (b);
                if (x > getWidth()) break;
                if (std::abs (b - std::round (b)) < 1.0e-6) continue;   // beat lines already drawn
                g.drawVerticalLine ((int) x, 0.0f, (float) contentBottom);
            }
        }

        // clips
        for (int i = 0; i < tracks.size(); ++i)
        {
            const int y = rowTop (i);
            if (y > getHeight() || y + ArrangeView::trackHeight < 0) continue;
            auto& t = *tracks[i];
            for (auto* c : t.audioClips) drawAudioClip (g, i, t, *c);
            for (auto* c : t.midiClips)  drawMidiClip (g, i, t, *c);
        }

        // live recording region
        if (engine.isRecording())
        {
            const double sr = engine.getSampleRate();
            const double b0 = engine.secondsToBeats (engine.getRecordStart() / sr);
            const double b1 = engine.secondsToBeats (engine.getPlayPosition() / sr);
            for (int i = 0; i < tracks.size(); ++i)
                if (tracks[i]->armed)
                {
                    auto r = clipRect (i, b0, b1 - b0);
                    g.setColour (Colour (0x66ff3030));
                    g.fillRoundedRectangle (r, 3.0f);
                    g.setColour (Colours::red);
                    g.drawRoundedRectangle (r, 3.0f, 1.0f);
                }
        }

        // time selection
        if (view.hasTimeSelection())
        {
            const float a = (float) view.beatToX (view.selStart), b = (float) view.beatToX (view.selEnd);
            g.setColour (shedtheme::text().withAlpha (0.10f));
            g.fillRect (a, 0.0f, b - a, (float) getHeight());
            g.setColour (shedtheme::text().withAlpha (0.45f));
            g.drawVerticalLine ((int) a, 0.0f, (float) getHeight());
            g.drawVerticalLine ((int) b, 0.0f, (float) getHeight());
        }

        // playhead
        const double px = view.beatToX (engine.secondsToBeats (engine.getPlayPosition() / engine.getSampleRate()));
        g.setColour (Colour (0xffff5050));
        g.drawVerticalLine ((int) px, 0.0f, (float) getHeight());

        if (tracks.isEmpty())
        {
            g.setColour (shedtheme::dim());
            g.setFont (16.0f);
            g.drawText ("Add a track from the Track menu (Ctrl+T audio, Ctrl+M MIDI), or drop audio files here.",
                        getLocalBounds(), Justification::centred);
        }
    }

    void drawClipFrame (Graphics& g, Rectangle<float> r, Colour col, bool selected, const String& label)
    {
        g.setColour (col.withAlpha (0.35f));
        g.fillRoundedRectangle (r, 2.0f);
        g.setColour (col.withAlpha (0.85f));
        g.fillRoundedRectangle (r.withHeight (15.0f), 2.0f);
        g.setColour (selected ? shedtheme::text() : col.brighter (0.3f));
        g.drawRoundedRectangle (r, 2.0f, selected ? 2.0f : 1.0f);
        g.setColour (Colours::black);
        g.setFont (11.0f);
        g.drawText (label, r.withHeight (15.0f).reduced (4.0f, 0.0f).toNearestInt(), Justification::centredLeft, true);
    }

    void drawAudioClip (Graphics& g, int row, Track& t, AudioClip& c)
    {
        auto r = clipRect (row, engine.secondsToBeats (c.start), engine.secondsToBeats (c.length));
        if (r.getRight() < 0 || r.getX() > getWidth()) return;
        drawClipFrame (g, r, t.colour, view.isSelected (&c), c.file.getFileNameWithoutExtension());

        if (c.peaks.empty()) return;
        auto wave = r.withTrimmedTop (16.0f).reduced (1.0f, 2.0f);
        const float mid = wave.getCentreY(), halfH = wave.getHeight() * 0.5f;
        const double sr = engine.getSampleRate();
        const double samplesPerPixel = sr * 60.0 / (engine.getBpm() * view.pixelsPerBeat);
        const int xStart = (int) jmax (0.0f, wave.getX()), xEnd = (int) jmin ((float) getWidth(), wave.getRight());
        g.setColour (t.colour.brighter (0.6f).withAlpha (0.9f));
        for (int x = xStart; x < xEnd; ++x)
        {
            const double srcStart = (x - r.getX()) * samplesPerPixel + c.offset * sr;
            const int b0 = (int) (srcStart / AudioClip::peakBlock);
            const int b1 = jmax (b0 + 1, (int) ((srcStart + samplesPerPixel) / AudioClip::peakBlock));
            float m = 0.0f;
            for (int b = b0; b < b1 && b < (int) c.peaks.size(); ++b)
                if (b >= 0) m = jmax (m, c.peaks[(size_t) b]);
            const float h = jmin (1.0f, m) * halfH;
            g.drawVerticalLine (x, mid - h, mid + h + 1.0f);
        }
    }

    void drawMidiClip (Graphics& g, int row, Track& t, MidiClip& c)
    {
        auto r = clipRect (row, c.start, c.length);
        if (r.getRight() < 0 || r.getX() > getWidth()) return;
        drawClipFrame (g, r, t.colour, view.isSelected (&c), c.name);

        // program changes / CCs: ticks along the bottom, labelled when there's room
        if (! c.ctls.empty())
        {
            g.setFont (10.0f);
            float lastLabelEnd = -1000.0f;
            for (auto& k : c.ctls)
            {
                if (k.start >= c.length) continue;
                const float x = (float) view.beatToX (c.start + k.start);
                if (x < r.getX() - 1 || x > r.getRight()) continue;
                g.setColour (Colours::black.withAlpha (0.75f));
                g.fillRect (x, r.getBottom() - 14.0f, 2.0f, 13.0f);
                const auto label = k.type == MidiCtl::ProgramChange ? "PC " + String (k.value) : "CC" + String (k.number) + "=" + String (k.value);
                if (x > lastLabelEnd + 4.0f)
                {
                    g.drawText (label, (int) x + 3, (int) r.getBottom() - 15, 70, 13, Justification::left, true);
                    lastLabelEnd = x + 3.0f + GlyphArrangement::getStringWidth (g.getCurrentFont(), label);
                }
            }
        }

        if (c.notes.empty()) return;
        int lo = 127, hi = 0;
        for (auto& n : c.notes) { lo = jmin (lo, n.note); hi = jmax (hi, n.note); }
        lo -= 2; hi += 2;
        auto area = r.withTrimmedTop (17.0f).reduced (1.0f, 2.0f);
        const float rowH = area.getHeight() / (float) (hi - lo + 1);
        g.setColour (t.colour.brighter (0.7f));
        for (auto& n : c.notes)
        {
            if (n.start >= c.length) continue;
            const float x0 = (float) view.beatToX (c.start + n.start);
            const float x1 = (float) view.beatToX (c.start + jmin (n.start + n.length, c.length));
            const float y = area.getBottom() - (n.note - lo + 1) * rowH;
            g.fillRect (x0, y, jmax (1.0f, x1 - x0 - 1.0f), jmax (1.5f, rowH - 0.5f));
        }
    }

    //--------------------------------------------------------------------------
    void mouseMove (const MouseEvent& e) override
    {
        auto h = hitClip (e.getPosition());
        setMouseCursor (h.clip() && h.rightEdge ? MouseCursor::LeftRightResizeCursor
                                                : (h.clip() ? MouseCursor::DraggingHandCursor : MouseCursor::NormalCursor));
    }

    void mouseDown (const MouseEvent& e) override
    {
        auto h = hitClip (e.getPosition());
        if (h.track >= 0) view.selectTrack (h.track);
        auto& tracks = engine.getTracks();
        drag = h;
        mode = None;

        if (h.track >= 0 && h.clip())
        {
            ArrangeView::Selection s { tracks[h.track], h.audio, h.midi };
            if (e.mods.isShiftDown() && ! e.mods.isPopupMenu())
            {
                // Shift+click adds / removes clips from the selection
                const void* clipPtr = h.audio != nullptr ? (const void*) h.audio : (const void*) h.midi;
                if (view.isSelected (clipPtr))
                {
                    auto& ex = view.extraSelection;
                    ex.erase (std::remove_if (ex.begin(), ex.end(), [clipPtr] (auto& x) { return x.audio == clipPtr || x.midi == clipPtr; }), ex.end());
                    if (view.selection.audio == clipPtr || view.selection.midi == clipPtr)
                    {
                        view.selection = {};
                        if (! ex.empty()) { view.selection = ex.back(); ex.pop_back(); }
                    }
                }
                else if (view.selection.any()) view.extraSelection.push_back (s);
                else view.selection = s;
                view.repaint();
                return;
            }
            if (! view.isSelected (h.audio != nullptr ? (const void*) h.audio : (const void*) h.midi))
                view.clearClipSelection();
            view.selection = s;
        }
        else if (! e.mods.isPopupMenu())
            view.clearClipSelection();

        if (e.mods.isPopupMenu())
        {
            showContextMenu (h, e.x);
            view.repaint();
            return;
        }

        if (h.clip())
        {
            mode = h.rightEdge ? Resize : Move;
            engine.beginEdit();
            if (h.audio) { origStart = engine.secondsToBeats (h.audio->start); origLength = engine.secondsToBeats (h.audio->length); }
            else         { origStart = h.midi->start; origLength = h.midi->length; }
        }
        else if (! engine.isRecording())
        {
            // empty space: move the playhead; drag to make a time selection; Shift+click extends it
            double beat = jmax (0.0, view.xToBeat (e.x));
            if (view.snapEnabled) beat = view.snapBeat (beat, true);
            if (e.mods.isShiftDown())
            {
                const double from = view.hasTimeSelection() ? view.selStart
                                                            : engine.secondsToBeats (engine.getPlayPosition() / engine.getSampleRate());
                view.setTimeSelection (from, beat);
                view.repaint();
                return;
            }
            engine.setPosition ((int64) (engine.beatsToSeconds (beat) * engine.getSampleRate()));
            mode = TimeSelect;
            selAnchor = beat;
        }
        view.repaint();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (mode == TimeSelect)
        {
            if (e.getDistanceFromDragStart() < 4) return;
            double beat = jmax (0.0, view.xToBeat (e.x));
            if (view.snapEnabled && ! e.mods.isShiftDown()) beat = view.snapBeat (beat, true);
            view.setTimeSelection (selAnchor, beat);
            view.repaint();
            return;
        }
        if (mode == None || drag.track < 0) return;
        const double delta = e.getDistanceFromDragStartX() / view.pixelsPerBeat;
        const bool free = e.mods.isShiftDown() || ! view.snapEnabled;
        auto& tracks = engine.getTracks();
        const ScopedLock sl (engine.getLock());

        if (mode == Move)
        {
            double s = jmax (0.0, origStart + delta);
            if (! free) s = view.snapBeat (s, true);
            if (drag.audio) drag.audio->start = engine.beatsToSeconds (s);
            else            drag.midi->start = s;

            // move to another track of the same type
            const int target = trackAtY (e.y);
            if (target >= 0 && target != drag.track && tracks[target]->type == tracks[drag.track]->type)
            {
                auto* from = tracks[drag.track];
                auto* to = tracks[target];
                if (drag.audio) { from->audioClips.removeObject (drag.audio, false); to->audioClips.add (drag.audio); }
                else            { from->midiClips.removeObject (drag.midi, false); to->midiClips.add (drag.midi); from->needNotesOff = true; }
                drag.track = target;
                view.selection.track = to;
                view.selectTrack (target);
            }
        }
        else if (mode == Resize)
        {
            double endB = origStart + origLength + delta;
            if (! free) endB = view.snapBeat (endB, true);
            double len = jmax (0.125, endB - origStart);
            if (drag.audio)
            {
                const double maxLen = drag.audio->sourceLength - drag.audio->offset;
                drag.audio->length = jlimit (0.01, maxLen, engine.beatsToSeconds (len));
            }
            else
                drag.midi->length = len;
        }
        repaint();
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (mode == TimeSelect)
        {
            if (e.getDistanceFromDragStart() < 4) view.clearTimeSelection();   // a plain click drops the selection
            mode = None;
            view.repaint();
            return;
        }
        if (mode == Move || mode == Resize) engine.endEdit (mode == Move ? "Move clip" : "Resize clip");
        if (mode != None) engine.sendChangeMessage();
        mode = None;
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        auto h = hitClip (e.getPosition());
        if (h.track < 0) return;
        auto& t = *engine.getTracks()[h.track];
        if (h.midi != nullptr)
        {
            if (view.onOpenPianoRoll) view.onOpenPianoRoll (h.midi);
        }
        else if (! h.clip() && t.type == TrackType::Midi)
        {
            const double bar = std::floor (jmax (0.0, view.xToBeat (e.x)) / 4.0) * 4.0;
            Engine::ScopedEdit undo (engine, "Add MIDI clip");
            auto* c = engine.addMidiClip (t, bar, 16.0);
            view.selection = { &t, nullptr, c };
            if (view.onOpenPianoRoll) view.onOpenPianoRoll (c);
        }
    }

    void showContextMenu (Hit h, int x)
    {
        PopupMenu m;
        if (h.clip())
        {
            if (h.midi) m.addItem (1, "Edit in piano roll");
            m.addItem (2, "Split at playhead  (S)");
            m.addItem (3, "Delete clip  (Del)");
            if (h.midi) m.addItem (4, "Duplicate");
            if (h.midi) m.addItem (5, "Export clip as MIDI file...");
        }
        else if (h.track >= 0)
        {
            auto& t = *engine.getTracks()[h.track];
            if (t.type == TrackType::Midi) m.addItem (10, "Insert empty MIDI clip (4 bars)");
            else m.addItem (11, "Import audio here...");
        }
        m.addSeparator();
        if (view.hasTimeSelection())
        {
            m.addItem (30, "New song from selection  (Shift+R)");
            m.addItem (31, "Split all tracks at selection  (S)");
        }
        m.addItem (32, view.hasTimeSelection() ? "Add marker at selection start  (M)" : "Add marker at playhead  (M)");
        m.addSeparator();
        view.addGridMenu (m, 100, 120);

        const double beat = view.snapBeat (jmax (0.0, view.xToBeat (x)));
        m.showMenuAsync (PopupMenu::Options(), [safe = SafePointer<LaneCanvas> (this), h, beat] (int r)
        {
            if (safe == nullptr || r == 0) return;
            auto& v = safe->view;
            auto& eng = safe->engine;
            if (r >= 100 && r < 109) { if (v.onGridChosen) v.onGridChosen (r - 100); return; }
            if (r == 120) { if (v.onSnapToggled) v.onSnapToggled(); return; }
            if (r == 30) { v.regionFromSelection(); return; }
            if (r == 31) { v.splitAtPlayhead(); return; }
            if (r == 32) { v.addMarker(); return; }
            if (! isPositiveAndBelow (h.track, eng.getTracks().size())) return;
            auto& t = *eng.getTracks()[h.track];

            if (r == 1 && v.onOpenPianoRoll) v.onOpenPianoRoll (h.midi);
            if (r == 2) v.splitAtPlayhead();
            if (r == 3) v.deleteSelectedClip();
            if (r == 5 && h.midi && t.midiClips.contains (h.midi))
                v.exportMidi ({ h.midi }, h.midi->start, h.midi->name);
            if (r == 4 && h.midi)
            {
                Engine::ScopedEdit undo (eng, "Duplicate clip");
                auto* c = eng.addMidiClip (t, h.midi->start + h.midi->length, h.midi->length);
                const ScopedLock sl (eng.getLock());
                c->notes = h.midi->notes;
                c->ctls = h.midi->ctls;
                c->name = h.midi->name;
            }
            if (r == 10) { Engine::ScopedEdit undo (eng, "Add MIDI clip"); eng.addMidiClip (t, std::floor (beat / 4.0) * 4.0, 16.0); }
            if (r == 11)
            {
                auto chooser = std::make_shared<FileChooser> ("Import audio", File(), eng.getAudioFormats().getWildcardForAllFormats());
                chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectMultipleItems,
                                      [safe, chooser, track = h.track, beat] (const FileChooser& fc)
                {
                    if (safe != nullptr && ! fc.getResults().isEmpty())
                        safe->view.importAudio (fc.getResults(), track, beat);
                });
            }
        });
    }

    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        view.mouseWheelMove (e.getEventRelativeTo (&view), w);
    }
    // trackpad pinch zooms
    void mouseMagnify (const MouseEvent& e, float scale) override
    {
        view.zoomBy (scale, e.getEventRelativeTo (&view).x - ArrangeView::headerWidth);
    }

    ArrangeView& view;
    Engine& engine;
    enum Mode { None, Move, Resize, TimeSelect } mode = None;
    Hit drag;
    double origStart = 0.0, origLength = 0.0, selAnchor = 0.0;
};

//==============================================================================
ArrangeView::ArrangeView (Engine& e) : engine (e)
{
    ruler = std::make_unique<RulerBar> (*this, engine);
    canvas = std::make_unique<LaneCanvas> (*this, engine);
    addAndMakeVisible (*ruler);
    addAndMakeVisible (*canvas);
    addAndMakeVisible (headerHolder);
    addAndMakeVisible (vbar);
    addAndMakeVisible (hbar);
    noFocus (*canvas);
    noFocus (*ruler);
    noFocus (vbar);
    noFocus (hbar);
    vbar.addListener (this);
    hbar.addListener (this);
    vbar.setAutoHide (false);
    hbar.setAutoHide (false);
    engine.addChangeListener (this);
    rebuild();
}

ArrangeView::~ArrangeView()
{
    engine.removeChangeListener (this);
}

void ArrangeView::changeListenerCallback (ChangeBroadcaster*)
{
    rebuild();
}

void ArrangeView::rebuild()
{
    auto& tracks = engine.getTracks();
    bool same = headerTracks.size() == tracks.size();
    for (int i = 0; same && i < tracks.size(); ++i)
        same = headerTracks[i] == tracks[i];

    if (! same)
    {
        headers.clear();
        headerTracks.clear();
        for (auto* t : tracks)
        {
            auto* h = new TrackHeader (*this, engine, *t);
            headers.add (h);
            headerTracks.add (t);
            headerHolder.addAndMakeVisible (h);
        }
        if (selectedTrack >= tracks.size()) selectedTrack = tracks.size() - 1;
        if (selection.track != nullptr && ! tracks.contains (selection.track)) selection = {};
    }
    else
    {
        for (auto* h : headers)
            static_cast<TrackHeader*> (h)->refresh();
    }

    // drop a stale clip selection
    if (selection.track != nullptr)
        if ((selection.audio && ! selection.track->audioClips.contains (selection.audio))
            || (selection.midi && ! selection.track->midiClips.contains (selection.midi)))
            selection = {};

    layoutHeaders();
    updateScrollBars();
    repaint();
}

void ArrangeView::selectTrack (int i)
{
    if (selectedTrack == i) return;
    selectedTrack = i;
    for (auto* h : headers) h->repaint();
    canvas->repaint();
}

int ArrangeView::totalTracksHeight() const
{
    return engine.getTracks().size() * trackHeight;
}

void ArrangeView::layoutHeaders()
{
    for (int i = 0; i < headers.size(); ++i)
        headers[i]->setBounds (0, i * trackHeight - scrollY, headerWidth, trackHeight);
}

void ArrangeView::resized()
{
    auto r = getLocalBounds();
    hbar.setBounds (r.removeFromBottom (14).withTrimmedLeft (headerWidth).withTrimmedRight (14));
    vbar.setBounds (r.removeFromRight (14).withTrimmedTop (rulerHeight));
    auto top = r.removeFromTop (rulerHeight);
    top.removeFromLeft (headerWidth);
    ruler->setBounds (top);
    headerHolder.setBounds (r.removeFromLeft (headerWidth));
    canvas->setBounds (r);
    layoutHeaders();
    updateScrollBars();
}

void ArrangeView::paint (Graphics& g)
{
    g.fillAll (shedtheme::panel());
    g.setColour (shedtheme::ruler());
    g.fillRect (0, 0, headerWidth, rulerHeight);
    g.setColour (shedtheme::dim());
    g.setFont (10.5f);
    g.drawText ("SONGS", 10, 0, 120, 16, Justification::centredLeft);
    g.drawText ("MARKERS", 10, 16, 120, 16, Justification::centredLeft);
    g.drawText ("TEMPO", 10, 32, 120, 14, Justification::centredLeft);
    g.drawText ("TRACKS", 10, 46, 120, rulerHeight - 46, Justification::centredLeft);
    g.setColour (shedtheme::text().withAlpha (0.12f));
    for (int y : { 16, 32, 46 }) g.drawHorizontalLine (y, 0.0f, (float) headerWidth);
    g.drawVerticalLine (headerWidth - 1, 0.0f, (float) rulerHeight);
}

void ArrangeView::updateScrollBars()
{
    const int visH = canvas->getHeight();
    const int totalH = totalTracksHeight() + trackHeight;
    scrollY = jlimit (0, jmax (0, totalH - visH), scrollY);
    vbar.setRangeLimits (0.0, (double) jmax (totalH, visH));
    vbar.setCurrentRange ((double) scrollY, (double) visH, dontSendNotification);

    const double visBeats = canvas->getWidth() / pixelsPerBeat;
    const double endBeats = engine.secondsToBeats (engine.getProjectEndSeconds()) + 64.0;
    hbar.setRangeLimits (0.0, jmax (endBeats, scrollBeats + visBeats));
    hbar.setCurrentRange (scrollBeats, visBeats, dontSendNotification);
    layoutHeaders();
}

void ArrangeView::scrollBarMoved (ScrollBar* bar, double start)
{
    if (bar == &vbar) scrollY = (int) start;
    else scrollBeats = jmax (0.0, start);
    layoutHeaders();
    repaint();
}

void ArrangeView::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        zoomBy (w.deltaY > 0 ? 1.2 : 1.0 / 1.2, e.x - headerWidth);
        return;
    }
    const bool horiz = e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY);
    if (horiz)
    {
        const float d = std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY;
        scrollBeats = jmax (0.0, scrollBeats - d * 300.0 / pixelsPerBeat);
    }
    else
        scrollY -= (int) (w.deltaY * 250.0f);
    updateScrollBars();
    repaint();
}

void ArrangeView::zoomBy (double factor, int anchorX)
{
    if (anchorX < 0) anchorX = canvas->getWidth() / 2;
    const double anchorBeat = xToBeat (anchorX);
    pixelsPerBeat = jlimit (1.0, 400.0, pixelsPerBeat * factor);
    scrollBeats = jmax (0.0, anchorBeat - anchorX / pixelsPerBeat);
    updateScrollBars();
    repaint();
}

double ArrangeView::snapBeat (double b, bool force) const
{
    if (! snapEnabled && ! force) return b;
    if (gridDiv > 0.0) return std::round (b / gridDiv) * gridDiv;
    double grid = 1.0;
    if (pixelsPerBeat > 80) grid = 0.25;
    else if (pixelsPerBeat > 40) grid = 0.5;
    else if (pixelsPerBeat < 6) grid = 4.0;
    return std::round (b / grid) * grid;
}

void ArrangeView::tick()
{
    for (auto* h : headers)
        static_cast<TrackHeader*> (h)->updateMeter();

    if (engine.isPlaying())
    {
        const double beat = engine.secondsToBeats (engine.getPlayPosition() / engine.getSampleRate());
        const double x = beatToX (beat);
        if (x > canvas->getWidth() - 30 || x < 0)
        {
            scrollBeats = jmax (0.0, beat - 2.0);
            updateScrollBars();
        }
        canvas->repaint();
        ruler->repaint();
        if (engine.isRecording()) updateScrollBars();
    }
}

bool ArrangeView::isSelected (const void* clip) const
{
    if (clip == nullptr) return false;
    if (selection.audio == clip || selection.midi == clip) return true;
    for (auto& s : extraSelection)
        if (s.audio == clip || s.midi == clip) return true;
    return false;
}

void ArrangeView::deleteSelectedClip()
{
    Engine::ScopedEdit undo (engine, "Delete clip");
    std::vector<Selection> all;
    if (selection.any() && selection.track != nullptr) all.push_back (selection);
    for (auto& s : extraSelection) if (s.any() && s.track != nullptr) all.push_back (s);
    clearClipSelection();
    for (auto& sel : all)
    {
        // the clip may already be gone (e.g. selected twice)
        if (engine.getTracks().indexOf (sel.track) < 0) continue;
        if (sel.midi && sel.track->midiClips.contains (sel.midi))
        {
            if (onMidiClipAboutToBeDeleted) onMidiClipAboutToBeDeleted (sel.midi);
            engine.deleteMidiClip (*sel.track, sel.midi);
        }
        else if (sel.audio && sel.track->audioClips.contains (sel.audio))
            engine.deleteAudioClip (*sel.track, sel.audio);
    }
    repaint();
}

void ArrangeView::addGridMenu (PopupMenu& m, int firstId, int snapId) const
{
    PopupMenu g;
    const char* names[] = { "Auto (follows zoom)", "Bar", "1/4", "1/8", "1/16", "1/32", "1/4 triplet", "1/8 triplet", "1/16 triplet" };
    for (int i = 0; i < 9; ++i)
        g.addItem (firstId + i, names[i], true, gridIndex == i);
    m.addSubMenu ("Grid", g);
    m.addItem (snapId, "Snap to grid", true, snapEnabled);
}

void ArrangeView::regionFromSelection()
{
    if (! hasTimeSelection())
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "New song from selection",
            "Select some time first: drag across empty timeline, or click a bar number and Shift+click another.");
        return;
    }
    Region r;
    r.name = "Song " + String ((int) engine.getRegions().size() + 1);
    r.startSec = engine.beatsToSeconds (selStart);
    r.endSec = engine.beatsToSeconds (selEnd);
    r.tempo[0].bpm = engine.getBpm();
    auto& rs = engine.getRegions();
    rs.push_back (r);
    std::stable_sort (rs.begin(), rs.end(), [] (auto& a, auto& b) { return a.startSec < b.startSec; });
    engine.sendChangeMessage();
    RegionsEditor::refresh();
    repaint();
}

void ArrangeView::addMarker()
{
    // at the start of the time selection if there is one, otherwise at the playhead
    const double sec = hasTimeSelection() ? engine.beatsToSeconds (selStart) : engine.getPlayPosition() / engine.getSampleRate();
    for (auto& r : engine.getRegions())
    {
        const double end = r.endSec > r.startSec ? r.endSec : engine.getProjectEndSeconds();
        if (sec < r.startSec - 1.0e-6 || sec >= end) continue;
        const double bar = jmax (1.0, std::round (r.secToBar (sec - r.startSec)));
        for (auto& m : r.markers) if (std::abs (m.bar - bar) < 1.0e-6) return;   // already one there
        r.markers.push_back ({ bar, "Marker " + String ((int) r.markers.size() + 1), false });
        std::sort (r.markers.begin(), r.markers.end(), [] (auto& a, auto& b) { return a.bar < b.bar; });
        engine.sendChangeMessage();
        RegionsEditor::refresh();
        repaint();
        return;
    }
    AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Add marker",
        "Markers belong to a song. Make a song here first: select the bars and press Shift+R.");
}

void ArrangeView::splitAtPlayhead()
{
    Engine::ScopedEdit undo (engine, "Split");
    if (hasTimeSelection())
    {
        // split every track at both edges of the time selection
        for (auto* t : engine.getTracks())
        {
            engine.splitClipsAt (*t, engine.beatsToSeconds (selStart));
            engine.splitClipsAt (*t, engine.beatsToSeconds (selEnd));
        }
        clearClipSelection();
        repaint();
        return;
    }
    const double secs = engine.getPlayPosition() / engine.getSampleRate();
    if (selection.track != nullptr)
        engine.splitClipsAt (*selection.track, secs);
    else if (isPositiveAndBelow (selectedTrack, engine.getTracks().size()))
        engine.splitClipsAt (*engine.getTracks()[selectedTrack], secs);
    clearClipSelection();
}

void ArrangeView::importAudio (const Array<File>& files, int trackIndex, double beat)
{
    StringArray errors;
    bool first = true;
    Engine::ScopedEdit undo (engine, "Import audio");
    for (auto& f : files)
    {
        Track* t = nullptr;
        if (first && isPositiveAndBelow (trackIndex, engine.getTracks().size())
            && engine.getTracks()[trackIndex]->type == TrackType::Audio)
            t = engine.getTracks()[trackIndex];
        if (t == nullptr)
            t = engine.addTrack (TrackType::Audio, f.getFileNameWithoutExtension());
        first = false;

        String err;
        MouseCursor::showWaitCursor();
        if (engine.addAudioClip (*t, f, engine.beatsToSeconds (beat), err) == nullptr)
            errors.add (err);
        MouseCursor::hideWaitCursor();
    }
    if (! errors.isEmpty())
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Import", errors.joinIntoString ("\n"));
}

bool ArrangeView::isInterestedInFileDrag (const StringArray& files)
{
    for (auto& f : files)
        if (File (f).hasFileExtension ("rpp;mid;midi")) return true;
    for (auto& f : files)
        if (engine.getAudioFormats().findFormatForFileExtension (File (f).getFileExtension()) != nullptr)
            return true;
    return false;
}

void ArrangeView::filesDropped (const StringArray& files, int x, int y)
{
    for (auto& f : files)
        if (File (f).hasFileExtension ("rpp"))
        {
            if (onReaperDropped) onReaperDropped (File (f));
            return;
        }
    Array<File> audio, midiFiles;
    for (auto& f : files)
    {
        if (File (f).hasFileExtension ("mid;midi")) midiFiles.add (File (f));
        else if (engine.getAudioFormats().findFormatForFileExtension (File (f).getFileExtension()) != nullptr)
            audio.add (File (f));
    }

    auto* lc = static_cast<LaneCanvas*> (canvas.get());
    const auto p = canvas->getLocalPoint (this, Point<int> (x, y));
    const int track = lc->trackAtY (p.y);
    double beat = jmax (0.0, xToBeat (p.x));
    beat = snapBeat (beat);
    if (! midiFiles.isEmpty()) importMidi (midiFiles, track, beat);
    if (! audio.isEmpty()) importAudio (audio, track, beat);
}

void ArrangeView::importMidi (const Array<File>& files, int trackIndex, double beat)
{
    StringArray errors;
    bool projectEmpty = true;
    for (auto* t : engine.getTracks())
        if (! t->audioClips.isEmpty() || ! t->midiClips.isEmpty()) projectEmpty = false;

    Engine::ScopedEdit undo (engine, "Import MIDI");
    bool first = true;
    for (auto& f : files)
    {
        std::vector<midiio::ImportedTrack> parts;
        double bpm = engine.getBpm();
        String err;
        if (! midiio::readFile (f, parts, bpm, err)) { errors.add (err); continue; }
        if (projectEmpty) { engine.setBpm (bpm); projectEmpty = false; }   // an empty project takes the file's tempo

        for (auto& part : parts)
        {
            // the first part goes onto the MIDI track it was dropped on; the rest get new tracks
            Track* t = nullptr;
            if (first && isPositiveAndBelow (trackIndex, engine.getTracks().size())
                && engine.getTracks()[trackIndex]->type == TrackType::Midi)
                t = engine.getTracks()[trackIndex];
            if (t == nullptr) t = engine.addTrack (TrackType::Midi, part.name);
            first = false;

            auto* c = engine.addMidiClip (*t, beat, part.clip.length);
            const ScopedLock sl (engine.getLock());
            c->name = part.clip.name;
            c->notes = std::move (part.clip.notes);
            c->ctls = std::move (part.clip.ctls);
        }
    }
    engine.sendChangeMessage();
    if (! errors.isEmpty())
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Import MIDI", errors.joinIntoString ("\n"));
}

void ArrangeView::exportMidi (std::vector<const MidiClip*> clips, double originBeat, const String& name)
{
    if (clips.empty()) return;
    auto chooser = std::make_shared<FileChooser> ("Export MIDI file",
        File::getSpecialLocation (File::userMusicDirectory).getChildFile (File::createLegalFileName (name) + ".mid"), "*.mid");
    // copy the clips now: the originals may change or go away while the dialog is open
    auto copies = std::make_shared<std::vector<MidiClip>>();
    for (auto* c : clips) if (c != nullptr) copies->push_back (*c);
    const double bpm = engine.getBpm();
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting,
                          [chooser, copies, originBeat, name, bpm] (const FileChooser& fc)
    {
        auto f = fc.getResult();
        if (f == File()) return;
        std::vector<const MidiClip*> ptrs;
        for (auto& c : *copies) ptrs.push_back (&c);
        String err;
        if (! midiio::writeFile (f.withFileExtension (".mid"), ptrs, originBeat, bpm, name, err))
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Export MIDI", err);
    });
}
