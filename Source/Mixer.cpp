#include "Theme.h"
#include "Mixer.h"

using namespace juce;

namespace
{
    constexpr int stripW = 92;
    constexpr int maxSends = 4;

    void noFocus (Component& c)
    {
        c.setWantsKeyboardFocus (false);
        c.setMouseClickGrabsKeyboardFocus (false);
    }
}

//==============================================================================
// One channel strip: a track, one of its instrument's extra outputs, a bus, or the master.
class Strip : public Component
{
public:
    enum Kind { TrackK, SubK, BusK, MasterK };

    Strip (Engine& e, MixerHooks& h, Kind k, Track* tr, SubOut* s, Bus* b)
        : engine (e), hooks (h), kind (k), t (tr), so (s), bus (b)
    {
        name.setFont (FontOptions (12.5f, Font::bold));
        name.setJustificationType (Justification::centred);
        name.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (name);

        fx.onClick = [this] { showFxMenu(); };
        fx.setTooltip ("Plugins on this channel");
        noFocus (fx);
        addAndMakeVisible (fx);

        if (kind != MasterK)
        {
            sendAdd.setButtonText ("+ Send");
            sendAdd.setTooltip ("Send this channel to a bus (reverb, parallel compression...)");
            sendAdd.onClick = [this] { showSendMenu(); };
            noFocus (sendAdd);
            if (kind != BusK) addAndMakeVisible (sendAdd);
        }

        if (kind == TrackK || kind == SubK)
        {
            out.setTooltip ("Where this channel plays: the master or a bus");
            out.onClick = [this] { showOutputMenu(); };
            noFocus (out);
            addAndMakeVisible (out);
        }

        if (kind == TrackK && ! t->subOuts.isEmpty())
        {
            folder.setTooltip ("Show / hide this instrument's separate outputs");
            folder.onClick = [this] { t->subOutsOpen = ! t->subOutsOpen; if (onLayoutChange) onLayoutChange(); };
            noFocus (folder);
            addAndMakeVisible (folder);
        }

        if (kind != MasterK)
        {
            pan.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
            pan.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
            pan.setRange (-1.0, 1.0, 0.01);
            pan.setDoubleClickReturnValue (true, 0.0);
            pan.setPopupDisplayEnabled (true, true, nullptr);
            pan.onValueChange = [this] { if (auto* p = panPtr()) *p = (float) pan.getValue(); };
            noFocus (pan);
            addAndMakeVisible (pan);

            auto setupToggle = [this] (TextButton& btn, const String& text, Colour on, const String& tip)
            {
                btn.setButtonText (text);
                btn.setClickingTogglesState (true);
                btn.setColour (TextButton::buttonOnColourId, on);
                btn.setTooltip (tip);
                noFocus (btn);
                addAndMakeVisible (btn);
            };
            setupToggle (muteB, "M", Colour (0xffd9534f), "Mute");
            muteB.onClick = [this] { if (auto* m = mutePtr()) *m = muteB.getToggleState(); };
            if (kind != BusK)
            {
                setupToggle (soloB, "S", Colour (0xffe0b020), "Solo");
                soloB.onClick = [this] { if (auto* s2 = soloPtr()) *s2 = soloB.getToggleState(); };
            }
        }

        fader.setSliderStyle (Slider::LinearVertical);
        fader.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
        fader.setRange (-60.0, 12.0, 0.1);
        fader.setSkewFactorFromMidPoint (-12.0);
        fader.setDoubleClickReturnValue (true, 0.0);
        fader.onValueChange = [this] { setVolume ((float) fader.getValue()); };
        noFocus (fader);
        addAndMakeVisible (fader);

        db.setJustificationType (Justification::centred);
        db.setFont (FontOptions (11.0f));
        db.setColour (Label::textColourId, shedtheme::dim());
        addAndMakeVisible (db);

        rebuildSends();
        refresh();
    }

    std::function<void()> onLayoutChange;   // folder opened/closed, sends added...

    //--------------------------------------------------------------------------
    // model access
    float* panPtr()  { return kind == TrackK ? &t->pan : kind == SubK ? &so->pan : kind == BusK ? &bus->pan : nullptr; }
    bool* mutePtr()  { return kind == TrackK ? &t->mute : kind == SubK ? &so->mute : kind == BusK ? &bus->mute : nullptr; }
    bool* soloPtr()  { return kind == TrackK ? &t->solo : kind == SubK ? &so->solo : nullptr; }
    int* outputPtr() { return kind == TrackK ? &t->output : kind == SubK ? &so->output : nullptr; }
    std::vector<Send>* sendsPtr() { return kind == TrackK ? &t->sends : kind == SubK ? &so->sends : nullptr; }
    float volume() const
    {
        switch (kind)
        {
            case TrackK:  return t->volumeDb;
            case SubK:    return so->volumeDb;
            case BusK:    return bus->volumeDb;
            case MasterK: return engine.masterGainDb.load();
        }
        return 0.0f;
    }
    void setVolume (float v)
    {
        switch (kind)
        {
            case TrackK:  t->volumeDb = v; break;
            case SubK:    so->volumeDb = v; break;
            case BusK:    bus->volumeDb = v; break;
            case MasterK: engine.masterGainDb = v; break;
        }
        db.setText (dbText (v), dontSendNotification);
    }
    std::vector<PluginSlot>* chainPtr()
    {
        switch (kind)
        {
            case TrackK:  return &t->plugins;
            case SubK:    return &so->fx;
            case BusK:    return &bus->fx;
            case MasterK: return &engine.getMasterFx();
        }
        return nullptr;
    }
    AudioBuffer<float>* chainBuf()
    {
        return kind == SubK ? &so->buf : kind == BusK ? &bus->buf : kind == MasterK ? &engine.getMasterBuffer() : nullptr;
    }
    String title() const
    {
        switch (kind)
        {
            case TrackK:  return t->name;
            case SubK:    return so->name;
            case BusK:    return bus->name;
            case MasterK: return "Master";
        }
        return {};
    }
    String ownerTitle() const { return kind == SubK ? t->name + " / " + so->name : title(); }
    Colour colour() const
    {
        return kind == TrackK || kind == SubK ? t->colour : kind == BusK ? Colour (0xff8a7fd0) : shedtheme::accent();
    }

    static String dbText (float v) { return v <= -59.9f ? String ("-inf") : (v > 0 ? "+" : "") + String (v, 1) + " dB"; }

    //--------------------------------------------------------------------------
    // keep the controls in step with the model (changes made in the arrange view, loading, undo...)
    void refresh()
    {
        name.setText ((kind == SubK ? String (CharPointer_UTF8 ("\xe2\x86\xb3 ")) : String()) + title(), dontSendNotification);
        if (! fader.isMouseButtonDown() && std::abs (fader.getValue() - volume()) > 0.05)
            fader.setValue (volume(), dontSendNotification);
        db.setText (dbText (volume()), dontSendNotification);
        if (auto* p = panPtr()) if (! pan.isMouseButtonDown() && std::abs (pan.getValue() - *p) > 0.005) pan.setValue (*p, dontSendNotification);
        if (auto* m = mutePtr()) muteB.setToggleState (*m, dontSendNotification);
        if (auto* s2 = soloPtr()) soloB.setToggleState (*s2, dontSendNotification);
        if (auto* o = outputPtr()) out.setButtonText (String (CharPointer_UTF8 ("\xe2\x86\x92 ")) + engine.outputName (*o));
        if (folder.isVisible())
            folder.setButtonText ((t->subOutsOpen ? String (CharPointer_UTF8 ("\xe2\x96\xbe ")) : String (CharPointer_UTF8 ("\xe2\x96\xb8 ")))
                                  + String (t->subOuts.size()) + " outs");

        auto* chain = chainPtr();
        const int n = chain != nullptr ? (int) chain->size() : 0;
        if (kind == TrackK && t->type == TrackType::Midi && n > 0 && (*chain)[0].instance != nullptr)
            fx.setButtonText ((*chain)[0].instance->getName() + (n > 1 ? " +" + String (n - 1) : String()));
        else
            fx.setButtonText (n == 0 ? (kind == TrackK && t->type == TrackType::Midi ? "+ Instrument" : "FX") : "FX (" + String (n) + ")");

        if (auto* ss = sendsPtr())
            for (size_t i = 0; i < sendRows.size() && i < ss->size(); ++i)
            {
                auto& row = *sendRows[i];
                auto& sd = (*ss)[i];
                row.label.setText ((sd.pre ? "pre " : "") + engine.outputName (sd.bus), dontSendNotification);
                if (! row.level.isMouseButtonDown() && std::abs (row.level.getValue() - sd.levelDb) > 0.05)
                    row.level.setValue (sd.levelDb, dontSendNotification);
            }
    }

    void updateMeter()
    {
        float l = 0, r = 0;
        switch (kind)
        {
            case TrackK:  l = t->peakL.load(); r = t->peakR.load(); break;   // the arrange view's meters reset these
            case SubK:    l = so->peakL.exchange (0.0f); r = so->peakR.exchange (0.0f); break;
            case BusK:    l = bus->peakL.exchange (0.0f); r = bus->peakR.exchange (0.0f); break;
            case MasterK: l = engine.masterPeakL.load(); r = engine.masterPeakR.load(); break;
        }
        meterL = jmax (l, meterL * 0.85f);
        meterR = jmax (r, meterR * 0.85f);
        repaint (meterArea);
    }

    //--------------------------------------------------------------------------
    struct SendRow : public Component
    {
        Label label;
        Slider level;
        std::function<void (const MouseEvent&)> onRightClick;
        SendRow()
        {
            label.setFont (FontOptions (10.5f));
            label.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (label);
            level.setSliderStyle (Slider::LinearBar);
            level.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
            level.setRange (-60.0, 6.0, 0.1);
            level.setSkewFactorFromMidPoint (-12.0);
            level.setDoubleClickReturnValue (true, 0.0);
            level.setPopupDisplayEnabled (true, true, nullptr);
            level.setTextValueSuffix (" dB");
            noFocus (level);
            addAndMakeVisible (level);
        }
        void resized() override
        {
            auto r = getLocalBounds();
            label.setBounds (r.removeFromTop (12));
            level.setBounds (r.reduced (0, 1));
        }
        void mouseDown (const MouseEvent& e) override { if (e.mods.isPopupMenu() && onRightClick) onRightClick (e); }
    };

    void rebuildSends()
    {
        sendRows.clear();
        auto* ss = sendsPtr();
        if (ss == nullptr) return;
        for (size_t i = 0; i < ss->size(); ++i)
        {
            auto row = std::make_unique<SendRow>();
            row->level.onValueChange = [this, i, r = row.get()]
            {
                if (auto* s2 = sendsPtr()) if (i < s2->size()) (*s2)[i].levelDb = (float) r->level.getValue();
            };
            row->onRightClick = [this, i] (const MouseEvent&) { showSendRowMenu ((int) i); };
            row->level.setTooltip ("Send level. Right-click the name: pre/post fader, remove");
            addAndMakeVisible (*row);
            sendRows.push_back (std::move (row));
        }
        sendAdd.setEnabled (ss->size() < (size_t) maxSends);
    }

    void showSendRowMenu (int i)
    {
        auto* ss = sendsPtr();
        if (ss == nullptr || ! isPositiveAndBelow (i, (int) ss->size())) return;
        PopupMenu m;
        m.addItem (1, "Pre-fader (ignores this channel's volume)", true, (*ss)[(size_t) i].pre);
        m.addItem (2, "Remove send");
        m.showMenuAsync (PopupMenu::Options(), [safe = SafePointer<Strip> (this), i] (int r)
        {
            if (safe == nullptr || r == 0) return;
            auto* s2 = safe->sendsPtr();
            if (s2 == nullptr || ! isPositiveAndBelow (i, (int) s2->size())) return;
            const ScopedLock sl (safe->engine.getLock());
            if (r == 1) (*s2)[(size_t) i].pre = ! (*s2)[(size_t) i].pre;
            if (r == 2) s2->erase (s2->begin() + i);
            if (r == 2 && safe->onLayoutChange) safe->onLayoutChange();
        });
    }

    // bus menu shared by "+ Send" and the output button; returns via callback with a bus index (new bus made if asked)
    void chooseBus (Component& target, bool includeMaster, int current, std::function<void (int)> chosen)
    {
        PopupMenu m;
        if (includeMaster) m.addItem (1, "Master", true, current < 0);
        auto& buses = engine.getBuses();
        for (int i = 0; i < buses.size(); ++i)
            m.addItem (100 + i, buses[i]->name, true, current == i);
        m.addSeparator();
        m.addItem (2, "New bus...");
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (target), [this, chosen, safe = SafePointer<Strip> (this)] (int r)
        {
            if (safe == nullptr || r == 0) return;
            if (r == 1) { chosen (-1); return; }
            if (r >= 100) { chosen (r - 100); return; }
            // new bus: name it after what's feeding it
            auto* bus2 = engine.addBus();
            chosen (engine.getBuses().indexOf (bus2));
        });
    }

    void showOutputMenu()
    {
        auto* o = outputPtr();
        if (o == nullptr) return;
        chooseBus (out, true, *o, [safe = SafePointer<Strip> (this)] (int b)
        {
            if (safe == nullptr) return;
            if (auto* o2 = safe->outputPtr()) *o2 = b;
            safe->refresh();
        });
    }

    void showSendMenu()
    {
        chooseBus (sendAdd, false, -2, [safe = SafePointer<Strip> (this)] (int b)
        {
            if (safe == nullptr || b < 0) return;
            if (auto* ss = safe->sendsPtr())
            {
                const ScopedLock sl (safe->engine.getLock());
                ss->push_back ({ b, -6.0f, false });
            }
            if (safe->onLayoutChange) safe->onLayoutChange();
        });
    }

    //--------------------------------------------------------------------------
    void showFxMenu()
    {
        auto* chain = chainPtr();
        if (chain == nullptr) return;
        PopupMenu m;
        for (int i = 0; i < (int) chain->size(); ++i)
        {
            auto& slot = (*chain)[(size_t) i];
            if (slot.instance == nullptr) continue;
            PopupMenu sub;
            sub.addItem (1000 + i * 10 + 1, "Show editor");
            sub.addItem (1000 + i * 10 + 2, "Bypass", true, slot.bypassed);
            sub.addItem (1000 + i * 10 + 3, "Remove");
            m.addSubMenu (String (i + 1) + ". " + slot.instance->getName(), sub);
        }
        if (! chain->empty()) m.addSeparator();

        const bool wantsInstrument = kind == TrackK && t->type == TrackType::Midi && chain->empty();
        auto types = engine.getKnownPlugins().getTypes();
        if (! (kind == TrackK && t->type == TrackType::Midi))
        {
            Array<PluginDescription> effects;
            for (auto& d : types) if (! d.isInstrument) effects.add (d);
            types = effects;
        }
        PopupMenu add;
        KnownPluginList::addToMenu (add, types, KnownPluginList::sortByManufacturer);
        if (types.isEmpty()) m.addItem (1, "No plugins found - use Options > Plugin Manager to scan", false, false);
        else m.addSubMenu (wantsInstrument ? "Add instrument" : "Add plugin", add);

        if (kind == TrackK && t->type == TrackType::Midi && ! chain->empty())
        {
            m.addSeparator();
            m.addItem (2, "Multiple outputs (one mixer channel per output)", true, ! t->subOuts.isEmpty());
        }

        m.showMenuAsync (PopupMenu::Options().withTargetComponent (fx), [safe = SafePointer<Strip> (this), types] (int r)
        {
            if (safe != nullptr && r != 0) safe->handleFxResult (r, types);
        });
    }

    void handleFxResult (int r, const Array<PluginDescription>& types)
    {
        auto* chain = chainPtr();
        if (chain == nullptr) return;
        if (r == 2) { if (hooks.toggleMultiOut) hooks.toggleMultiOut (*t); return; }

        if (r >= 1000 && r < 1000 + 10 * (int) chain->size())
        {
            const int slot = (r - 1000) / 10, action = (r - 1000) % 10;
            auto* inst = (*chain)[(size_t) slot].instance.get();
            if (action == 1 && hooks.openPlugin) hooks.openPlugin (inst, ownerTitle());
            if (action == 2) (*chain)[(size_t) slot].bypassed = ! (*chain)[(size_t) slot].bypassed;
            if (action == 3)
            {
                if (kind == TrackK && slot == 0 && ! t->subOuts.isEmpty() && hooks.toggleMultiOut)
                    hooks.toggleMultiOut (*t);   // the outputs belong to the instrument being removed
                if (hooks.closePlugin) hooks.closePlugin (inst);
                auto doomed = kind == TrackK ? engine.takePlugin (*t, slot) : engine.takeChainPlugin (*chain, slot);
                doomed.reset();
            }
            refresh();
            return;
        }

        const int idx = KnownPluginList::getIndexChosenByMenu (types, r);
        if (idx < 0) return;
        String err;
        MouseCursor::showWaitCursor();
        AudioPluginInstance* inst = kind == TrackK ? engine.addPlugin (*t, types.getReference (idx), err)
                                                   : engine.addChainPlugin (*chain, *chainBuf(), types.getReference (idx), err);
        MouseCursor::hideWaitCursor();
        if (inst == nullptr)
        {
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Plugin failed to load", err);
            return;
        }
        refresh();
        if (hooks.openPlugin) hooks.openPlugin (inst, ownerTitle());
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu() || e.y > 30) return;
        PopupMenu m;
        if (kind == BusK)
        {
            m.addItem (1, "Rename bus...");
            m.addItem (2, "Delete bus");
        }
        else if (kind == TrackK && t->type == TrackType::Midi && ! t->plugins.empty())
            m.addItem (3, "Multiple outputs (one mixer channel per output)", true, ! t->subOuts.isEmpty());
        if (m.getNumItems() == 0) return;
        m.showMenuAsync (PopupMenu::Options(), [safe = SafePointer<Strip> (this)] (int r)
        {
            if (safe == nullptr || r == 0) return;
            if (r == 1) safe->renameBus();
            if (r == 2 && safe->hooks.removeBus) safe->hooks.removeBus (safe->engine.getBuses().indexOf (safe->bus));
            if (r == 3 && safe->hooks.toggleMultiOut) safe->hooks.toggleMultiOut (*safe->t);
        });
    }

    void mouseDoubleClick (const MouseEvent& e) override { if (kind == BusK && e.y <= 30) renameBus(); }

    void renameBus()
    {
        auto* w = new AlertWindow ("Rename bus", {}, MessageBoxIconType::NoIcon);
        w->addTextEditor ("n", bus->name, "Name");
        w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([safe = SafePointer<Strip> (this), w] (int r)
        {
            if (r == 1 && safe != nullptr)
            {
                auto n = w->getTextEditorContents ("n").trim();
                if (n.isNotEmpty()) safe->bus->name = n;
                safe->refresh();
            }
            delete w;
        }), false);
    }

    //--------------------------------------------------------------------------
    void paint (Graphics& g) override
    {
        auto bg = kind == SubK ? shedtheme::lane() : kind == MasterK ? shedtheme::headerSel() : shedtheme::header();
        g.fillAll (bg);
        g.setColour (colour());
        g.fillRect (0, 0, getWidth(), 4);
        g.setColour (Colours::black.withAlpha (0.35f));
        g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());

        auto drawMeter = [&] (Rectangle<int> b, float v)
        {
            const float dbv = Decibels::gainToDecibels (v, -60.0f);
            const int fill = (int) jmap (dbv, -60.0f, 6.0f, 0.0f, (float) b.getHeight());
            g.setColour (Colour (0xff141418));
            g.fillRect (b);
            g.setColour (v > 1.0f ? Colours::red : (dbv > -6.0f ? Colours::yellow : Colour (0xff4cd964)));
            g.fillRect (b.withTop (b.getBottom() - fill));
        };
        auto m = meterArea;
        drawMeter (m.removeFromLeft (5), meterL);
        m.removeFromLeft (2);
        drawMeter (m.removeFromLeft (5), meterR);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (4);
        r.removeFromTop (4);
        name.setBounds (r.removeFromTop (20));
        if (folder.isVisible()) { folder.setBounds (r.removeFromTop (20)); r.removeFromTop (2); }
        fx.setBounds (r.removeFromTop (22));
        r.removeFromTop (4);

        // sends area: fixed height so faders line up across strips
        auto sendsArea = r.removeFromTop (maxSends * 26 + 22);
        if (kind != MasterK && kind != BusK)
        {
            for (auto& row : sendRows) row->setBounds (sendsArea.removeFromTop (26));
            sendAdd.setBounds (sendsArea.removeFromTop (20));
        }
        r.removeFromTop (4);
        if (out.isVisible()) out.setBounds (r.removeFromTop (22));
        else r.removeFromTop (22);
        r.removeFromTop (4);
        auto panRow = r.removeFromTop (40);
        if (kind != MasterK) pan.setBounds (panRow.withSizeKeepingCentre (40, 40));
        auto ms = r.removeFromTop (22);
        if (kind != MasterK)
        {
            if (kind == BusK) muteB.setBounds (ms.withSizeKeepingCentre (30, 22));
            else
            {
                muteB.setBounds (ms.removeFromLeft (ms.getWidth() / 2).reduced (2, 0));
                soloB.setBounds (ms.reduced (2, 0));
            }
        }
        r.removeFromTop (4);
        db.setBounds (r.removeFromBottom (16));
        meterArea = r.removeFromRight (14).reduced (0, 6);
        fader.setBounds (r);
    }

    Engine& engine;
    MixerHooks& hooks;
    Kind kind;
    Track* t;
    SubOut* so;
    Bus* bus;
    Label name, db;
    TextButton fx, out, folder, sendAdd, muteB, soloB;
    Slider pan, fader;
    std::vector<std::unique_ptr<SendRow>> sendRows;
    Rectangle<int> meterArea;
    float meterL = 0, meterR = 0;
};

//==============================================================================
class MixerPanel : public Component, private Timer, private ChangeListener
{
public:
    MixerPanel (Engine& e, MixerHooks h) : engine (e), hooks (std::move (h))
    {
        addBusB.setButtonText ("+ Bus");
        addBusB.setTooltip ("Add a mix bus (drum bus, reverb, parallel compression...)");
        addBusB.onClick = [this] { engine.addBus(); };
        noFocus (addBusB);
        content.addAndMakeVisible (addBusB);
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (false, true);
        addAndMakeVisible (viewport);
        engine.addChangeListener (this);
        rebuild();
        startTimerHz (30);
        setSize (1000, 620);
    }

    ~MixerPanel() override { engine.removeChangeListener (this); }

    // what the strips depend on; when it changes the strips are rebuilt
    String signature() const
    {
        String s;
        for (auto* t : engine.getTracks())
        {
            s << String::toHexString ((pointer_sized_int) t) << ":" << (int) t->sends.size() << ":" << t->subOuts.size()
              << (t->subOutsOpen ? "o" : "c") << ";";
            for (auto* so : t->subOuts) s << String::toHexString ((pointer_sized_int) so) << ":" << (int) so->sends.size() << ",";
        }
        s << "|";
        for (auto* b : engine.getBuses()) s << String::toHexString ((pointer_sized_int) b) << ";";
        return s;
    }

    void rebuild()
    {
        lastSig = signature();
        strips.clear();
        auto add = [this] (Strip::Kind k, Track* t, SubOut* so, Bus* b, Component* parent)
        {
            auto s = std::make_unique<Strip> (engine, hooks, k, t, so, b);
            SafePointer<MixerPanel> safePanel (this);   // captured outside: MSVC misreads 'this' in nested lambdas
            s->onLayoutChange = [safePanel] { MessageManager::callAsync ([safePanel] { if (safePanel) safePanel->rebuild(); }); };
            parent->addAndMakeVisible (*s);
            strips.push_back (std::move (s));
        };
        for (auto* t : engine.getTracks())
        {
            add (Strip::TrackK, t, nullptr, nullptr, &content);
            if (t->subOutsOpen)
                for (auto* so : t->subOuts) add (Strip::SubK, t, so, nullptr, &content);
        }
        firstBus = (int) strips.size();
        for (auto* b : engine.getBuses()) add (Strip::BusK, nullptr, nullptr, b, &content);
        add (Strip::MasterK, nullptr, nullptr, nullptr, this);
        resized();
    }

    void resized() override
    {
        auto r = getLocalBounds();
        if (! strips.empty()) strips.back()->setBounds (r.removeFromRight (stripW + 8));
        viewport.setBounds (r);
        const int h = r.getHeight() - viewport.getScrollBarThickness();
        int x = 0;
        for (size_t i = 0; i + 1 < strips.size(); ++i)
        {
            if ((int) i == firstBus) x += 10;   // gap between tracks and buses
            strips[i]->setBounds (x, 0, stripW, h);
            x += stripW;
        }
        addBusB.setBounds (x + 8, 8, 64, 26);
        content.setSize (jmax (r.getWidth(), x + 80), h);
    }

    void paint (Graphics& g) override { g.fillAll (shedtheme::window()); }

    void timerCallback() override
    {
        if (signature() != lastSig) { rebuild(); return; }
        for (auto& s : strips) { s->updateMeter(); }
        if (++tick % 6 == 0) for (auto& s : strips) s->refresh();
    }

    void changeListenerCallback (ChangeBroadcaster*) override
    {
        if (signature() != lastSig) rebuild();
        else for (auto& s : strips) s->refresh();
    }

    Engine& engine;
    MixerHooks hooks;
    Viewport viewport;
    Component content;
    TextButton addBusB;
    std::vector<std::unique_ptr<Strip>> strips;
    String lastSig;
    int firstBus = 0, tick = 0;
};

//==============================================================================
MixerWindow::MixerWindow (Engine& e, MixerHooks h)
    : DocumentWindow ("Shed - Mixer", shedtheme::window(), DocumentWindow::closeButton | DocumentWindow::minimiseButton)
{
    setUsingNativeTitleBar (true);
    setContentOwned (new MixerPanel (e, std::move (h)), true);
    setResizable (true, true);
    setResizeLimits (400, 420, 6000, 2000);
    centreWithSize (getWidth(), getHeight());
}

MixerWindow::~MixerWindow() = default;

void MixerWindow::refreshNow()
{
    if (auto* p = dynamic_cast<MixerPanel*> (getContentComponent()))
        if (p->signature() != p->lastSig) p->rebuild();
}
