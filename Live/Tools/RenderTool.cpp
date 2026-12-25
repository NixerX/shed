// ShedLiveRender — headless test bench for the Shed Live engine.
//
//   ShedLiveRender demo <dir>
//       Writes a demo show: two songs (tempo + time-sig changes, markers, a vamp,
//       MIDI program changes), an interlude and a set.json.
//
//   ShedLiveRender analyse <files...> [--bpm N]
//       Guesses the tempo (unless --bpm is given) and where bar 1 is.
//
//   ShedLiveRender render <set.json | song folder> <out.wav> [options]
//       Plays the show offline like the drummer would and writes every output to one
//       multichannel WAV, plus a log of transport changes and MIDI.
//       --seconds N       length to render (default 60)
//       --sr N            sample rate (default 48000)
//       --outs N          number of outputs (default 20)
//       --block N         block size (default 256)
//       --auto-play S     press Play S seconds after a song is cued (default 1, -1 = never)
//       --continue-at T   press Continue at time T (repeatable)
//       --stop-at T       press Stop at time T (repeatable)
//       --play-at T       press Play at time T (repeatable)
//       --jump-at T:N     jump to marker N at time T (lands on the next bar line)
//       --clock M         MIDI clock: 0 off, 1 while playing, 2 always
//       --streaming       stream stems from disk instead of loading them into RAM
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Core/ShowController.h"
#include "../Core/Analysis.h"
#include <iostream>

using namespace shedlive;

static void out (const juce::String& s) { std::cout << s << std::endl; }

//==============================================================================
static void writeWav (const juce::File& f, const juce::AudioBuffer<float>& b, double sr)
{
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), sr, (unsigned int) b.getNumChannels(),
                                                                       24, {}, 0));
    if (w != nullptr)
    {
        os.release();
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
}

static void makeDemo (const juce::File& dir)
{
    const double sr = 48000.0;
    dir.createDirectory();

    // ---- Song A: 4/4 @120 for 8 bars, then 140 for 4 bars. Outro (bar 9) vamps. ----
    {
        auto f = dir.getChildFile ("songs/Song A");
        f.createDirectory();
        SongDef s;
        s.folder = f;
        s.name = "Song A";
        s.tempo = { { 1, 120.0, 4, 4 }, { 9, 140.0, 4, 4 } };
        s.markers = { { 1.0, "Intro", false, {} }, { 5.0, "Verse", false, {} }, { 9.0, "Outro", true, {} } };
        TempoMap tm; tm.set (s.tempo);
        const auto len = (int) std::llround (tm.secondsForBar (13.0) * sr);

        // "Beats" stem: an impulse on every beat, so clicks and stems can be checked against each other.
        juce::AudioBuffer<float> beats (1, len); beats.clear();
        tm.forEachClick (0, len, sr, 0, [&] (juce::int64 p, int lvl) { beats.setSample (0, (int) p, lvl == 0 ? 1.0f : 0.5f); });
        writeWav (f.getChildFile ("01_Beats.wav"), beats, sr);

        // "Pad": stereo tones, 220 Hz left / 330 Hz right.
        juce::AudioBuffer<float> pad (2, len);
        for (int i = 0; i < len; ++i)
        {
            pad.setSample (0, i, 0.2f * (float) std::sin (juce::MathConstants<double>::twoPi * 220.0 * i / sr));
            pad.setSample (1, i, 0.2f * (float) std::sin (juce::MathConstants<double>::twoPi * 330.0 * i / sr));
        }
        writeWav (f.getChildFile ("Pad.wav"), pad, sr);

        s.stems = { { "Beats", "01_Beats.wav", { 0 }, 0.0f, false },
                    { "Pad", "Pad.wav", { 2, 3 }, -3.0f, false } };
        // click.outs left empty: uses the default click output (--click-out)
        s.midiRoutes[1] = "Lights";   // channel 2 goes to the lights interface
        s.midiFile = "Song A.mid";

        // MIDI: PC 5 at the top (goes out before the count-in), PC 6 at the Verse, CC at the tempo change.
        juce::MidiMessageSequence seq;
        const double tpq = 960;
        auto tempoEv = [&] (double tick, double bpm)
        {
            auto m = juce::MidiMessage::tempoMetaEvent ((int) std::llround (60000000.0 / bpm));
            m.setTimeStamp (tick);
            seq.addEvent (m);
        };
        tempoEv (0, 120);
        tempoEv (8 * 4 * tpq, 140);
        auto pc = juce::MidiMessage::programChange (1, 5);     pc.setTimeStamp (0);              seq.addEvent (pc);
        auto pc2 = juce::MidiMessage::programChange (1, 6);    pc2.setTimeStamp (4 * 4 * tpq);   seq.addEvent (pc2);
        auto cc = juce::MidiMessage::controllerEvent (2, 20, 127); cc.setTimeStamp (8 * 4 * tpq); seq.addEvent (cc);
        juce::MidiFile mf;
        mf.setTicksPerQuarterNote ((int) tpq);
        mf.addTrack (seq);
        juce::FileOutputStream os (f.getChildFile (s.midiFile));
        os.setPosition (0); os.truncate();
        mf.writeTo (os);

        juce::String err;
        s.save (err);
    }

    // ---- Song B: 6/8 @ 90, 4 bars, segues into the next song ----
    {
        auto f = dir.getChildFile ("songs/Song B");
        f.createDirectory();
        SongDef s;
        s.folder = f;
        s.name = "Song B";
        s.tempo = { { 1, 60.0, 6, 8, Pulse::DottedQuarter } };   // 6/8 felt in two @ 60
        s.startOffsetSec = 0.5;                                  // stems have a half-second lead-in
        s.countInBars = 1;
        s.markers = { { 1.0, "Body", false, {} } };
        TempoMap tm; tm.set (s.tempo);
        const auto lead = (int) (0.5 * sr);
        const auto len = (int) std::llround (tm.secondsForBar (5.0) * sr);
        juce::AudioBuffer<float> beats (1, len + lead); beats.clear();
        tm.forEachClick (0, len, sr, 0, [&] (juce::int64 p, int lvl) { beats.setSample (0, (int) p + lead, lvl == 0 ? 1.0f : 0.5f); });
        writeWav (f.getChildFile ("01_Beats.wav"), beats, sr);
        s.stems = { { "Beats", "01_Beats.wav", { 0 }, 0.0f, false } };
        s.end = EndMode::Segue;
        juce::String err;
        s.save (err);
    }

    // ---- Interlude: 2 s 60 Hz drone loop on outs 5-6 ----
    {
        auto f = dir.getChildFile ("interludes/Drone.wav");
        f.getParentDirectory().createDirectory();
        juce::AudioBuffer<float> b (2, (int) (2 * sr));
        for (int i = 0; i < b.getNumSamples(); ++i)
            for (int c = 0; c < 2; ++c)
                b.setSample (c, i, 0.3f * (float) std::sin (juce::MathConstants<double>::twoPi * 60.0 * i / sr));
        writeWav (f, b, sr);
    }

    SetDef set;
    set.file = dir.getChildFile ("Demo Set.json");
    set.name = "Demo Set";
    SetItem a;  a.path = "songs/Song A";
    SetItem in; in.type = SetItem::Type::Interlude; in.path = "interludes/Drone.wav"; in.outs = { 4, 5 }; in.fadeSeconds = 2.0;
    SetItem b;  b.path = "songs/Song B";
    SetItem a2; a2.path = "songs/Song A"; a2.overrideEnd = true; a2.end = EndMode::Stop;
    set.items = { a, in, b, a2 };
    juce::String err;
    set.save (err);
    out ("Demo written to " + dir.getFullPathName());
}

//==============================================================================
struct LogSink : MidiSink
{
    juce::int64* clock = nullptr;
    int clockTicks = 0;
    double sr = 48000;
    void sendBlock (const juce::MidiBuffer& b, int, double, const std::array<juce::String, 16>* routes) override
    {
        for (const auto m : b)
        {
            if (m.getMessage().isMidiClock()) { ++clockTicks; continue; }
            const int ch = m.getMessage().getChannel();
            auto dest = (routes != nullptr && ch >= 1 && (*routes)[(size_t) ch - 1].isNotEmpty()) ? (*routes)[(size_t) ch - 1]
                                                                                                    : juce::String ("default");
            out (juce::String::formatted ("%9.4f  MIDI  ", (double) (*clock + m.samplePosition) / sr)
                 + m.getMessage().getDescription() + "  -> " + dest);
        }
    }
};

static int render (juce::StringArray args)
{
    if (args.size() < 3)
    {
        out ("usage: render <set.json|song folder> <out.wav> [options]");
        return 1;
    }
    double seconds = 60, sr = 48000, autoPlay = 1.0;
    int outs = 20, block = 256, clickOut = 17;
    std::vector<double> continues, stops, plays;
    std::vector<std::pair<double, int>> jumps;   // --jump-at T:markerIndex
    bool streaming = false;
    int clockMode = 0;
    for (int i = 3; i < args.size(); ++i)
        if (args[i] == "--streaming") { streaming = true; args.remove (i--); }
    for (int i = 3; i + 1 < args.size(); i += 2)
    {
        if (args[i] == "--jump-at")
        {
            jumps.push_back ({ args[i + 1].upToFirstOccurrenceOf (":", false, false).getDoubleValue(),
                               args[i + 1].fromFirstOccurrenceOf (":", false, false).getIntValue() });
            continue;
        }
        auto k = args[i]; auto v = args[i + 1].getDoubleValue();
        if (k == "--seconds") seconds = v;
        else if (k == "--sr") sr = v;
        else if (k == "--outs") outs = (int) v;
        else if (k == "--block") block = (int) v;
        else if (k == "--click-out") clickOut = (int) v;
        else if (k == "--auto-play") autoPlay = v;
        else if (k == "--continue-at") continues.push_back (v);
        else if (k == "--stop-at") stops.push_back (v);
        else if (k == "--play-at") plays.push_back (v);
        else if (k == "--clock") clockMode = (int) v;
    }

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    LiveEngine engine;
    engine.prepare (sr, block);
    engine.setOffline (true);
    juce::int64 clock = 0;
    LogSink sink; sink.clock = &clock; sink.sr = sr;
    engine.setMidiSink (&sink);

    int rc = 0;
    {
        ShowController show (engine, fm);
        LoadDefaults defaults;
        defaults.clickOuts = { clickOut - 1 };
        defaults.ramPreload = ! streaming;
        engine.setMidiClockMode (clockMode);
        show.setDefaults (defaults);
        auto in = juce::File::getCurrentWorkingDirectory().getChildFile (args[1]);
        juce::String err;
        if (in.isDirectory())
            show.loadSongsAsSet ({ in }, in.getParentDirectory().getChildFile ("adhoc.json"));
        else if (! show.loadSet (in, err))
        {
            out ("ERROR " + err);
            return 1;
        }
        for (auto& p : show.takeProblems()) out ("PROBLEM " + p);

        const auto total = (juce::int64) (seconds * sr);
        juce::AudioBuffer<float> all (outs, (int) total);
        all.clear();
        juce::AudioBuffer<float> buf (outs, block);

        juce::String lastLine;
        double cuedSince = 0.0;
        while (clock < total)
        {
            const double t = (double) clock / sr;
            const double tEnd = (double) (clock + block) / sr;
            for (auto c : continues) if (c >= t && c < tEnd) { out (juce::String::formatted ("%9.4f  >> CONTINUE", t)); show.continueVamp(); }
            for (auto s : stops)     if (s >= t && s < tEnd) { out (juce::String::formatted ("%9.4f  >> STOP", t)); show.stop(); }
            for (auto s : plays)     if (s >= t && s < tEnd) { out (juce::String::formatted ("%9.4f  >> PLAY", t)); show.play(); }
            for (auto& j : jumps)    if (j.first >= t && j.first < tEnd) { out (juce::String::formatted ("%9.4f  >> JUMP to section %d", t, j.second)); show.jumpToSection (j.second); }

            auto st = show.getStatus();
            if (st.phase == ShowController::Phase::Cued && autoPlay >= 0)
            {
                if (t - cuedSince >= autoPlay)
                {
                    out (juce::String::formatted ("%9.4f  >> PLAY", t));
                    show.play();
                    cuedSince = 1e9;
                }
            }
            else
                cuedSince = t;

            const int n = (int) juce::jmin ((juce::int64) block, total - clock);
            engine.process (buf.getArrayOfWritePointers(), outs, n);
            for (int c = 0; c < outs; ++c)
                all.copyFrom (c, (int) clock, buf, c, 0, n);
            clock += n;
            show.poll();

            st = show.getStatus();
            auto line = ShowController::phaseName (st.phase) + " | #" + juce::String (st.cursor + 1) + " " + st.songName
                        + " | " + st.section + (st.bedName.isNotEmpty() ? " | bed: " + st.bedName : juce::String());
            if (line != lastLine)
            {
                out (juce::String::formatted ("%9.4f  ", (double) clock / sr) + line
                     + juce::String::formatted ("  (pos %.3f, bar %d beat %d, %.1f bpm)", st.positionSec,
                                                st.barBeat.bar, st.barBeat.beat, st.barBeat.bpm));
                lastLine = line;
            }
            for (auto& p : show.takeProblems()) out ("PROBLEM " + p);
        }
        out ("MIDI clock ticks sent: " + juce::String (sink.clockTicks));
        writeWav (juce::File::getCurrentWorkingDirectory().getChildFile (args[2]), all, sr);
        out ("Wrote " + args[2]);
    }
    engine.setMidiSink (nullptr);
    return rc;
}

int main (int argc, char* argv[])
{
    juce::StringArray args;
    for (int i = 1; i < argc; ++i) args.add (argv[i]);

    if (args.size() >= 2 && args[0] == "demo")
    {
        makeDemo (juce::File::getCurrentWorkingDirectory().getChildFile (args[1]));
        return 0;
    }
    if (args.size() >= 1 && args[0] == "render")
        return render (args);

    if (args.size() >= 2 && args[0] == "analyse")
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        juce::Array<juce::File> files;
        double bpm = 0;
        for (int i = 1; i < args.size(); ++i)
        {
            if (args[i] == "--bpm" && i + 1 < args.size()) { bpm = args[++i].getDoubleValue(); continue; }
            files.add (juce::File::getCurrentWorkingDirectory().getChildFile (args[i]));
        }
        auto a = analyseAudio (fm, files, bpm);
        out (juce::String::formatted ("ok=%d bpm=%.2f bar1=%.4f s  ", (int) a.ok, a.bpm, a.startOffsetSec) + a.note);
        return a.ok ? 0 : 2;
    }

    out ("ShedLiveRender demo <dir> | render <set.json|song folder> <out.wav> [--seconds N] [--continue-at T] ...");
    return 1;
}
