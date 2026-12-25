#include "MidiIO.h"

using namespace juce;

namespace midiio
{

bool readFile (const File& file, std::vector<ImportedTrack>& out, double& bpm, String& error)
{
    FileInputStream in (file);
    MidiFile mf;
    if (! in.openedOk() || ! mf.readFrom (in))
    {
        error = "Couldn't read " + file.getFileName() + " as a MIDI file";
        return false;
    }
    const int tpq = mf.getTimeFormat();
    if (tpq <= 0)
    {
        error = file.getFileName() + " uses SMPTE timing, which isn't supported";
        return false;
    }

    // first tempo in the file
    for (int ti = 0; ti < mf.getNumTracks(); ++ti)
    {
        bool found = false;
        for (auto* e : *mf.getTrack (ti))
            if (e->message.isTempoMetaEvent())
            {
                const double spq = e->message.getTempoSecondsPerQuarterNote();
                if (spq > 0.0) bpm = 60.0 / spq;
                found = true;
                break;
            }
        if (found) break;
    }

    const bool type0 = mf.getNumTracks() == 1;
    for (int ti = 0; ti < mf.getNumTracks(); ++ti)
    {
        MidiMessageSequence seq (*mf.getTrack (ti));
        seq.updateMatchedPairs();

        String trackName;
        for (auto* e : seq)
            if (e->message.isTrackNameEvent()) { trackName = e->message.getTextFromTextMetaEvent().trim(); break; }

        // type-0 files carry every part in one track: split by channel; otherwise one track = one clip
        const int firstCh = type0 ? 1 : 0, lastCh = type0 ? 16 : 0;
        for (int ch = firstCh; ch <= lastCh; ++ch)
        {
            ImportedTrack it;
            it.name = trackName.isNotEmpty() ? trackName : file.getFileNameWithoutExtension();
            if (type0) it.name << " ch" << ch;
            double lastBeat = 0.0;

            for (auto* e : seq)
            {
                const auto& m = e->message;
                if (m.isMetaEvent() || m.isSysEx()) continue;
                if (ch > 0 && m.getChannel() != ch) continue;
                const double beat = m.getTimeStamp() / (double) tpq;

                if (m.isNoteOn())
                {
                    double endBeat = beat + 0.25;
                    if (e->noteOffObject != nullptr)
                        endBeat = e->noteOffObject->message.getTimeStamp() / (double) tpq;
                    MidiNote n;
                    n.note = m.getNoteNumber();
                    n.velocity = jlimit (1, 127, (int) m.getVelocity());
                    n.start = beat;
                    n.length = jmax (1.0 / 64.0, endBeat - beat);
                    it.clip.notes.push_back (n);
                    lastBeat = jmax (lastBeat, endBeat);
                }
                else
                {
                    MidiCtl k;
                    if (MidiCtl::fromMessage (m, k))
                    {
                        k.start = beat;
                        it.clip.ctls.push_back (k);
                        lastBeat = jmax (lastBeat, beat);
                    }
                }
            }

            if (it.clip.notes.empty() && it.clip.ctls.empty()) continue;
            std::stable_sort (it.clip.ctls.begin(), it.clip.ctls.end(), [] (auto& a, auto& b) { return a.start < b.start; });
            it.clip.name = it.name;
            it.clip.start = 0.0;
            it.clip.length = jmax (4.0, std::ceil ((lastBeat - 1.0e-6) / 4.0) * 4.0);
            out.push_back (std::move (it));
        }
    }

    if (out.empty())
    {
        error = file.getFileName() + " has no notes or controllers";
        return false;
    }
    return true;
}

bool writeFile (const File& file, const std::vector<const MidiClip*>& clips, double originBeat,
                double bpm, const String& trackName, String& error)
{
    constexpr int tpq = 960;
    MidiMessageSequence tempo, seq;
    tempo.addEvent (MidiMessage::tempoMetaEvent ((int) std::round (60000000.0 / jmax (1.0, bpm))), 0.0);
    tempo.addEvent (MidiMessage::timeSignatureMetaEvent (4, 4), 0.0);

    auto nameEvent = MidiMessage::textMetaEvent (3, trackName.isNotEmpty() ? trackName : String ("MIDI"));
    seq.addEvent (nameEvent, 0.0);

    double endTick = 0.0;
    for (auto* c : clips)
    {
        if (c == nullptr) continue;
        auto tick = [&] (double clipBeat) { return std::round ((c->start - originBeat + clipBeat) * tpq); };
        for (auto& k : c->ctls)
        {
            if (k.start >= c->length || c->start + k.start < originBeat) continue;
            seq.addEvent (k.toMessage (1), tick (k.start));
        }
        for (auto& n : c->notes)
        {
            if (n.start >= c->length || c->start + n.start < originBeat) continue;
            const double on = tick (n.start);
            const double off = jmax (on + 1.0, tick (jmin (n.start + n.length, c->length)));
            seq.addEvent (MidiMessage::noteOn (1, n.note, (uint8) jlimit (1, 127, n.velocity)), on);
            seq.addEvent (MidiMessage::noteOff (1, n.note), off);
            endTick = jmax (endTick, off);
        }
        endTick = jmax (endTick, tick (c->length));
    }
    seq.updateMatchedPairs();
    seq.addEvent (MidiMessage::endOfTrack(), endTick);
    tempo.addEvent (MidiMessage::endOfTrack(), endTick);

    MidiFile mf;
    mf.setTicksPerQuarterNote (tpq);
    mf.addTrack (tempo);
    mf.addTrack (seq);

    file.deleteFile();
    FileOutputStream out (file);
    if (! out.openedOk() || ! mf.writeTo (out, 1))
    {
        error = "Couldn't write " + file.getFullPathName();
        return false;
    }
    return true;
}

}
