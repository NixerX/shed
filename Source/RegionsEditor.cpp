#include "Theme.h"
#include "RegionsEditor.h"

using namespace juce;

namespace
{
void setupMulti (TextEditor& e)
{
    e.setMultiLine (true, false);
    e.setReturnKeyStartsNewLine (true);
    e.setScrollbarsShown (true);
    e.setFont (FontOptions (Font::getDefaultMonospacedFontName(), 13.0f, Font::plain));
}

void setupLabel (Label& l, const String& text, Component& parent)
{
    l.setText (text, dontSendNotification);
    l.setColour (Label::textColourId, Colours::lightgrey);
    parent.addAndMakeVisible (l);
}
} // namespace

RegionsEditor::RegionsEditor (Engine& e) : engine (e)
{
    list.setModel (this);
    list.setRowHeight (26);
    addAndMakeVisible (list);
    addAndMakeVisible (addBtn);
    addAndMakeVisible (delBtn);
    addBtn.onClick = [this] { addRegion(); };
    delBtn.onClick = [this] { deleteRegion(); };

    setupLabel (nameL, "Song name", *this);
    setupLabel (startL, "Bar 1 at", *this);
    setupLabel (endL, "Ends at", *this);
    setupLabel (endModeL, "When it ends", *this);
    setupLabel (gapL, "Gap (s)", *this);
    setupLabel (countL, "Count-in", *this);
    setupLabel (tempoL, "Tempo: bar  bpm  signature   (one line per change, e.g. 1  190  4/4)", *this);
    setupLabel (markersL, "Markers: bar  name  [vamp]   (e.g. 17  Chorus)", *this);
    setupLabel (eventsL, "MIDI: bar  PC  channel  program   or   bar  CC  channel  number  value", *this);
    hint.setColour (Label::textColourId, Colours::grey);
    hint.setFont (FontOptions (12.0f));
    hint.setText ("Bar 1 of the song is where its region starts. Bars before 1 (like 0.5) fire as soon as Play is hit in Shed Live.",
                  dontSendNotification);
    addAndMakeVisible (hint);

    for (auto* ed : { &name, &start, &end, &gap, &tempo, &markers, &events })
        addAndMakeVisible (ed);
    setupMulti (tempo); setupMulti (markers); setupMulti (events);
    for (auto* ed : { &name, &start, &end, &gap })
        ed->setMultiLine (false);

    addAndMakeVisible (startPh);
    addAndMakeVisible (endPh);
    startPh.onClick = [this] { setFromPlayhead (true); };
    endPh.onClick = [this] { setFromPlayhead (false); };

    endMode.addItemList ({ "Stop", "Segue (straight into the next)", "Gap (pause, then next)", "Vamp (loop until Continue)" }, 1);
    countIn.addItem ("Shed Live default", 1);
    for (int i = 0; i <= 8; ++i) countIn.addItem (String (i) + (i == 1 ? " bar" : " bars"), i + 2);
    addAndMakeVisible (endMode);
    addAndMakeVisible (countIn);

    auto onEdit = [this] { if (! loading) commit(); };
    for (auto* ed : { &name, &start, &end, &gap, &tempo, &markers })
    {
        ed->onTextChange = onEdit;
        ed->onFocusLost = onEdit;
    }
    events.onTextChange = [this] { if (! loading) { eventsDirty = true; commit(); } };
    events.onFocusLost = [this] { if (! loading) commit(); };
    endMode.onChange = onEdit;
    countIn.onChange = onEdit;

    setSize (900, 640);
    if (! engine.getRegions().empty()) list.selectRow (0);
    show();
}

RegionsEditor::~RegionsEditor() { list.setModel (nullptr); }

void RegionsEditor::paint (Graphics& g) { g.fillAll (shedtheme::panel()); }

void RegionsEditor::resized()
{
    auto r = getLocalBounds().reduced (10);
    auto left = r.removeFromLeft (200);
    auto btns = left.removeFromBottom (30);
    addBtn.setBounds (btns.removeFromLeft (96)); btns.removeFromLeft (6); delBtn.setBounds (btns);
    left.removeFromBottom (6);
    list.setBounds (left);
    r.removeFromLeft (12);

    auto row = [&] (int h = 28) { auto a = r.removeFromTop (h); r.removeFromTop (6); return a; };
    auto a = row();
    nameL.setBounds (a.removeFromLeft (90)); name.setBounds (a.removeFromLeft (260));
    a = row();
    startL.setBounds (a.removeFromLeft (90)); start.setBounds (a.removeFromLeft (120)); a.removeFromLeft (6); startPh.setBounds (a.removeFromLeft (90));
    a.removeFromLeft (20);
    endL.setBounds (a.removeFromLeft (70)); end.setBounds (a.removeFromLeft (120)); a.removeFromLeft (6); endPh.setBounds (a.removeFromLeft (90));
    a = row();
    endModeL.setBounds (a.removeFromLeft (90)); endMode.setBounds (a.removeFromLeft (250)); a.removeFromLeft (14);
    gapL.setBounds (a.removeFromLeft (60)); gap.setBounds (a.removeFromLeft (50)); a.removeFromLeft (14);
    countL.setBounds (a.removeFromLeft (70)); countIn.setBounds (a.removeFromLeft (140));
    hint.setBounds (row (30));

    const int third = r.getHeight() / 3;
    tempoL.setBounds (r.removeFromTop (20));  tempo.setBounds (r.removeFromTop (jmin (110, third - 24))); r.removeFromTop (8);
    markersL.setBounds (r.removeFromTop (20)); markers.setBounds (r.removeFromTop (third - 24)); r.removeFromTop (8);
    eventsL.setBounds (r.removeFromTop (20)); events.setBounds (r);
}

int RegionsEditor::getNumRows() { return (int) engine.getRegions().size(); }

void RegionsEditor::paintListBoxItem (int row, Graphics& g, int w, int h, bool selected)
{
    auto& rs = engine.getRegions();
    if (row < 0 || row >= (int) rs.size()) return;
    if (selected) g.fillAll (Colour (0xffff7a1a).withAlpha (0.35f));
    g.setColour (Colours::white);
    g.setFont (FontOptions (15.0f));
    g.drawText (String (row + 1) + ".  " + rs[(size_t) row].name, 8, 0, w - 12, h, Justification::centredLeft);
}

void RegionsEditor::selectedRowsChanged (int) { show(); }

Region* RegionsEditor::current()
{
    const int row = list.getSelectedRow();
    auto& rs = engine.getRegions();
    return row >= 0 && row < (int) rs.size() ? &rs[(size_t) row] : nullptr;
}

void RegionsEditor::show()
{
    loading = true;
    eventsDirty = false;
    auto* r = current();
    const bool on = r != nullptr;
    for (auto* c : std::initializer_list<Component*> { &name, &start, &end, &gap, &tempo, &markers, &events, &startPh, &endPh, &endMode, &countIn })
        c->setEnabled (on);
    delBtn.setEnabled (on);
    if (r != nullptr)
    {
        name.setText (r->name, dontSendNotification);
        start.setText (songmap::timeToText (r->startSec), dontSendNotification);
        end.setText (r->endSec > r->startSec ? songmap::timeToText (r->endSec) : String(), dontSendNotification);
        end.setTextToShowWhenEmpty ("end of project", Colours::grey);
        gap.setText (String (r->gapSec), dontSendNotification);
        endMode.setSelectedId (r->endMode + 1, dontSendNotification);
        countIn.setSelectedId (r->countInBars < 0 ? 1 : r->countInBars + 2, dontSendNotification);
        tempo.setText (songmap::tempoToText (r->tempo), dontSendNotification);
        markers.setText (songmap::markersToText (r->markers), dontSendNotification);
        events.setText (songmap::eventsToText (*r), dontSendNotification);
    }
    else
    {
        for (auto* e : { &name, &start, &end, &gap, &tempo, &markers, &events }) e->setText ({}, dontSendNotification);
    }
    loading = false;
}

void RegionsEditor::commit()
{
    auto* r = current();
    if (r == nullptr) return;
    r->name = name.getText().trim().isEmpty() ? String ("Song") : name.getText().trim();
    r->startSec = jmax (0.0, songmap::timeFromText (start.getText()));
    r->endSec = end.getText().trim().isEmpty() ? 0.0 : songmap::timeFromText (end.getText());
    r->gapSec = jmax (0.0, gap.getText().getDoubleValue());
    r->endMode = jlimit (0, 3, endMode.getSelectedId() - 1);
    r->countInBars = countIn.getSelectedId() <= 1 ? -1 : countIn.getSelectedId() - 2;
    r->tempo = songmap::tempoFromText (tempo.getText());
    r->markers = songmap::markersFromText (markers.getText());
    if (eventsDirty)
    {
        r->events = songmap::eventsFromText (*r, events.getText());
        eventsDirty = false;
    }
    list.repaint();
    engine.sendChangeMessage();   // repaint the ruler
}

void RegionsEditor::addRegion()
{
    Region r;
    r.name = "Song " + String ((int) engine.getRegions().size() + 1);
    r.startSec = engine.getPlayPosition() / engine.getSampleRate();
    r.tempo[0].bpm = engine.getBpm();
    engine.getRegions().push_back (r);
    list.updateContent();
    list.selectRow ((int) engine.getRegions().size() - 1);
    engine.sendChangeMessage();
}

void RegionsEditor::deleteRegion()
{
    const int row = list.getSelectedRow();
    auto& rs = engine.getRegions();
    if (row < 0 || row >= (int) rs.size()) return;
    rs.erase (rs.begin() + row);
    list.updateContent();
    list.selectRow (jmin (row, (int) rs.size() - 1));
    show();
    engine.sendChangeMessage();
}

void RegionsEditor::setFromPlayhead (bool isStart)
{
    auto* r = current();
    if (r == nullptr) return;
    const double s = engine.getPlayPosition() / engine.getSampleRate();
    (isStart ? start : end).setText (songmap::timeToText (s), dontSendNotification);
    commit();
}

//==============================================================================
namespace
{
class EditorWindow : public DocumentWindow
{
public:
    EditorWindow (Engine& e) : DocumentWindow ("Songs & Markers", shedtheme::panel(), DocumentWindow::closeButton)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (new RegionsEditor (e), true);
        setResizable (true, false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }
    void closeButtonPressed() override { delete this; }
};
}

namespace { Component::SafePointer<DocumentWindow> openWin; }

void RegionsEditor::openWindow (Engine& e, int selectRegion)
{
    if (openWin == nullptr) openWin = new EditorWindow (e);
    else openWin->toFront (true);
    if (auto* ed = dynamic_cast<RegionsEditor*> (openWin->getContentComponent()))
    {
        ed->list.updateContent();
        if (selectRegion >= 0) ed->list.selectRow (selectRegion);
        ed->show();
    }
}

void RegionsEditor::refresh()
{
    if (openWin != nullptr)
        if (auto* ed = dynamic_cast<RegionsEditor*> (openWin->getContentComponent()))
            ed->reloadFromEngine();
}

void RegionsEditor::reloadFromEngine()
{
    list.updateContent();
    if (list.getSelectedRow() >= getNumRows()) list.selectRow (getNumRows() - 1);
    list.repaint();
    show();
}

void RegionsEditor::closeWindow() { if (openWin != nullptr) delete openWin.getComponent(); }
