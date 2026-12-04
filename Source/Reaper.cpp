#include "Reaper.h"

using namespace juce;

namespace
{
StringArray tokenise (const String& line)
{
    StringArray out;
    auto s = line.trim();
    int i = 0;
    const int n = s.length();
    while (i < n)
    {
        while (i < n && CharacterFunctions::isWhitespace (s[i])) ++i;
        if (i >= n) break;
        const auto q = s[i];
        if (q == '"' || q == '\'' || q == '`')
        {
            const int end = s.indexOfChar (i + 1, q);
            const int e = end < 0 ? n : end;
            out.add (s.substring (i + 1, e));
            i = e + 1;
        }
        else
        {
            int e = i;
            while (e < n && ! CharacterFunctions::isWhitespace (s[e])) ++e;
            out.add (s.substring (i, e));
            i = e;
        }
    }
    return out;
}

struct RItem { double pos = 0, len = 0, soffs = 0; String file; bool mute = false; };
struct RTrack { String name; double vol = 1.0, pan = 0.0; bool mute = false; std::vector<RItem> items; };
struct RMark { int idx = 0; double pos = 0; String name; bool region = false; };

File findMedia (const File& projectDir, const String& rawPath)
{
    // Reaper on Windows writes "Media\file.wav"; on Mac/Linux the backslash is just a character, so normalise.
    const auto path = File::getSeparatorChar() == '/' ? rawPath.replaceCharacter ('\\', '/') : rawPath.replaceCharacter ('/', '\\');
    if (path.length() > 1 && path[1] == ':' && File::getSeparatorChar() == '/')
    {
        // a Windows drive path (C:\...) on Mac/Linux: try the file name next to the project
        auto byName = projectDir.findChildFiles (File::findFiles, true, path.fromLastOccurrenceOf ("/", false, false));
        if (! byName.isEmpty()) return byName.getFirst();
    }
    File f (File::isAbsolutePath (path) ? path : projectDir.getChildFile (path).getFullPathName());
    if (f.existsAsFile()) return f;
    auto rel = projectDir.getChildFile (path);
    if (rel.existsAsFile()) return rel;
    auto flat = projectDir.getChildFile (File (path).getFileName());
    if (flat.existsAsFile()) return flat;
    auto found = projectDir.findChildFiles (File::findFiles, true, File (path).getFileName());
    return found.isEmpty() ? File() : found.getFirst();
}
} // namespace

namespace reaper
{
bool importProject (Engine& engine, const File& rpp, String& report, std::vector<MissingItem>* missingOut)
{
    StringArray lines;
    lines.addLines (rpp.loadFileAsString());
    if (lines.isEmpty() || ! lines[0].trimStart().startsWith ("<REAPER_PROJECT"))
    {
        report = "That doesn't look like a Reaper project.";
        return false;
    }

    double bpm = 120.0;
    int sigNum = 4, sigDen = 4;
    std::vector<RTrack> tracks;
    std::vector<RMark> marks;
    StringArray stack;
    RItem* item = nullptr;
    bool hasTempoEnv = false, skippedMidi = false;
    struct TempoPt { double sec, bpm; int num, den; };
    std::vector<TempoPt> env;

    for (auto raw : lines)
    {
        const auto line = raw.trim();
        if (line.isEmpty()) continue;
        if (line == ">")
        {
            if (stack.isEmpty()) continue;
            const auto closing = stack[stack.size() - 1];
            stack.remove (stack.size() - 1);
            if (closing == "ITEM") item = nullptr;
            continue;
        }

        auto tok = tokenise (line);
        if (tok.isEmpty()) continue;

        if (line.startsWithChar ('<'))
        {
            const auto block = tok[0].substring (1);
            stack.add (block);
            if (block == "TRACK") { tracks.emplace_back(); item = nullptr; }
            else if (block == "ITEM" && ! tracks.empty()) { tracks.back().items.emplace_back(); item = &tracks.back().items.back(); }
            else if (block == "TEMPOENVEX") hasTempoEnv = true;
            else if (block == "SOURCE" && item != nullptr && tok.size() > 1 && tok[1].equalsIgnoreCase ("MIDI")) skippedMidi = true;
            continue;
        }

        const auto key = tok[0];
        const bool inTrack = ! tracks.empty() && stack.contains ("TRACK");
        const bool inItem = item != nullptr && stack.contains ("ITEM");

        if (! stack.isEmpty() && stack[stack.size() - 1] == "TEMPOENVEX" && key == "PT" && tok.size() >= 3)
        {
            // tempo envelope points: "PT <seconds> <bpm> <shape> [num + den * 65536] ..."
            TempoPt pt { tok[1].getDoubleValue(), tok[2].getDoubleValue(), 0, 0 };
            if (tok.size() >= 5)
            {
                const int sig = tok[4].getIntValue();
                if (sig > 0) { pt.num = sig & 0xffff; pt.den = (sig >> 16) & 0xffff; }
            }
            if (pt.bpm > 0.0) env.push_back (pt);
        }
        else if (stack.size() == 1 && key == "TEMPO" && tok.size() >= 2)
        {
            bpm = tok[1].getDoubleValue();
            if (tok.size() >= 4) { sigNum = tok[2].getIntValue(); sigDen = tok[3].getIntValue(); }
        }
        else if (stack.size() == 1 && key == "MARKER" && tok.size() >= 5)
        {
            RMark m;
            m.idx = tok[1].getIntValue();
            m.pos = tok[2].getDoubleValue();
            m.name = tok[3];
            m.region = tok[4].getIntValue() != 0;
            marks.push_back (m);
        }
        else if (inItem)
        {
            if (key == "POSITION") item->pos = tok[1].getDoubleValue();
            else if (key == "LENGTH") item->len = tok[1].getDoubleValue();
            else if (key == "SOFFS") item->soffs = tok[1].getDoubleValue();
            else if (key == "MUTE") item->mute = tok[1].getIntValue() != 0;
            else if (key == "FILE" && tok.size() > 1 && item->file.isEmpty()) item->file = tok[1];
        }
        else if (inTrack && stack.size() == 2)
        {
            auto& t = tracks.back();
            if (key == "NAME" && tok.size() > 1) t.name = tok[1];
            else if (key == "VOLPAN" && tok.size() > 2) { t.vol = tok[1].getDoubleValue(); t.pan = tok[2].getDoubleValue(); }
            else if (key == "MUTESOLO" && tok.size() > 1) t.mute = tok[1].getIntValue() != 0;
        }
    }

    std::sort (env.begin(), env.end(), [] (auto& a, auto& b) { return a.sec < b.sec; });
    // fill in "unchanged" signatures from the point before
    {
        int n = sigNum, d = sigDen;
        for (auto& p : env) { if (p.num > 0 && p.den > 0) { n = p.num; d = p.den; } else { p.num = n; p.den = d; } }
    }
    // tempo in effect at a given time
    auto tempoAt = [&] (double sec) -> TempoPt
    {
        TempoPt cur { 0.0, bpm, sigNum, sigDen };
        for (auto& p : env) if (p.sec <= sec + 1.0e-6) cur = p; else break;
        return cur;
    };
    if (! env.empty())
    {
        const auto first = tempoAt (0.0);
        bpm = first.bpm; sigNum = first.num; sigDen = first.den;
    }
    hasTempoEnv = env.size() > 1;
    engine.setBpm (bpm);
    const auto dir = rpp.getParentDirectory();
    int clips = 0, missing = 0;

    for (auto& rt : tracks)
    {
        bool any = false;
        for (auto& it : rt.items) if (it.file.isNotEmpty()) any = true;
        if (! any) continue;

        auto* t = engine.addTrack (TrackType::Audio, rt.name.isEmpty() ? String ("Track") : rt.name);
        {
            const ScopedLock sl (engine.getLock());
            t->volumeDb = rt.vol > 0.0 ? Decibels::gainToDecibels ((float) rt.vol) : -60.0f;
            t->pan = (float) jlimit (-1.0, 1.0, rt.pan);
            t->mute = rt.mute;
        }
        for (auto& it : rt.items)
        {
            if (it.file.isEmpty() || it.mute) continue;
            auto f = findMedia (dir, it.file);
            if (! f.existsAsFile())
            {
                ++missing;
                report << "Missing: " << it.file << "\n";
                if (missingOut != nullptr)
                    missingOut->push_back ({ engine.getTracks().indexOf (t), it.file, it.pos, it.len, it.soffs });
                continue;
            }
            String err;
            if (auto* c = engine.addAudioClip (*t, f, it.pos, err))
            {
                const ScopedLock sl (engine.getLock());
                c->offset = jlimit (0.0, c->sourceLength, it.soffs);
                c->length = jlimit (0.01, c->sourceLength - c->offset, it.len > 0 ? it.len : c->sourceLength);
                ++clips;
            }
            else report << err << "\n";
        }
    }

    // regions -> songs, markers inside them -> song markers
    std::map<int, std::vector<RMark>> regionParts;
    std::vector<RMark> plain;
    for (auto& m : marks) { if (m.region) regionParts[m.idx].push_back (m); else plain.push_back (m); }
    int regionsMade = 0;
    for (auto& kv : regionParts)
    {
        if (kv.second.size() < 2) continue;
        Region r;
        double a = kv.second[0].pos, b = kv.second[0].pos;
        for (auto& m : kv.second) { a = jmin (a, m.pos); b = jmax (b, m.pos); if (m.name.isNotEmpty()) r.name = m.name; }
        if (r.name.isEmpty()) r.name = "Region " + String (kv.first);
        r.startSec = a;
        r.endSec = b;
        // the song's tempo list: what's in effect at its start, then every change inside it, on whole bars
        auto segFor = [] (const TempoPt& p, int bar)
        {
            shedlive::TempoSegment s;
            s.bar = bar;
            s.num = jlimit (1, 32, p.num);
            s.den = (p.den == 1 || p.den == 2 || p.den == 4 || p.den == 8 || p.den == 16) ? p.den : 4;
            s.pulse = shedlive::defaultPulseFor (s.num, s.den);
            // Reaper's bpm is quarter notes per minute; Shed Live counts in the pulse
            s.bpm = p.bpm / shedlive::pulseQuarters (s.pulse);
            return s;
        };
        r.tempo = { segFor (tempoAt (a), 1) };
        for (auto& p : env)
        {
            if (p.sec <= a + 1.0e-6 || p.sec >= b) continue;
            const int bar = (int) std::lround (r.secToBar (p.sec - a));
            if (bar <= r.tempo.back().bar) { r.tempo.back() = segFor (p, r.tempo.back().bar); continue; }
            r.tempo.push_back (segFor (p, bar));
        }
        for (auto& m : plain)
            if (m.pos >= a && m.pos < b)
                r.markers.push_back ({ jmax (1.0, r.secToBar (m.pos - a)), m.name.isEmpty() ? String ("Marker") : m.name, false });
        std::sort (r.markers.begin(), r.markers.end(), [] (auto& x, auto& y) { return x.bar < y.bar; });
        engine.getRegions().push_back (std::move (r));
        ++regionsMade;
    }

    report = "Imported " + String (clips) + " clip(s) on " + String ((int) tracks.size()) + " track(s) and " + String (regionsMade)
             + " region(s) from " + rpp.getFileName() + " at " + String (bpm, 2) + " bpm.\n"
             + (missing > 0 ? String (missing) + " audio file(s) could not be found.\n" : String())
             + (hasTempoEnv ? "The project has tempo changes: they're in each song's tempo list (Songs & markers). Shed's own timeline uses the first tempo.\n" : String())
             + (skippedMidi ? "MIDI items and effects were not imported.\n" : String("Effects were not imported.\n"))
             + report;
    engine.sendChangeMessage();
    return true;
}

int relinkMissing (Engine& engine, std::vector<MissingItem>& missing, const File& folder)
{
    int found = 0;
    for (auto it = missing.begin(); it != missing.end();)
    {
        auto norm = it->file.replaceCharacter ('\\', '/');
        const auto name = norm.fromLastOccurrenceOf ("/", false, false);
        auto hits = folder.findChildFiles (File::findFiles, true, name.isEmpty() ? norm : name);
        auto& tracks = engine.getTracks();
        if (hits.isEmpty() || it->trackIndex < 0 || it->trackIndex >= tracks.size()) { ++it; continue; }
        String err;
        if (auto* c = engine.addAudioClip (*tracks[it->trackIndex], hits.getFirst(), it->pos, err))
        {
            const ScopedLock sl (engine.getLock());
            c->offset = jlimit (0.0, c->sourceLength, it->soffs);
            c->length = jlimit (0.01, c->sourceLength - c->offset, it->len > 0 ? it->len : c->sourceLength);
            ++found;
            it = missing.erase (it);
        }
        else ++it;
    }
    return found;
}

//==============================================================================
static String q (const String& s) { return "\"" + s.replace ("\"", "'") + "\""; }
static String n6 (double v) { return String (v, 6); }

bool exportProject (Engine& engine, const File& rpp, String& report)
{
    String out;
    const auto dir = rpp.getParentDirectory();
    const auto media = dir.getChildFile ("Media");
    std::map<String, String> copied;   // source path -> relative path written in the .rpp
    StringArray copyErrors;

    // audio sits next to the .rpp (Media/...), referenced with forward slashes: works on Windows, Mac and Linux
    auto relPathFor = [&] (const File& src) -> String
    {
        auto key = src.getFullPathName();
        if (auto it = copied.find (key); it != copied.end()) return it->second;
        String rel;
        if (src.isAChildOf (dir))
            rel = src.getRelativePathFrom (dir).replaceCharacter ('\\', '/');
        else
        {
            media.createDirectory();
            auto dest = media.getChildFile (src.getFileName());
            for (int n = 2; dest.existsAsFile() && dest.getSize() != src.getSize(); ++n)
                dest = media.getChildFile (src.getFileNameWithoutExtension() + "-" + String (n) + src.getFileExtension());
            if (! dest.existsAsFile() && ! src.copyFileTo (dest))
            {
                copyErrors.add (src.getFullPathName());
                rel = src.getFullPathName();   // fall back to where it is
            }
            else
                rel = "Media/" + dest.getFileName();
        }
        copied[key] = rel;
        return rel;
    };

    double bpm = engine.getBpm();
    int num = 4, den = 4;
    if (! engine.getRegions().empty() && ! engine.getRegions().front().tempo.empty())
    {
        auto& s = engine.getRegions().front().tempo.front();
        bpm = s.bpm * shedlive::pulseQuarters (s.pulse); num = s.num; den = s.den;
    }

    out << "<REAPER_PROJECT 0.1 \"7.0/Shed\" " << (int64) Time::currentTimeMillis() / 1000 << "\n";
    out << "  SAMPLERATE " << (int) engine.getSampleRate() << " 0 0\n";
    out << "  TEMPO " << n6 (bpm) << " " << num << " " << den << "\n";

    // each song's tempo list becomes tempo envelope points (square = instant changes)
    struct Pt { double sec, bpm; int num, den; };
    std::vector<Pt> pts;
    for (auto& r : engine.getRegions())
        for (auto& s : r.tempo)
            pts.push_back ({ r.startSec + r.barToSec (s.bar), s.bpm * shedlive::pulseQuarters (s.pulse), s.num, s.den });
    std::sort (pts.begin(), pts.end(), [] (auto& a, auto& b) { return a.sec < b.sec; });
    if (! pts.empty())
    {
        out << "  <TEMPOENVEX\n    ACT 1 -1\n    VIS 1 0 1\n    LANEHEIGHT 0 0\n    ARM 0\n    DEFSHAPE 1 -1 -1\n";
        if (pts.front().sec > 0.0005)
            out << "    PT 0 " << n6 (bpm) << " 1 " << (num + den * 65536) << " 0 1\n";
        for (auto& p : pts)
            out << "    PT " << n6 (p.sec) << " " << n6 (p.bpm) << " 1 " << (p.num + p.den * 65536) << " 0 1\n";
        out << "  >\n";
    }

    int idx = 1;
    for (auto& r : engine.getRegions())
    {
        const double end = r.endSec > r.startSec ? r.endSec : engine.getProjectEndSeconds();
        out << "  MARKER " << idx << " " << n6 (r.startSec) << " " << q (r.name) << " 1 0 1 R {} 0\n";
        out << "  MARKER " << idx << " " << n6 (end) << " \"\" 1 0 1 R {} 0\n";
        ++idx;
        for (auto& m : r.markers)
            out << "  MARKER " << idx++ << " " << n6 (r.startSec + r.barToSec (m.bar)) << " " << q (m.name) << " 0 0 1 B {} 0\n";
    }

    int skippedMidi = 0;
    for (auto* t : engine.getTracks())
    {
        out << "  <TRACK\n";
        out << "    NAME " << q (t->name) << "\n";
        out << "    VOLPAN " << n6 (Decibels::decibelsToGain (t->volumeDb)) << " " << n6 (t->pan) << " -1 -1 1\n";
        out << "    MUTESOLO " << (t->mute ? 1 : 0) << " " << (t->solo ? 1 : 0) << " 0\n";
        if (t->type == TrackType::Midi) skippedMidi += t->midiClips.size();
        for (auto* c : t->audioClips)
        {
            out << "    <ITEM\n";
            out << "      POSITION " << n6 (c->start) << "\n";
            out << "      LENGTH " << n6 (c->length) << "\n";
            out << "      SOFFS " << n6 (c->offset) << "\n";
            out << "      NAME " << q (c->file.getFileName()) << "\n";
            out << "      <SOURCE WAVE\n";
            out << "        FILE " << q (relPathFor (c->file)) << "\n";
            out << "      >\n";
            out << "    >\n";
        }
        out << "  >\n";
    }
    out << ">\n";

    if (! rpp.replaceWithText (out))
    {
        report = "Couldn't write " + rpp.getFullPathName();
        return false;
    }
    report = "Wrote " + rpp.getFileName() + " with " + String (engine.getTracks().size()) + " track(s) and "
             + String ((int) engine.getRegions().size()) + " region(s).\nAudio is in the Media folder next to it, so the folder opens on any computer.\n"
             + (copyErrors.isEmpty() ? String() : "Couldn't copy (left where they are):\n" + copyErrors.joinIntoString ("\n") + "\n")
             + (skippedMidi > 0 ? String (skippedMidi) + " MIDI clip(s) were not included.\n" : String())
             + "Effects and automation are not included.";
    return true;
}
} // namespace reaper
