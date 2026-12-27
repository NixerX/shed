#include "Theme.h"
#include "ExportDialog.h"

using namespace juce;

namespace
{
    // a channel that's most likely a mono source (kick, snare, bass, vocal...) by its name
    bool nameLooksMono (const String& n)
    {
        const auto s = n.toLowerCase();
        if (s.contains ("overhead") || s.contains ("room") || s.contains ("stereo") || s.contains (" oh")) return false;
        for (auto* w : { "kick", "kik", "snare", "bass", "vox", "vocal", "mono", " di" })
            if (s.contains (w)) return true;
        return false;
    }
}

struct ExportDialog::Row : public Component
{
    ToggleButton include;
    Label label;
    ComboBox mode;
    ExportSettings::Stem stem;
    bool autoMono = false;
    int indent = 0;

    Row (const ExportSettings::Stem& s, bool autoM, int ind) : stem (s), autoMono (autoM), indent (ind)
    {
        include.setToggleState (s.include, dontSendNotification);
        addAndMakeVisible (include);
        label.setText (s.label, dontSendNotification);
        label.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (label);
        mode.addItem ("Stereo", 1);
        mode.addItem ("Mono", 2);
        mode.setSelectedId (s.mono ? 2 : 1, dontSendNotification);
        addAndMakeVisible (mode);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (2, 1);
        r.removeFromLeft (indent);
        include.setBounds (r.removeFromLeft (26));
        mode.setBounds (r.removeFromRight (90));
        label.setBounds (r);
    }

    ExportSettings::Stem result() const
    {
        auto s = stem;
        s.include = include.getToggleState();
        s.mono = mode.getSelectedId() == 2;
        return s;
    }
};

ExportDialog::ExportDialog (Engine& e, const String& defaultName, std::function<void (const ExportSettings&)> onExport)
    : engine (e), callback (std::move (onExport))
{
    nameLabel.setText ("File name:", dontSendNotification);
    addAndMakeVisible (nameLabel);
    nameEd.setText (defaultName);
    addAndMakeVisible (nameEd);

    mixWav.setToggleState (true, dontSendNotification);
    mixMp3.setToggleState (true, dontSendNotification);
    stemsWav.setToggleState (false, dontSendNotification);
    for (auto* b : { &mixWav, &mixMp3, &stemsWav, &stemsMp3 }) addAndMakeVisible (b);

    mp3Label.setText ("MP3 quality:", dontSendNotification);
    addAndMakeVisible (mp3Label);
    quality.addItemList (LAMEEncoderAudioFormat (File()).getQualityOptions(), 1);
    quality.setSelectedItemIndex (23, dontSendNotification);
    addAndMakeVisible (quality);

    stemsLabel.setText ("Stems: each channel's own output (after its plugins, volume and pan; no master FX). "
                        "A bus stem is everything that reaches the bus.", dontSendNotification);
    stemsLabel.setFont (FontOptions (12.0f));
    stemsLabel.setColour (Label::textColourId, shedtheme::dim());
    addAndMakeVisible (stemsLabel);

    autoB.onClick = [this] { setAllMono (0); };
    allStereoB.onClick = [this] { setAllMono (1); };
    allMonoB.onClick = [this] { setAllMono (2); };
    allB.onClick = [this] { for (auto* r : rows) r->include.setToggleState (true, dontSendNotification); };
    noneB.onClick = [this] { for (auto* r : rows) r->include.setToggleState (false, dontSendNotification); };
    for (auto* b : { &autoB, &allStereoB, &allMonoB, &allB, &noneB }) addAndMakeVisible (b);

    // every channel that can be a stem
    auto& tracks = engine.getTracks();
    for (int i = 0; i < tracks.size(); ++i)
    {
        auto& t = *tracks[i];
        const bool hasClips = ! t.audioClips.isEmpty() || ! t.midiClips.isEmpty();
        if (! hasClips) continue;
        const auto num = String (i + 1).paddedLeft ('0', 2) + " ";

        bool allMono = t.type == TrackType::Audio && t.plugins.empty();
        for (auto* c : t.audioClips) if (c->data == nullptr || c->data->getNumChannels() > 1) allMono = false;
        const bool m = allMono || nameLooksMono (t.name);

        ExportSettings::Stem s;
        s.source.kind = Engine::StemSource::Track;
        s.source.track = i;
        s.label = num + t.name + (t.subOuts.isEmpty() ? String() : String (" (main out)"));
        s.include = ! t.mute;
        s.mono = m;
        rows.add (new Row (s, m, 0));

        for (int k = 0; k < t.subOuts.size(); ++k)
        {
            auto& so = *t.subOuts[k];
            const bool sm = so.numChannels == 1 || nameLooksMono (so.name);
            ExportSettings::Stem ss;
            ss.source.kind = Engine::StemSource::SubOut;
            ss.source.track = i;
            ss.source.sub = k;
            ss.label = num + t.name + " - " + so.name;
            ss.include = ! t.mute && ! so.mute;
            ss.mono = sm;
            rows.add (new Row (ss, sm, 20));
        }
    }
    auto& buses = engine.getBuses();
    for (int b = 0; b < buses.size(); ++b)
    {
        ExportSettings::Stem s;
        s.source.kind = Engine::StemSource::Bus;
        s.source.bus = b;
        s.label = "Bus - " + buses[b]->name;
        s.include = false;   // a bus repeats what's in its tracks' stems; tick it if you want it
        rows.add (new Row (s, false, 0));
    }
    for (auto* r : rows) list.addAndMakeVisible (r);
    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    exportB.onClick = [this]
    {
        ExportSettings st;
        st.name = File::createLegalFileName (nameEd.getText().trim());
        st.mixWav = mixWav.getToggleState();
        st.mixMp3 = mixMp3.getToggleState();
        st.stemsWav = stemsWav.getToggleState();
        st.stemsMp3 = stemsMp3.getToggleState();
        st.mp3Quality = quality.getSelectedItemIndex();
        for (auto* r : rows) st.stems.push_back (r->result());
        auto cb = callback;
        close();
        cb (st);
    };
    cancelB.onClick = [this] { close(); };
    addAndMakeVisible (exportB);
    addAndMakeVisible (cancelB);

    setSize (620, 600);
}

ExportDialog::~ExportDialog() = default;

void ExportDialog::show (Engine& e, const String& defaultName, std::function<void (const ExportSettings&)> onExport)
{
    DialogWindow::LaunchOptions o;
    o.content.setOwned (new ExportDialog (e, defaultName, std::move (onExport)));
    o.dialogTitle = "Export";
    o.dialogBackgroundColour = shedtheme::panel();
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}

void ExportDialog::close()
{
    if (auto* w = findParentComponentOfClass<DialogWindow>())
        w->exitModalState (0);
}

void ExportDialog::setAllMono (int mode)
{
    for (auto* r : rows)
        r->mode.setSelectedId (mode == 0 ? (r->autoMono ? 2 : 1) : mode == 2 ? 2 : 1, dontSendNotification);
}

void ExportDialog::paint (Graphics& g) { g.fillAll (shedtheme::panel()); }

void ExportDialog::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto line = r.removeFromTop (26);
    nameLabel.setBounds (line.removeFromLeft (80));
    nameEd.setBounds (line);
    r.removeFromTop (8);
    line = r.removeFromTop (24);
    mixWav.setBounds (line.removeFromLeft (220));
    mixMp3.setBounds (line);
    line = r.removeFromTop (24);
    stemsWav.setBounds (line.removeFromLeft (220));
    stemsMp3.setBounds (line);
    line = r.removeFromTop (26);
    mp3Label.setBounds (line.removeFromLeft (90));
    quality.setBounds (line.removeFromLeft (200));
    r.removeFromTop (8);
    stemsLabel.setBounds (r.removeFromTop (34));
    line = r.removeFromTop (26);
    for (auto* b : { &autoB, &allStereoB, &allMonoB })
    {
        b->setBounds (line.removeFromLeft (b == &autoB ? 130 : 90));
        line.removeFromLeft (4);
    }
    noneB.setBounds (line.removeFromRight (56));
    line.removeFromRight (4);
    allB.setBounds (line.removeFromRight (56));
    r.removeFromTop (6);

    auto bottom = r.removeFromBottom (30);
    cancelB.setBounds (bottom.removeFromRight (90));
    bottom.removeFromRight (8);
    exportB.setBounds (bottom.removeFromRight (190));
    r.removeFromBottom (8);

    viewport.setBounds (r);
    const int w = r.getWidth() - viewport.getScrollBarThickness();
    int y = 0;
    for (auto* row : rows) { row->setBounds (0, y, w, 28); y += 28; }
    list.setSize (w, jmax (y, 10));
}
