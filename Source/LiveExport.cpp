#include "LiveExport.h"

using namespace juce;
using namespace shedlive;

namespace
{
struct StemPlan { int trackIndex; String name; Outs outs; };

bool isStemTrack (const Track& t)
{
    if (t.mute) return false;
    if (t.type == TrackType::Audio) return ! t.audioClips.isEmpty();
    return ! t.plugins.empty() && ! t.midiClips.isEmpty();   // instrument tracks render to audio
}

// The MIDI file for a region: note clips from the MIDI tracks plus its program changes / CCs.
// Written at 120 bpm with 960 ticks per quarter so Shed Live's seconds come out exact.
bool writeMidi (Engine& engine, const Region& r, double endSec, const File& dest)
{
    MidiMessageSequence seq;
    seq.addEvent (MidiMessage::tempoMetaEvent (500000), 0.0);
    constexpr double ticksPerSec = 1920.0;
    int count = 0;

    for (auto* t : engine.getTracks())
    {
        if (t->type != TrackType::Midi) continue;
        for (auto* c : t->midiClips)
            for (auto& n : c->notes)
            {
                const double s = engine.beatsToSeconds (c->start + n.start) - r.startSec;
                const double e = engine.beatsToSeconds (c->start + n.start + n.length) - r.startSec;
                if (s < 0.0 || s > endSec - r.startSec) continue;
                seq.addEvent (MidiMessage::noteOn (t->midiChannel, n.note, (uint8) n.velocity), s * ticksPerSec);
                seq.addEvent (MidiMessage::noteOff (t->midiChannel, n.note), jmax (s + 0.01, e) * ticksPerSec);
                ++count;
            }
    }
    for (auto& ev : r.events)
    {
        seq.addEvent (ev.type == SongEvent::ProgramChange ? MidiMessage::programChange (ev.channel, ev.number)
                                                          : MidiMessage::controllerEvent (ev.channel, ev.number, ev.value),
                      ev.sec * ticksPerSec);
        ++count;
    }
    if (count == 0) return false;

    seq.sort();
    seq.updateMatchedPairs();
    MidiFile mf;
    mf.setTicksPerQuarterNote (960);
    mf.addTrack (seq);
    dest.deleteFile();
    FileOutputStream out (dest);
    return out.openedOk() && mf.writeTo (out);
}

//==============================================================================
class ExportJob : public ThreadWithProgressWindow
{
public:
    ExportJob (Engine& e, std::vector<int> idx, File dir, String set)
        : ThreadWithProgressWindow ("Exporting to Shed Live", true, true),
          engine (e), indexes (std::move (idx)), outDir (std::move (dir)), setName (std::move (set))
    {
        regions = engine.getRegions();   // a copy: the user could edit while we render
    }

    void run() override
    {
        SetDef set;
        set.name = setName;
        set.file = outDir.getChildFile (File::createLegalFileName (setName) + ".json");

        for (size_t k = 0; k < indexes.size(); ++k)
        {
            if (threadShouldExit()) { cancelled = true; return; }
            const auto& r = regions[(size_t) indexes[k]];
            const double endSec = r.endSec > r.startSec ? r.endSec : engine.getProjectEndSeconds() + 1.0;
            if (endSec <= r.startSec) { error = r.name + ": the region is empty"; return; }

            SongDef song;
            song.name = r.name.trim().isEmpty() ? String ("Song") : r.name.trim();
            song.folder = outDir.getChildFile (File::createLegalFileName (song.name));
            if (! song.folder.createDirectory()) { error = "Can't create " + song.folder.getFullPathName(); return; }

            song.tempo = r.tempo;
            song.countInBars = r.countInBars;
            song.end = (EndMode) juce::jlimit (0, 3, r.endMode);
            song.gapSeconds = r.gapSec;
            for (auto& m : r.markers) { MarkerDef d; d.bar = m.bar; d.name = m.name; d.vamp = m.vamp; song.markers.push_back (d); }

            // stems: one per track, from the region's bar 1
            int nextOut = 0;
            std::vector<StemPlan> plans;
            auto& tracks = engine.getTracks();
            for (int i = 0; i < tracks.size(); ++i)
            {
                if (! isStemTrack (*tracks[i])) continue;
                StemPlan p { i, tracks[i]->name.trim().isEmpty() ? "Track " + String (i + 1) : tracks[i]->name.trim(), {} };
                p.outs = outsFromString (tracks[i]->liveOut);
                if (p.outs.empty()) { p.outs = { nextOut, nextOut + 1 }; nextOut += 2; }
                plans.push_back (p);
            }
            if (plans.empty()) { error = r.name + ": no tracks to export (all muted or empty)"; return; }

            for (size_t s = 0; s < plans.size(); ++s)
            {
                const auto& p = plans[s];
                const auto fileName = File::createLegalFileName (p.name) + ".wav";
                setStatusMessage (song.name + ": rendering " + p.name + " (" + String ((int) s + 1) + "/" + String ((int) plans.size()) + ")");
                String err;
                const bool ok = engine.render ({ { song.folder.getChildFile (fileName), false } }, p.trackIndex, 0, File(),
                                               [this, k, s, n = plans.size()] (double f)
                                               {
                                                   setProgress (((double) k + ((double) s + f) / (double) n) / (double) indexes.size());
                                                   return ! threadShouldExit();
                                               }, err, r.startSec, endSec);
                if (threadShouldExit()) { cancelled = true; return; }
                if (! ok) { error = err; return; }

                StemDef sd;
                sd.name = p.name;
                sd.file = fileName;
                sd.outs = p.outs;
                song.stems.push_back (sd);
            }

            for (auto* t : engine.getTracks())
                if (t->type == TrackType::Midi && t->liveMidiDevice.isNotEmpty())
                    song.midiRoutes[(size_t) jlimit (0, 15, t->midiChannel - 1)] = t->liveMidiDevice;

            const auto midiName = File::createLegalFileName (song.name) + ".mid";
            if (writeMidi (engine, r, endSec, song.folder.getChildFile (midiName)))
                song.midiFile = midiName;

            String err;
            if (! song.save (err)) { error = err; return; }
            ++songsWritten;

            SetItem item;
            item.path = relativePathForSet (song.folder, set.file);
            item.displayName = song.name;
            set.items.push_back (item);
        }

        if (setName.trim().isNotEmpty() && ! set.items.empty())
        {
            String err;
            if (! set.save (err)) { error = err; return; }
            wroteSet = true;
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
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Exported to Shed Live",
                                              String (songsWritten) + " song(s)" + (wroteSet ? " and the set" : "") + " written to\n"
                                                  + outDir.getFullPathName() + "\n\nOpen it in Shed Live"
                                                  + (wroteSet ? " (Open Set)." : " with Import Song."));
            outDir.revealToUser();
        }
        delete this;
    }

    Engine& engine;
    std::vector<int> indexes;
    std::vector<Region> regions;
    File outDir;
    String setName, error;
    bool cancelled = false, wroteSet = false;
    int songsWritten = 0;
};
} // namespace

namespace liveexport
{
void exportRegions (Engine& engine, const std::vector<int>& idx, const File& outDir, const String& setName)
{
    if (engine.isPlaying()) engine.stop();
    auto* job = new ExportJob (engine, idx, outDir, setName);
    job->launchThread();
}

//==============================================================================
static void importMidi (Engine& engine, const SongDef& def, Region& region, double startSec)
{
    const auto f = def.folder.getChildFile (def.midiFile);
    FileInputStream in (f);
    MidiFile mf;
    if (! in.openedOk() || ! mf.readFrom (in)) return;
    mf.convertTimestampTicksToSeconds();

    std::map<int, Track*> byChannel;
    std::map<std::pair<int, int>, std::pair<double, int>> open;   // (channel, note) -> start, velocity

    auto trackFor = [&] (int ch) -> Track*
    {
        auto it = byChannel.find (ch);
        if (it != byChannel.end()) return it->second;
        auto* t = engine.addTrack (TrackType::Midi, def.name + " MIDI ch" + String (ch));
        t->midiChannel = ch;
        t->liveMidiDevice = def.midiRoutes[(size_t) jlimit (0, 15, ch - 1)];
        byChannel[ch] = t;
        return t;
    };

    for (int ti = 0; ti < mf.getNumTracks(); ++ti)
    {
        auto* seq = mf.getTrack (ti);
        if (seq == nullptr) continue;
        for (auto* e : *seq)
        {
            const auto& m = e->message;
            const double sec = jmax (0.0, m.getTimeStamp() - def.startOffsetSec);   // relative to bar 1
            if (m.isProgramChange())
                region.events.push_back ({ sec, SongEvent::ProgramChange, m.getChannel(), m.getProgramChangeNumber(), 0 });
            else if (m.isController())
                region.events.push_back ({ sec, SongEvent::ControlChange, m.getChannel(), m.getControllerNumber(), m.getControllerValue() });
            else if (m.isNoteOn())
                open[{ m.getChannel(), m.getNoteNumber() }] = { sec, (int) m.getVelocity() };
            else if (m.isNoteOff())
            {
                auto it = open.find ({ m.getChannel(), m.getNoteNumber() });
                if (it == open.end()) continue;
                auto* t = trackFor (m.getChannel());
                const double sBeat = engine.secondsToBeats (startSec + it->second.first);
                const double lBeat = jmax (0.05, engine.secondsToBeats (sec - it->second.first));
                if (t->midiClips.isEmpty())
                    engine.addMidiClip (*t, std::floor (sBeat / 4.0) * 4.0, 4.0);
                auto* c = t->midiClips.getLast();
                const ScopedLock sl (engine.getLock());
                const double rel = sBeat - c->start;
                if (rel + lBeat > c->length) c->length = std::ceil ((rel + lBeat) / 4.0) * 4.0;
                c->notes.push_back ({ m.getNoteNumber(), it->second.second, rel, lBeat });
                open.erase (it);
            }
        }
    }
    std::stable_sort (region.events.begin(), region.events.end(), [] (auto& a, auto& b) { return a.sec < b.sec; });
}

bool importLiveSet (Engine& engine, const File& file, String& report)
{
    std::vector<File> songFiles;
    String err;
    SetDef set;
    if (file.isDirectory() || (SongDef::isSongFolder (file.getParentDirectory()) && file.getFileNameWithoutExtension() == file.getParentDirectory().getFileName()))
        songFiles.push_back (file.isDirectory() ? file : file.getParentDirectory());
    else if (set.load (file, err))
    {
        for (auto& it : set.items)
            if (it.type == SetItem::Type::Song) songFiles.push_back (set.resolve (it));
            else report << "Skipped interlude " << it.displayName << " (Shed has no interludes).\n";
    }
    else
    {
        report = err;
        return false;
    }

    double cursor = engine.getProjectEndSeconds();
    if (cursor > 0.0) cursor += 4.0;
    int imported = 0;

    for (auto& sf : songFiles)
    {
        SongDef def;
        if (! def.load (sf, err)) { report << err << "\n"; continue; }

        Region r;
        r.name = def.name;
        r.startSec = cursor;
        r.tempo = def.tempo;
        r.endMode = (int) def.end;
        r.gapSec = def.gapSeconds;
        r.countInBars = def.countInBars;
        for (auto& m : def.markers) r.markers.push_back ({ m.bar, m.name, m.vamp });

        double longest = 0.0;
        for (auto& st : def.stems)
        {
            Track* t = nullptr;
            for (auto* existing : engine.getTracks())
                if (existing->type == TrackType::Audio && existing->name == st.name) { t = existing; break; }
            if (t == nullptr) t = engine.addTrack (TrackType::Audio, st.name);

            String e2;
            // bar 1 sits startOffset into the file, so the clip starts that much earlier on the timeline
            if (auto* c = engine.addAudioClip (*t, def.folder.getChildFile (st.file), cursor - def.startOffsetSec, e2))
            {
                longest = jmax (longest, c->length + c->start - cursor);
                const ScopedLock sl (engine.getLock());
                t->liveOut = outsToString (st.outs);
                t->volumeDb = st.totalGainDb();
            }
            else
                report << def.name << ": " << e2 << "\n";
        }
        r.endSec = cursor + longest;

        if (def.midiFile.isNotEmpty())
            importMidi (engine, def, r, cursor);

        engine.getRegions().push_back (std::move (r));
        cursor += longest + 4.0;
        ++imported;
    }

    engine.sendChangeMessage();
    report = "Imported " + String (imported) + " song(s) as regions.\n" + report;
    return imported > 0;
}
} // namespace liveexport
