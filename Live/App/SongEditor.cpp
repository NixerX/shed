#include "SongEditor.h"
#include "Analysis.h"

using namespace shedlive;

namespace
{
const juce::Colour bg (0xff16171a), section (0xffff7a1a), text (0xffe8e8e8), dim (0xff8a8d96),
                   amber (0xffffb020), green (0xff3ddc84);

void setupEditor (juce::TextEditor& t, const juce::String& value, const juce::String& hint = {})
{
    t.setText (value, juce::dontSendNotification);
    t.setTextToShowWhenEmpty (hint, dim);
    t.setSelectAllWhenFocused (true);
}

juce::String num (double v, int decimals = 3)
{
    auto s = juce::String (v, decimals);
    if (s.containsChar ('.'))
        s = s.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    return s;
}


int g_outputCount = 0;

// Editable dropdown of the interface's outputs: pick one, or type something like "3-4" or "17".
void setupOutBox (juce::ComboBox& b, const juce::String& value, const juce::String& hint)
{
    b.setEditableText (true);
    b.setTextWhenNothingSelected (hint);
    int id = 1;
    for (int i = 1; i <= g_outputCount; ++i)      b.addItem (juce::String (i), id++);
    for (int i = 1; i + 1 <= g_outputCount; i += 2) b.addItem (juce::String (i) + "-" + juce::String (i + 1), id++);
    b.setText (value, juce::dontSendNotification);
}

const char* pulseNames[] = { "Quarter", "Eighth", "Dotted quarter", "Half" };
} // namespace

//==============================================================================
void SongEditor::setOutputCount (int n) { g_outputCount = n; }
int SongEditor::outputCount() { return g_outputCount; }
void SongEditor::fillOutBox (juce::ComboBox& b, const juce::String& v, const juce::String& h) { b.clear (juce::dontSendNotification); setupOutBox (b, v, h); }

struct SongEditor::TempoRow : public juce::Component
{
    juce::TextEditor bar, bpm, sig;
    juce::ComboBox pulse;
    juce::TextButton del { "X" };
    std::function<void()> onDelete, onChange;

    explicit TempoRow (const TempoSegment& s)
    {
        setupEditor (bar, juce::String (s.bar), "bar");
        setupEditor (bpm, num (s.bpm), "bpm");
        setupEditor (sig, juce::String (s.num) + "/" + juce::String (s.den), "4/4");
        for (int i = 0; i < 4; ++i) pulse.addItem (pulseNames[i], i + 1);
        pulse.setSelectedId ((int) s.pulse + 1, juce::dontSendNotification);
        sig.onFocusLost = sig.onReturnKey = [this]
        {
            auto t = read();
            pulse.setSelectedId ((int) defaultPulseFor (t.num, t.den) + 1, juce::dontSendNotification);
        };
        del.onClick = [this] { if (onDelete) onDelete(); };
        for (auto* c : std::initializer_list<juce::Component*> { &bar, &bpm, &sig, &pulse, &del })
            addAndMakeVisible (c);
    }
    TempoSegment read() const
    {
        TempoSegment s;
        s.bar = juce::jmax (1, bar.getText().getIntValue());
        s.bpm = juce::jlimit (10.0, 999.0, bpm.getText().getDoubleValue() > 0 ? bpm.getText().getDoubleValue() : 120.0);
        auto t = sig.getText();
        s.num = juce::jlimit (1, 32, t.upToFirstOccurrenceOf ("/", false, false).getIntValue() > 0
                                         ? t.upToFirstOccurrenceOf ("/", false, false).getIntValue() : 4);
        s.den = t.containsChar ('/') ? juce::jmax (1, t.fromFirstOccurrenceOf ("/", false, false).getIntValue()) : 4;
        s.pulse = (Pulse) juce::jlimit (0, 3, pulse.getSelectedId() - 1);
        return s;
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (0, 2);
        bar.setBounds (r.removeFromLeft (70)); r.removeFromLeft (6);
        bpm.setBounds (r.removeFromLeft (80)); r.removeFromLeft (6);
        sig.setBounds (r.removeFromLeft (70)); r.removeFromLeft (6);
        pulse.setBounds (r.removeFromLeft (150)); r.removeFromLeft (6);
        del.setBounds (r.removeFromLeft (30));
    }
};

struct SongEditor::StemRow : public juce::Component
{
    juce::TextEditor name, gain;
    juce::ComboBox out;
    juce::Label file;
    juce::Slider fader { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::ToggleButton mute { "Mute" }, pad { "Pad -12" };
    juce::TextButton del { "X" };
    juce::String filePath;   // relative to the song folder, or absolute for a stem just added
    std::function<void()> onDelete;

    explicit StemRow (const StemDef& d) : filePath (d.file)
    {
        setupEditor (name, d.name, "name");
        setupOutBox (out, outsToString (d.outs) == "-" ? juce::String() : outsToString (d.outs), "out");
        setupEditor (gain, num (d.gainDb, 1), "0");
        file.setText (juce::File::createFileWithoutCheckingPath (d.file).getFileName(), juce::dontSendNotification);
        file.setColour (juce::Label::textColourId, dim);
        mute.setToggleState (d.mute, juce::dontSendNotification);
        pad.setToggleState (d.pad, juce::dontSendNotification);
        // +-6 dB fader for the quick moves, the box for exact values, Pad for the big cut
        fader.setRange (-6.0, 6.0, 0.1);
        fader.setDoubleClickReturnValue (true, 0.0);
        fader.setValue (juce::jlimit (-6.0, 6.0, (double) d.gainDb), juce::dontSendNotification);
        fader.onValueChange = [this] { gain.setText (num (fader.getValue(), 1), juce::dontSendNotification); };
        gain.onTextChange = [this]
        {
            fader.setValue (juce::jlimit (-6.0, 6.0, gain.getText().getDoubleValue()), juce::dontSendNotification);
        };
        del.onClick = [this] { if (onDelete) onDelete(); };
        for (auto* c : std::initializer_list<juce::Component*> { &name, &file, &out, &fader, &gain, &pad, &mute, &del })
            addAndMakeVisible (c);
    }
    StemDef read() const
    {
        StemDef d;
        d.name = name.getText().trim();
        d.file = filePath;
        d.outs = outsFromString (out.getText());
        d.gainDb = (float) gain.getText().getDoubleValue();
        d.mute = mute.getToggleState();
        d.pad = pad.getToggleState();
        return d;
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (0, 2);
        name.setBounds (r.removeFromLeft (140)); r.removeFromLeft (4);
        file.setBounds (r.removeFromLeft (130)); r.removeFromLeft (4);
        out.setBounds (r.removeFromLeft (54)); r.removeFromLeft (4);
        fader.setBounds (r.removeFromLeft (150)); r.removeFromLeft (4);
        gain.setBounds (r.removeFromLeft (48)); r.removeFromLeft (4);
        pad.setBounds (r.removeFromLeft (82)); r.removeFromLeft (2);
        mute.setBounds (r.removeFromLeft (62)); r.removeFromLeft (4);
        del.setBounds (r.removeFromLeft (30));
    }
};

struct SongEditor::MarkerRow : public juce::Component
{
    juce::TextEditor bar, name;
    juce::ToggleButton vamp { "Vamp (loop until Continue)" };
    juce::TextButton del { "X" };
    juce::String cueFile;
    std::function<void()> onDelete;

    explicit MarkerRow (const MarkerDef& m) : cueFile (m.cueFile)
    {
        setupEditor (bar, num (m.bar, 2), "bar");
        setupEditor (name, m.name, "Verse, Chorus...");
        vamp.setToggleState (m.vamp, juce::dontSendNotification);
        del.onClick = [this] { if (onDelete) onDelete(); };
        for (auto* c : std::initializer_list<juce::Component*> { &bar, &name, &vamp, &del })
            addAndMakeVisible (c);
    }
    MarkerDef read() const
    {
        MarkerDef m;
        m.bar = juce::jmax (1.0, bar.getText().getDoubleValue());
        m.name = name.getText().trim();
        m.vamp = vamp.getToggleState();
        m.cueFile = cueFile;
        return m;
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (0, 2);
        bar.setBounds (r.removeFromLeft (70)); r.removeFromLeft (6);
        name.setBounds (r.removeFromLeft (220)); r.removeFromLeft (6);
        vamp.setBounds (r.removeFromLeft (230)); r.removeFromLeft (6);
        del.setBounds (r.removeFromLeft (30));
    }
};

//==============================================================================
class SongEditor::Content : public juce::Component
{
public:
    // song
    juce::TextEditor name, gap, warnSec, alertSec;
    juce::ComboBox endBox, countIn, clockBox;
    // tempo
    juce::OwnedArray<TempoRow> tempoRows;
    juce::TextButton addTempo { "+ Tempo / time change" }, detect { "Detect tempo" }, times2 { "x2" }, div2 { "/2" };
    // bar 1
    juce::TextEditor startOffset;
    juce::TextButton findBar1 { "Find bar 1" };
    juce::OwnedArray<juce::TextButton> nudges;
    // stems
    juce::OwnedArray<StemRow> stemRows;
    juce::TextButton addStems { "+ Add stems" };
    // markers
    juce::OwnedArray<MarkerRow> markerRows;
    juce::TextButton addMarker { "+ Marker" };
    // click
    juce::ComboBox clickMode, clickPattern;
    juce::TextEditor clickGain, accentHz, beatHz;
    juce::ComboBox clickOut, cueOut, clickOut2, clickPattern2;
    juce::TextEditor clickGain2;
    juce::Slider clickFader { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox },
                 clickFader2 { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::ToggleButton secondary { "Secondary click" };
    juce::ToggleButton accentOne { "Accent beat 1" }, accentPulse { "Quieter subdivisions" };
    juce::Label clickFile;
    juce::TextButton chooseClickFile { "Click file..." };
    juce::String clickFilePath;
    // midi
    juce::Label midiFile;
    juce::TextButton chooseMidi { "MIDI file..." }, clearMidi { "Clear" };
    juce::String midiFilePath;
    juce::OwnedArray<juce::ComboBox> routes;

    struct Heading { juce::String text; int y; };
    std::vector<Heading> headings;
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> labels;

    void paint (juce::Graphics& g) override
    {
        g.setFont (juce::FontOptions (17.0f, juce::Font::bold));
        g.setColour (section);
        for (auto& h : headings)
            g.drawText (h.text, 12, h.y, getWidth() - 24, 24, juce::Justification::centredLeft);
        g.setFont (juce::FontOptions (14.0f));
        g.setColour (dim);
        for (auto& l : labels)
            g.drawText (l.first, l.second, juce::Justification::centredLeft);
    }
};

//==============================================================================
SongEditor::SongEditor (juce::AudioFormatManager& fm, SongDef def, bool newSong, juce::StringArray outs)
    : formats (fm), original (std::move (def)), isNew (newSong), midiOuts (std::move (outs))
{
    content = std::make_unique<Content>();
    auto& c = *content;

    for (auto* e : { &c.name, &c.gap, &c.warnSec, &c.alertSec, &c.startOffset, &c.clickGain, &c.accentHz, &c.beatHz, &c.clickGain2 })
        c.addAndMakeVisible (e);
    for (auto* e : { &c.clickOut, &c.cueOut, &c.clickOut2, &c.clickPattern2 })
        c.addAndMakeVisible (e);
    c.addAndMakeVisible (c.clickFader); c.addAndMakeVisible (c.clickFader2); c.addAndMakeVisible (c.secondary);
    for (auto* b : { &c.addTempo, &c.detect, &c.times2, &c.div2, &c.findBar1, &c.addStems, &c.addMarker,
                     &c.chooseClickFile, &c.chooseMidi, &c.clearMidi })
        c.addAndMakeVisible (b);
    for (auto* b : { &c.endBox, &c.clickMode, &c.clickPattern, &c.countIn, &c.clockBox })
        c.addAndMakeVisible (b);
    c.countIn.addItem ("Default", 1);
    for (int i = 0; i <= 8; ++i) c.countIn.addItem (juce::String (i) + (i == 1 ? " bar" : " bars"), i + 2);
    c.clockBox.addItemList ({ "Default (Settings)", "Off for this song" }, 1);
    c.addAndMakeVisible (c.accentOne);
    c.addAndMakeVisible (c.accentPulse);
    c.addAndMakeVisible (c.clickFile);
    c.addAndMakeVisible (c.midiFile);
    c.clickFile.setColour (juce::Label::textColourId, dim);
    c.midiFile.setColour (juce::Label::textColourId, dim);

    c.endBox.addItemList ({ "Stop and wait", "Segue into next", "Gap, then next", "Vamp last section" }, 1);
    c.clickMode.addItemList ({ "Generated", "Audio file", "Off" }, 1);
    c.clickPattern.addItemList ({ "Auto (every denominator note)", "1 per beat", "2 per beat", "3 per beat", "4 per beat" }, 1);

    const std::pair<const char*, double> nudgeDefs[] = { { "-bar", -1e9 }, { "-beat", -1e8 }, { "-10ms", -0.010 }, { "-1ms", -0.001 },
                                                         { "+1ms", 0.001 }, { "+10ms", 0.010 }, { "+beat", 1e8 }, { "+bar", 1e9 } };
    for (auto& n : nudgeDefs)
    {
        auto* b = c.nudges.add (new juce::TextButton (n.first));
        const double amount = n.second;
        b->onClick = [this, amount]
        {
            if (std::abs (amount) >= 1e9)      nudge ((amount > 0 ? 1 : -1) * barSeconds());
            else if (std::abs (amount) >= 1e8) nudge ((amount > 0 ? 1 : -1) * pulseSeconds());
            else                               nudge (amount);
        };
        c.addAndMakeVisible (b);
    }

    for (int ch = 0; ch < 16; ++ch)
    {
        auto* box = c.routes.add (new juce::ComboBox());
        box->addItem ("(default)", 1);
        for (int i = 0; i < midiOuts.size(); ++i)
            box->addItem (midiOuts[i], i + 2);
        c.addAndMakeVisible (box);
    }

    c.addTempo.onClick = [this]
    {
        auto last = content->tempoRows.isEmpty() ? TempoSegment {} : content->tempoRows.getLast()->read();
        last.bar += 8;
        auto* row = content->tempoRows.add (new TempoRow (last));
        row->onDelete = [this, row] { content->tempoRows.removeObject (row); layoutContent(); };
        content->addAndMakeVisible (row);
        layoutContent();
    };
    c.times2.onClick = [this] { if (auto* r = content->tempoRows.getFirst()) r->bpm.setText (num (r->read().bpm * 2.0)); };
    c.div2.onClick   = [this] { if (auto* r = content->tempoRows.getFirst()) r->bpm.setText (num (r->read().bpm / 2.0)); };
    c.detect.onClick = [this] { detectTempo(); };
    c.findBar1.onClick = [this] { findBarOne(); };
    c.addMarker.onClick = [this]
    {
        MarkerDef m;
        m.bar = content->markerRows.isEmpty() ? 1.0 : content->markerRows.getLast()->read().bar + 8;
        auto* row = content->markerRows.add (new MarkerRow (m));
        row->onDelete = [this, row] { content->markerRows.removeObject (row); layoutContent(); };
        content->addAndMakeVisible (row);
        layoutContent();
    };
    c.addStems.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Add stems", original.folder, formats.getWildcardForAllFormats());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::canSelectMultipleItems,
                              [this] (const juce::FileChooser& fc) { addStemFiles (fc.getResults()); });
    };
    c.chooseClickFile.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Click audio file", original.folder, formats.getWildcardForAllFormats());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  if (! fc.getResult().existsAsFile()) return;
                                  content->clickFilePath = fc.getResult().getFullPathName();
                                  content->clickFile.setText (fc.getResult().getFileName(), juce::dontSendNotification);
                                  content->clickMode.setSelectedId (2);
                              });
    };
    c.chooseMidi.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("MIDI file for this song", original.folder, "*.mid;*.midi");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  if (! fc.getResult().existsAsFile()) return;
                                  content->midiFilePath = fc.getResult().getFullPathName();
                                  content->midiFile.setText (fc.getResult().getFileName(), juce::dontSendNotification);
                              });
    };
    c.clearMidi.onClick = [this]
    {
        content->midiFilePath.clear();
        content->midiFile.setText ("(none)", juce::dontSendNotification);
    };

    viewport.setViewedComponent (content.get(), false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);
    addAndMakeVisible (saveBtn);
    addAndMakeVisible (cancelBtn);
    addAndMakeVisible (status);
    saveBtn.setColour (juce::TextButton::buttonColourId, green.withMultipliedBrightness (0.55f));
    saveBtn.onClick = [this] { save(); };
    cancelBtn.onClick = [this] { close(); };

    load (original);
    setSize (860, 760);

    if (isNew)
    {
        setStatus ("New song: checking the tempo and where bar 1 is...");
        detectTempo();
    }
}

SongEditor::~SongEditor()
{
    *alive = false;
}

//==============================================================================
void SongEditor::load (const SongDef& d)
{
    auto& c = *content;
    setupEditor (c.name, d.name, "Song name");
    c.endBox.setSelectedId ((int) d.end + 1, juce::dontSendNotification);
    setupEditor (c.gap, num (d.gapSeconds, 1), "5");
    c.countIn.setSelectedId (d.countInBars < 0 ? 1 : d.countInBars + 2, juce::dontSendNotification);
    c.clockBox.setSelectedId (d.midiClockOff ? 2 : 1, juce::dontSendNotification);
    setupEditor (c.warnSec, d.warnSec >= 0 ? num (d.warnSec, 1) : juce::String(), "default");
    setupEditor (c.alertSec, d.alertSec >= 0 ? num (d.alertSec, 1) : juce::String(), "default");
    setupEditor (c.startOffset, num (d.startOffsetSec, 4), "0");

    c.tempoRows.clear();
    for (auto& t : d.tempo)
    {
        auto* row = c.tempoRows.add (new TempoRow (t));
        row->onDelete = [this, row]
        {
            if (content->tempoRows.size() > 1) { content->tempoRows.removeObject (row); layoutContent(); }
        };
        c.addAndMakeVisible (row);
    }

    c.stemRows.clear();
    for (auto& s : d.stems)
    {
        auto* row = c.stemRows.add (new StemRow (s));
        row->onDelete = [this, row] { content->stemRows.removeObject (row); layoutContent(); };
        c.addAndMakeVisible (row);
    }

    c.markerRows.clear();
    for (auto& m : d.markers)
    {
        auto* row = c.markerRows.add (new MarkerRow (m));
        row->onDelete = [this, row] { content->markerRows.removeObject (row); layoutContent(); };
        c.addAndMakeVisible (row);
    }

    c.clickMode.setSelectedId (d.click.mode == ClickDef::Mode::File ? 2 : d.click.mode == ClickDef::Mode::Off ? 3 : 1,
                               juce::dontSendNotification);
    c.clickPattern.setSelectedId (juce::jlimit (0, 4, d.click.subdiv) + 1, juce::dontSendNotification);
    c.clickOut.clear (juce::dontSendNotification); c.cueOut.clear (juce::dontSendNotification); c.clickOut2.clear (juce::dontSendNotification);
    setupOutBox (c.clickOut, d.click.outs.empty() ? juce::String() : outsToString (d.click.outs), "default");
    setupOutBox (c.cueOut, d.cueOuts.empty() ? juce::String() : outsToString (d.cueOuts), "with click");
    setupOutBox (c.clickOut2, d.click.outs2.empty() ? juce::String() : outsToString (d.click.outs2), "same as main");
    setupEditor (c.clickGain, num (d.click.gainDb, 1), "-6");
    setupEditor (c.clickGain2, num (d.click.gainDb2, 1), "-12");
    for (auto [fader, box] : { std::pair<juce::Slider*, juce::TextEditor*> { &c.clickFader, &c.clickGain }, { &c.clickFader2, &c.clickGain2 } })
    {
        fader->setRange (-6.0, 6.0, 0.1);
        fader->setDoubleClickReturnValue (true, 0.0);
        fader->setValue (juce::jlimit (-6.0, 6.0, box->getText().getDoubleValue()), juce::dontSendNotification);
        fader->onValueChange = [fader, box] { box->setText (num (fader->getValue(), 1), juce::dontSendNotification); };
        box->onTextChange = [fader, box] { fader->setValue (juce::jlimit (-6.0, 6.0, box->getText().getDoubleValue()), juce::dontSendNotification); };
    }
    c.secondary.setToggleState (d.click.secondary, juce::dontSendNotification);
    c.clickPattern2.clear (juce::dontSendNotification);
    c.clickPattern2.addItemList ({ "Auto", "1 per beat", "2 per beat", "3 per beat", "4 per beat" }, 1);
    c.clickPattern2.setSelectedId (juce::jlimit (0, 4, d.click.subdiv2) + 1, juce::dontSendNotification);
    setupEditor (c.accentHz, num (d.click.accentHz, 0), "1600");
    setupEditor (c.beatHz, num (d.click.beatHz, 0), "1100");
    c.accentOne.setToggleState (d.click.accentOne, juce::dontSendNotification);
    c.accentPulse.setToggleState (d.click.accentPulse, juce::dontSendNotification);
    c.clickFilePath = d.click.file;
    c.clickFile.setText (d.click.file.isEmpty() ? juce::String ("(no click file)") : juce::File::createFileWithoutCheckingPath (d.click.file).getFileName(),
                         juce::dontSendNotification);

    c.midiFilePath = d.midiFile;
    c.midiFile.setText (d.midiFile.isEmpty() ? juce::String ("(none)") : juce::File::createFileWithoutCheckingPath (d.midiFile).getFileName(),
                        juce::dontSendNotification);
    for (int ch = 0; ch < 16; ++ch)
    {
        const auto& r = d.midiRoutes[(size_t) ch];
        auto* box = c.routes[ch];
        if (r.isNotEmpty() && ! midiOuts.contains (r))
            box->addItem (r + " (not connected)", 1000 + ch);
        const int idx = midiOuts.indexOf (r);
        box->setSelectedId (r.isEmpty() ? 1 : idx >= 0 ? idx + 2 : 1000 + ch, juce::dontSendNotification);
    }
    layoutContent();
}

SongDef SongEditor::collect() const
{
    auto d = original;
    auto& c = *content;
    d.name = c.name.getText().trim();
    d.end = (EndMode) juce::jlimit (0, 3, c.endBox.getSelectedId() - 1);
    d.gapSeconds = juce::jmax (0.0, c.gap.getText().getDoubleValue());
    d.countInBars = c.countIn.getSelectedId() <= 1 ? -1 : c.countIn.getSelectedId() - 2;
    d.midiClockOff = c.clockBox.getSelectedId() == 2;
    d.warnSec = c.warnSec.getText().trim().isEmpty() ? -1.0 : juce::jmax (0.0, c.warnSec.getText().getDoubleValue());
    d.alertSec = c.alertSec.getText().trim().isEmpty() ? -1.0 : juce::jmax (0.0, c.alertSec.getText().getDoubleValue());
    d.startOffsetSec = c.startOffset.getText().getDoubleValue();

    d.tempo.clear();
    for (auto* r : c.tempoRows) d.tempo.push_back (r->read());
    if (d.tempo.empty()) d.tempo.push_back ({});

    d.stems.clear();
    for (auto* r : c.stemRows) d.stems.push_back (r->read());
    d.markers.clear();
    for (auto* r : c.markerRows) d.markers.push_back (r->read());
    std::sort (d.markers.begin(), d.markers.end(), [] (auto& a, auto& b) { return a.bar < b.bar; });

    const int mode = c.clickMode.getSelectedId();
    d.click.mode = mode == 2 ? ClickDef::Mode::File : mode == 3 ? ClickDef::Mode::Off : ClickDef::Mode::Generate;
    d.click.subdiv = juce::jmax (0, c.clickPattern.getSelectedId() - 1);
    d.click.outs = outsFromString (c.clickOut.getText());
    d.cueOuts = outsFromString (c.cueOut.getText());
    d.click.gainDb = (float) c.clickGain.getText().getDoubleValue();
    d.click.secondary = c.secondary.getToggleState();
    d.click.outs2 = outsFromString (c.clickOut2.getText());
    d.click.gainDb2 = (float) c.clickGain2.getText().getDoubleValue();
    d.click.subdiv2 = juce::jmax (0, c.clickPattern2.getSelectedId() - 1);
    d.click.accentHz = (float) juce::jlimit (100.0, 8000.0, c.accentHz.getText().getDoubleValue() > 0 ? c.accentHz.getText().getDoubleValue() : 1600.0);
    d.click.beatHz = (float) juce::jlimit (100.0, 8000.0, c.beatHz.getText().getDoubleValue() > 0 ? c.beatHz.getText().getDoubleValue() : 1100.0);
    d.click.accentOne = c.accentOne.getToggleState();
    d.click.accentPulse = c.accentPulse.getToggleState();
    d.click.file = c.clickFilePath;
    d.midiFile = c.midiFilePath;

    for (int ch = 0; ch < 16; ++ch)
    {
        const int id = c.routes[ch]->getSelectedId();
        d.midiRoutes[(size_t) ch] = id >= 2 && id < 1000 ? midiOuts[id - 2]
                                  : id >= 1000 ? original.midiRoutes[(size_t) ch] : juce::String();
    }
    return d;
}

//==============================================================================
void SongEditor::layoutContent()
{
    auto& c = *content;
    c.headings.clear();
    c.labels.clear();
    const int w = juce::jmax (600, viewport.getMaximumVisibleWidth());
    int y = 8;
    const int rowH = 32, x0 = 12;

    auto heading = [&] (const juce::String& t) { y += 6; c.headings.push_back ({ t, y }); y += 28; };
    auto label = [&] (const juce::String& t, int x, int width) { c.labels.push_back ({ t, { x, y, width, rowH } }); };
    auto place = [&] (juce::Component& comp, int x, int width) { comp.setBounds (x, y + 2, width, rowH - 4); };

    heading ("Song");
    label ("Name", x0, 60);           place (c.name, x0 + 60, 300);
    label ("Count-in", x0 + 380, 70); place (c.countIn, x0 + 450, 110);
    y += rowH;
    label ("Ends", x0, 60);           place (c.endBox, x0 + 60, 200);
    label ("Gap (s)", x0 + 280, 60);  place (c.gap, x0 + 340, 60);
    label ("MIDI clock", x0 + 420, 80); place (c.clockBox, x0 + 500, 160);
    y += rowH;
    label ("Countdown ring: yellow at (s)", x0, 200); place (c.warnSec, x0 + 200, 60);
    label ("red at (s)", x0 + 280, 80);  place (c.alertSec, x0 + 350, 60);
    y += rowH;

    heading ("Tempo and time signature");
    label ("From bar", x0, 70); label ("BPM", x0 + 76, 80); label ("Time sig", x0 + 162, 70); label ("Count the beat as", x0 + 238, 150);
    y += 22;
    for (auto* r : c.tempoRows) { r->setBounds (x0, y, w - 24, rowH); y += rowH; }
    place (c.addTempo, x0, 190);
    place (c.detect, x0 + 200, 120);
    place (c.times2, x0 + 330, 40);
    place (c.div2, x0 + 376, 40);
    y += rowH;

    heading ("Where bar 1 is in the audio");
    label ("Bar 1 at (s)", x0, 90);   place (c.startOffset, x0 + 90, 90);
    place (c.findBar1, x0 + 190, 100);
    y += rowH;
    {
        int x = x0;
        for (auto* b : c.nudges) { place (*b, x, 58); x += 62; }
    }
    y += rowH;

    heading ("Stems");
    label ("Name", x0, 140); label ("File", x0 + 144, 130); label ("Out", x0 + 278, 54); label ("Level (-6..+6, double-click = 0)", x0 + 336, 200);
    y += 22;
    for (auto* r : c.stemRows) { r->setBounds (x0, y, w - 24, rowH); y += rowH; }
    place (c.addStems, x0, 120);
    y += rowH;

    heading ("Markers");
    for (auto* r : c.markerRows) { r->setBounds (x0, y, w - 24, rowH); y += rowH; }
    place (c.addMarker, x0, 100);
    y += rowH;

    heading ("Click and cues");
    label ("Click", x0, 50);          place (c.clickMode, x0 + 50, 130);
    label ("Out", x0 + 196, 36);      place (c.clickOut, x0 + 232, 80);
    place (c.clickFader, x0 + 320, 150);
    place (c.clickGain, x0 + 474, 50);
    label ("Cues out", x0 + 540, 70); place (c.cueOut, x0 + 610, 80);
    y += rowH;
    place (c.secondary, x0, 130);
    label ("Out", x0 + 196, 36);      place (c.clickOut2, x0 + 232, 80);
    place (c.clickFader2, x0 + 320, 150);
    place (c.clickGain2, x0 + 474, 50);
    place (c.clickPattern2, x0 + 540, 150);
    y += rowH;
    label ("Pattern", x0, 60);        place (c.clickPattern, x0 + 60, 240);
    place (c.accentOne, x0 + 312, 130);
    place (c.accentPulse, x0 + 446, 180);
    y += rowH;
    label ("Accent Hz", x0, 76);      place (c.accentHz, x0 + 76, 64);
    label ("Beat Hz", x0 + 156, 60);  place (c.beatHz, x0 + 216, 64);
    place (c.chooseClickFile, x0 + 300, 110);
    place (c.clickFile, x0 + 416, 260);
    y += rowH;

    heading ("MIDI");
    place (c.chooseMidi, x0, 100);
    place (c.clearMidi, x0 + 106, 60);
    place (c.midiFile, x0 + 172, 300);
    y += rowH;
    label ("Per-channel routing for this song (default = the map in Settings):", x0, 500);
    y += rowH;
    const int colW = (w - 24) / 4;
    for (int ch = 0; ch < 16; ++ch)
    {
        const int col = ch % 4;
        if (ch > 0 && col == 0) y += rowH;
        label ("Ch " + juce::String (ch + 1), x0 + col * colW, 44);
        place (*c.routes[ch], x0 + col * colW + 44, colW - 52);
    }
    y += rowH + 16;

    c.setSize (w, y);
    c.repaint();
}

void SongEditor::resized()
{
    auto r = getLocalBounds();
    auto bottom = r.removeFromBottom (48).reduced (10, 8);
    saveBtn.setBounds (bottom.removeFromRight (110));
    bottom.removeFromRight (8);
    cancelBtn.setBounds (bottom.removeFromRight (90));
    status.setBounds (bottom);
    viewport.setBounds (r);
    layoutContent();
}

void SongEditor::paint (juce::Graphics& g)
{
    g.fillAll (bg);
}

void SongEditor::setStatus (const juce::String& s, bool warn)
{
    status.setText (s, juce::dontSendNotification);
    status.setColour (juce::Label::textColourId, warn ? amber : text);
}

//==============================================================================
double SongEditor::pulseSeconds() const
{
    auto t = content->tempoRows.isEmpty() ? TempoSegment {} : content->tempoRows.getFirst()->read();
    return 60.0 / t.bpm;
}

double SongEditor::barSeconds() const
{
    auto t = content->tempoRows.isEmpty() ? TempoSegment {} : content->tempoRows.getFirst()->read();
    const double quarterSec = 60.0 / (t.bpm * pulseQuarters (t.pulse));
    return quarterSec * (4.0 / t.den) * t.num;
}

void SongEditor::nudge (double seconds)
{
    const double v = content->startOffset.getText().getDoubleValue() + seconds;
    content->startOffset.setText (num (v, 4));
}

double SongEditor::beatsPerBar() const
{
    auto t = content->tempoRows.isEmpty() ? TempoSegment {} : content->tempoRows.getFirst()->read();
    return t.num * (4.0 / t.den) / pulseQuarters (t.pulse);
}

juce::Array<juce::File> SongEditor::analysisFiles() const
{
    juce::Array<juce::File> all, drums;
    for (auto* r : content->stemRows)
    {
        auto f = original.folder.getChildFile (r->filePath);
        all.add (f);
        auto n = (r->name.getText() + " " + f.getFileName()).toLowerCase();
        for (auto* k : { "drum", "kick", "snare", "perc", "beat", "loop", "hat", "overhead", "room" })
            if (n.contains (k)) { drums.add (f); break; }
    }
    return drums.isEmpty() ? all : drums;
}

void SongEditor::detectTempo()
{
    auto files = analysisFiles();
    if (files.isEmpty()) { setStatus ("Add some stems first", true); return; }
    setStatus ("Listening for the tempo...");
    auto flag = alive;
    juce::Component::SafePointer<SongEditor> safe (this);
    auto& fm = formats;
    const double bpb = beatsPerBar();
    juce::Thread::launch ([files, flag, safe, &fm, bpb]
    {
        auto a = analyseAudio (fm, files, 0.0, 90.0, bpb);
        juce::MessageManager::callAsync ([a, flag, safe]
        {
            if (! *flag || safe == nullptr) return;
            if (! a.ok) { safe->setStatus ("Couldn't work out the tempo: " + a.note, true); return; }
            if (auto* r = safe->content->tempoRows.getFirst())
                r->bpm.setText (num (a.bpm, 2));
            safe->content->startOffset.setText (num (a.startOffsetSec, 4));
            safe->setStatus ("Heard about " + num (a.bpm, 1) + " BPM, bar 1 at " + num (a.startOffsetSec, 3) + " s"
                             + (a.barsMovedBack > 0 ? " (kept the " + juce::String (a.barsMovedBack) + "-bar intro)" : juce::String())
                             + ". Half or double? Use x2 / /2, then Find bar 1.");
        });
    });
}

void SongEditor::findBarOne()
{
    auto files = analysisFiles();
    if (files.isEmpty()) { setStatus ("Add some stems first", true); return; }
    const double bpm = content->tempoRows.isEmpty() ? 120.0 : content->tempoRows.getFirst()->read().bpm;
    setStatus ("Finding bar 1 at " + num (bpm, 2) + " BPM...");
    auto flag = alive;
    juce::Component::SafePointer<SongEditor> safe (this);
    auto& fm = formats;
    const double bpb = beatsPerBar();
    juce::Thread::launch ([files, bpm, flag, safe, &fm, bpb]
    {
        auto a = analyseAudio (fm, files, bpm, 90.0, bpb);
        juce::MessageManager::callAsync ([a, flag, safe]
        {
            if (! *flag || safe == nullptr) return;
            if (! a.ok) { safe->setStatus ("Couldn't find bar 1: " + a.note, true); return; }
            safe->content->startOffset.setText (num (a.startOffsetSec, 4));
            safe->setStatus ("Bar 1 at " + num (a.startOffsetSec, 3) + " s"
                             + (a.barsMovedBack > 0 ? " (kept the " + juce::String (a.barsMovedBack) + "-bar intro)" : juce::String())
                             + ". If it's a beat or a bar off, use the nudge buttons.");
        });
    });
}

void SongEditor::addStemFiles (const juce::Array<juce::File>& files)
{
    for (auto& f : files)
    {
        if (! f.existsAsFile()) continue;
        StemDef d;
        d.name = f.getFileNameWithoutExtension().replaceCharacter ('_', ' ');
        d.file = f.isAChildOf (original.folder) ? f.getRelativePathFrom (original.folder).replaceCharacter ('\\', '/')
                                                : f.getFullPathName();
        auto* row = content->stemRows.add (new StemRow (d));
        row->onDelete = [this, row] { content->stemRows.removeObject (row); layoutContent(); };
        content->addAndMakeVisible (row);
    }
    layoutContent();
}

//==============================================================================
void SongEditor::save()
{
    auto d = collect();
    if (d.name.isEmpty()) { setStatus ("Give the song a name", true); return; }
    if (d.stems.empty() && d.lengthSeconds <= 0) { setStatus ("A song needs at least one stem", true); return; }

    if (! isNew)
    {
        finishSave (d, {});
        return;
    }

    auto lib = getLibraryDir ? getLibraryDir() : juce::File();
    if (lib.isDirectory() || (lib != juce::File() && lib.createDirectory()))
    {
        finishSave (d, lib);
        return;
    }

    chooser = std::make_unique<juce::FileChooser> ("Where should your song library live? (each song gets its own folder in here)",
                                                   juce::File::getSpecialLocation (juce::File::userMusicDirectory));
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this, d] (const juce::FileChooser& fc)
                          {
                              auto dir = fc.getResult();
                              if (! dir.isDirectory()) return;
                              if (onLibraryDirChosen) onLibraryDirChosen (dir);
                              finishSave (d, dir);
                          });
}

void SongEditor::finishSave (SongDef d, const juce::File& libraryDir)
{
    juce::String err;

    // stems added from outside the song folder get copied in, so the folder stays self-contained
    if (! isNew)
    {
        auto copyIn = [&] (juce::String& path) -> bool
        {
            if (path.isEmpty() || ! juce::File::isAbsolutePath (path)) return true;
            juce::File src (path);
            if (src.isAChildOf (d.folder)) { path = src.getRelativePathFrom (d.folder).replaceCharacter ('\\', '/'); return true; }
            auto dst = d.folder.getChildFile (src.getFileName());
            if (! dst.existsAsFile() && ! src.copyFileTo (dst)) { err = "Couldn't copy " + src.getFileName(); return false; }
            path = dst.getFileName();
            return true;
        };
        for (auto& s : d.stems) if (! copyIn (s.file)) { setStatus (err, true); return; }
        if (! copyIn (d.midiFile) || ! copyIn (d.click.file)) { setStatus (err, true); return; }
    }
    else
    {
        // absolute paths are fine for saveIntoLibrary: getChildFile keeps them absolute
    }

    const bool ok = isNew ? d.saveIntoLibrary (libraryDir, err) : d.save (err);
    if (! ok) { setStatus (err, true); return; }

    if (onSaved) onSaved (d);
    close();
}

void SongEditor::close()
{
    if (auto* w = findParentComponentOfClass<juce::DialogWindow>())
        w->exitModalState (0);
    if (auto* w = findParentComponentOfClass<juce::DocumentWindow>())
        juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<juce::Component> (w)]
        {
            if (sp != nullptr) delete sp.getComponent();
        });
}

namespace
{
struct EditorWindow : public juce::DocumentWindow
{
    EditorWindow (const juce::String& title, SongEditor* e)
        : juce::DocumentWindow (title, bg, juce::DocumentWindow::closeButton)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (e, true);
        setResizable (true, false);
        setResizeLimits (720, 420, 4000, 4000);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }
    void closeButtonPressed() override
    {
        juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<juce::Component> (this)]
        {
            if (sp != nullptr) delete sp.getComponent();
        });
    }
};
} // namespace

SongEditor* SongEditor::openWindow (SongEditor* editor, const juce::String& title)
{
    new EditorWindow (title, editor);
    return editor;
}
