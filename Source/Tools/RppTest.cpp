// Headless check of Shed's Reaper import / locate / export, run in CI.
// Usage: ShedRppTest <scratch folder>   (exit code 0 = pass)
#include <JuceHeader.h>
#include "../Engine.h"
#include "../Reaper.h"
#include "../LiveExport.h"

using namespace juce;

static int failures = 0;
static void check (bool ok, const String& what)
{
    std::cout << (ok ? "ok    " : "FAIL  ") << what << std::endl;
    if (! ok) ++failures;
}

static void writeWav (const File& f, double seconds)
{
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    WavAudioFormat wav;
    std::unique_ptr<OutputStream> os (f.createOutputStream());
    std::unique_ptr<AudioFormatWriter> w (wav.createWriterFor (os.get(), 48000.0, 2, 24, {}, 0));
    if (w == nullptr) return;
    os.release();
    AudioBuffer<float> b (2, (int) (seconds * 48000));
    for (int i = 0; i < b.getNumSamples(); ++i)
        b.setSample (0, i, 0.1f * std::sin (i * 0.05f)), b.setSample (1, i, 0.1f * std::sin (i * 0.05f));
    w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

static int countClips (Engine& e)
{
    int n = 0;
    for (auto* t : e.getTracks()) n += t->audioClips.size();
    return n;
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI init;
    const File root = File::getCurrentWorkingDirectory().getChildFile (argc > 1 ? argv[1] : "rpptest");
    root.deleteRecursively();

    // A session saved by Reaper on Windows: backslash paths, tempo envelope 190 -> 200 (4/4 -> 3/4) at bar 9.
    auto proj = root.getChildFile ("Win Session");
    writeWav (proj.getChildFile ("Media/guitar.wav"), 4.0);
    writeWav (proj.getChildFile ("Media/drums.wav"), 4.0);
    writeWav (root.getChildFile ("Elsewhere/sub/bass.wav"), 4.0);
    const double bar9 = 8 * 4 * 60.0 / 190.0;
    String rpp;
    rpp << "<REAPER_PROJECT 0.1 \"7.27/win64\" 1700000000\n"
        << "  TEMPO 120 4 4\n"
        << "  <TEMPOENVEX\n    ACT 1 -1\n    PT 0 190 1 262148 0 1\n    PT " << String (bar9, 6) << " 200 1 " << (3 + 4 * 65536) << " 0 1\n  >\n"
        << "  MARKER 1 0 \"Gloaming\" 1 0 1 R {} 0\n  MARKER 1 30 \"\" 1 0 1 R {} 0\n"
        << "  MARKER 2 " << String (4 * 4 * 60.0 / 190.0, 6) << " \"Verse\" 0 0 1 B {} 0\n"
        << "  <TRACK\n    NAME \"Gtr\"\n    VOLPAN 1 0 -1 -1 1\n"
        << "    <ITEM\n      POSITION 0\n      LENGTH 4\n      <SOURCE WAVE\n        FILE \"Media\\guitar.wav\"\n      >\n    >\n  >\n"
        << "  <TRACK\n    NAME \"Drums\"\n"
        << "    <ITEM\n      POSITION 1\n      LENGTH 3\n      SOFFS 0.5\n      <SOURCE WAVE\n        FILE \"C:\\Users\\jcs\\Projects\\Media\\drums.wav\"\n      >\n    >\n"
        << "    <ITEM\n      POSITION 5\n      LENGTH 2\n      <SOURCE WAVE\n        FILE \"D:\\Old\\bass.wav\"\n      >\n    >\n  >\n"
        << ">\n";
    proj.getChildFile ("Win Session.rpp").replaceWithText (rpp);

    Engine engine;
    engine.getAudioFormats().registerBasicFormats();
    String report;
    std::vector<reaper::MissingItem> missing;
    check (reaper::importProject (engine, proj.getChildFile ("Win Session.rpp"), report, &missing), "import returns ok");
    std::cout << report << std::endl;
    check (countClips (engine) == 2, "Windows relative + drive paths found (2 clips), got " + String (countClips (engine)));
    check (missing.size() == 1, "one file reported missing");
    check (std::abs (engine.getBpm() - 190.0) < 0.01, "tempo taken from envelope (190), got " + String (engine.getBpm()));
    check (engine.getRegions().size() == 1, "one region");
    if (! engine.getRegions().empty())
    {
        auto& r = engine.getRegions().front();
        check (r.name == "Gloaming", "region name");
        check (r.tempo.size() == 2 && r.tempo[1].bar == 9 && r.tempo[1].num == 3 && std::abs (r.tempo[1].bpm - 200.0) < 0.01,
               "tempo change at bar 9 to 200 3/4: " + songmap::tempoToText (r.tempo).replace ("\n", " | "));
        check (r.markers.size() == 1 && std::abs (r.markers[0].bar - 5.0) < 0.01, "marker Verse at bar 5");
    }

    const int found = reaper::relinkMissing (engine, missing, root.getChildFile ("Elsewhere"));
    check (found == 1 && missing.empty() && countClips (engine) == 3, "Locate folder finds bass.wav in a subfolder");

    // export to a fresh folder: audio copied into Media/, relative forward-slash paths
    auto out = root.getChildFile ("Exported");
    out.createDirectory();
    check (reaper::exportProject (engine, out.getChildFile ("Export.RPP"), report), "export returns ok");
    const auto text = out.getChildFile ("Export.RPP").loadFileAsString();
    check (out.getChildFile ("Media/guitar.wav").existsAsFile() && out.getChildFile ("Media/bass.wav").existsAsFile(), "audio copied to Media/");
    check (text.contains ("FILE \"Media/guitar.wav\"") && ! text.contains (root.getFullPathName()), "paths are relative");
    check (text.contains ("TEMPOENVEX") && text.contains (" 200.000000 1 "), "tempo changes exported");

    // move the exported folder (like copying to another computer) and open it again
    auto moved = root.getChildFile ("Moved");
    out.moveFileTo (moved);
    Engine again;
    again.getAudioFormats().registerBasicFormats();
    std::vector<reaper::MissingItem> missing2;
    check (reaper::importProject (again, moved.getChildFile ("Export.RPP"), report, &missing2), "re-import ok");
    check (countClips (again) == 3 && missing2.empty(), "re-import finds all 3 clips after moving the folder");
    check (again.getRegions().size() == 1 && again.getRegions().front().tempo.size() == 2, "round trip keeps the tempo change");

    //==========================================================================
    // Program changes / CCs in MIDI clips: save/load, split, and export to a Shed Live song MIDI file
    {
        Engine m;
        m.setBpm (120.0);                      // 2 s per bar
        auto* kemper = m.addTrack (TrackType::Midi, "Kemper");
        kemper->midiChannel = 6;
        auto* c = m.addMidiClip (*kemper, 0.0, 32.0);
        c->ctls.push_back ({ MidiCtl::ProgramChange, 0, 21, 0.0 });   // song 1 bar 1
        c->ctls.push_back ({ MidiCtl::CC, 50, 127, 8.0 });            // song 1 bar 3
        c->ctls.push_back ({ MidiCtl::ProgramChange, 0, 22, 15.0 });  // song 2 lead-in (1 beat before bar 1)
        c->ctls.push_back ({ MidiCtl::CC, 28, 0, 20.0 });             // song 2 bar 2
        Region s1; s1.name = "One"; s1.startSec = 0.0; s1.endSec = 6.0; s1.tempo[0].bpm = 120.0;
        Region s2; s2.name = "Two"; s2.startSec = 8.0; s2.endSec = 16.0; s2.tempo[0].bpm = 120.0;
        m.getRegions() = { s1, s2 };

        StringArray problems;
        auto xml = m.saveProject();
        Engine m2;
        m2.loadProject (*xml, problems);
        const MidiClip* c2 = nullptr;
        for (auto* t : m2.getTracks()) if (! t->midiClips.isEmpty()) c2 = t->midiClips[0];
        check (c2 != nullptr && c2->ctls.size() == 4 && c2->ctls[1].number == 50 && c2->ctls[1].value == 127,
               "PC/CC survive save + load");

        auto readEvents = [] (const File& f)
        {
            StringArray out;
            FileInputStream in (f);
            MidiFile mf;
            if (! in.openedOk() || ! mf.readFrom (in)) return out;
            mf.convertTimestampTicksToSeconds();
            for (int i = 0; i < mf.getNumTracks(); ++i)
                for (auto* e : *mf.getTrack (i))
                    if (e->message.isProgramChange() || e->message.isController())
                        out.add (String (e->message.getTimeStamp(), 2) + " " + e->message.getDescription());
            return out;
        };
        auto f1 = root.getChildFile ("one.mid"), f2 = root.getChildFile ("two.mid");
        check (liveexport::writeSongMidi (m, m.getRegions()[0], 6.0, f1), "song 1 MIDI written");
        check (liveexport::writeSongMidi (m, m.getRegions()[1], 16.0, f2), "song 2 MIDI written");
        auto e1 = readEvents (f1), e2 = readEvents (f2);
        std::cout << "song 1: " << e1.joinIntoString (" | ") << "\nsong 2: " << e2.joinIntoString (" | ") << std::endl;
        check (e1.size() == 2 && e1[0] == "0.00 Program change 21 Channel 6", "song 1 gets PC 21 at 0 on channel 6");
        check (e1.size() == 2 && e1[1].startsWith ("4.00 Controller") && e1[1].contains (": 127 Channel 6"), "song 1 gets CC50=127 at bar 3 (4 s)");
        check (e2.size() == 2 && e2[0] == "0.00 Program change 22 Channel 6" && e2[1].startsWith ("2.00 Controller"),
               "song 2: lead-in PC at the start, CC28 at bar 2 (2 s), nothing from song 1");

        // splitting a clip keeps each event on the right side
        m.splitClipsAt (*kemper, 5.0);   // beat 10
        int total = 0; bool rightSideOk = false;
        for (auto* cl : kemper->midiClips)
        {
            total += (int) cl->ctls.size();
            if (std::abs (cl->start - 10.0) < 1.0e-6 && ! cl->ctls.empty() && std::abs (cl->ctls[0].start - 5.0) < 1.0e-6) rightSideOk = true;
        }
        check (total == 4 && rightSideOk, "split keeps PC/CC events and their positions");
    }

    std::cout << (failures == 0 ? "RPP TESTS PASSED" : "RPP TESTS FAILED") << std::endl;
    return failures == 0 ? 0 : 1;
}
