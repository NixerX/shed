#include "SongFormat.h"
#include <cmath>
#include <set>

namespace shedlive
{

//==============================================================================
// TempoMap
//==============================================================================
double pulseQuarters (Pulse p)
{
    switch (p)
    {
        case Pulse::Eighth:        return 0.5;
        case Pulse::DottedQuarter: return 1.5;
        case Pulse::Half:          return 2.0;
        case Pulse::Quarter:       break;
    }
    return 1.0;
}

juce::String pulseToString (Pulse p)
{
    switch (p)
    {
        case Pulse::Eighth:        return "eighth";
        case Pulse::DottedQuarter: return "dotted-quarter";
        case Pulse::Half:          return "half";
        case Pulse::Quarter:       break;
    }
    return "quarter";
}

Pulse pulseFromString (const juce::String& s, Pulse fallback)
{
    auto t = s.trim().toLowerCase();
    if (t == "quarter") return Pulse::Quarter;
    if (t == "eighth") return Pulse::Eighth;
    if (t == "dotted-quarter" || t == "dotted quarter") return Pulse::DottedQuarter;
    if (t == "half") return Pulse::Half;
    return fallback;
}

Pulse defaultPulseFor (int num, int den)
{
    if (den == 8 && num % 3 == 0 && num > 3) return Pulse::DottedQuarter;
    if (den == 8 || den == 16) return Pulse::Eighth;
    if (den == 2) return Pulse::Half;
    return Pulse::Quarter;
}

void TempoMap::set (std::vector<TempoSegment> segments)
{
    std::sort (segments.begin(), segments.end(),
               [] (const TempoSegment& a, const TempoSegment& b) { return a.bar < b.bar; });

    if (segments.empty())
        segments.push_back ({});

    segments.front().bar = 1; // the map always starts at bar 1

    input.clear();
    for (auto& s : segments)
    {
        auto t = s;
        t.bpm = juce::jlimit (10.0, 999.0, t.bpm);
        t.num = juce::jlimit (1, 32, t.num);
        t.den = (t.den == 1 || t.den == 2 || t.den == 4 || t.den == 8 || t.den == 16 || t.den == 32) ? t.den : 4;

        if (! input.empty() && input.back().bar == t.bar)
            input.back() = t;  // later entry for the same bar wins
        else
            input.push_back (t);
    }

    segs.clear();
    for (auto& s : input)
    {
        Seg g;
        g.bar = s.bar; g.bpm = s.bpm; g.num = s.num; g.den = s.den; g.pulse = s.pulse;
        const double quarterSec = 60.0 / (s.bpm * pulseQuarters (s.pulse));
        g.pulseSec = quarterSec * pulseQuarters (s.pulse);
        g.denSec = quarterSec * (4.0 / s.den);
        g.barSec = g.denSec * s.num;
        g.startSec = segs.empty() ? 0.0
                                  : segs.back().startSec + (s.bar - segs.back().bar) * segs.back().barSec;
        segs.push_back (g);
    }
}

const TempoMap::Seg& TempoMap::segAt (double seconds) const
{
    jassert (! segs.empty());
    size_t i = 0;
    while (i + 1 < segs.size() && segs[i + 1].startSec <= seconds)
        ++i;
    return segs[i];
}

double TempoMap::secondsForBar (double bar) const
{
    size_t i = 0;
    while (i + 1 < segs.size() && segs[i + 1].bar <= bar)
        ++i;
    auto& s = segs[i];
    return s.startSec + (bar - s.bar) * s.barSec;
}

BarBeat TempoMap::barBeatAt (double seconds) const
{
    auto& s = segAt (seconds);
    const double rel = seconds - s.startSec;
    const double barIdx = std::floor (rel / s.barSec + 1e-9);
    const double inBar = rel - barIdx * s.barSec;
    const double beatF = juce::jmax (0.0, inBar / s.pulseSec);
    const int pulsesPerBar = juce::jmax (1, (int) std::ceil (s.barSec / s.pulseSec - 1e-6));

    BarBeat b;
    b.bar = s.bar + (int) barIdx;
    b.beat = juce::jlimit (1, pulsesPerBar, (int) std::floor (beatF + 1e-9) + 1);
    b.beatFraction = juce::jlimit (0.0, 1.0, beatF - (b.beat - 1));
    b.num = s.num; b.den = s.den; b.bpm = s.bpm; b.pulse = s.pulse;
    return b;
}

double TempoMap::quarterBpmAt (double seconds) const
{
    auto& s = segAt (seconds);
    return s.bpm * pulseQuarters (s.pulse);
}

void TempoMap::forEachClockTick (juce::int64 s0, juce::int64 s1, double sr, const std::function<void (juce::int64)>& fn) const
{
    if (s1 <= s0 || sr <= 0) return;
    for (size_t i = 0; i < segs.size(); ++i)
    {
        auto& g = segs[i];
        const juce::int64 segStart = i == 0 ? std::numeric_limits<juce::int64>::min()
                                            : (juce::int64) std::llround (g.startSec * sr);
        const juce::int64 segEnd = i + 1 < segs.size() ? (juce::int64) std::llround (segs[i + 1].startSec * sr)
                                                       : std::numeric_limits<juce::int64>::max();
        const auto lo = juce::jmax (s0, segStart), hi = juce::jmin (s1, segEnd);
        if (lo >= hi) continue;
        const double tick = (g.pulseSec / pulseQuarters (g.pulse)) / 24.0;
        const auto kLo = (juce::int64) std::floor (((double) lo / sr - g.startSec) / tick) - 1;
        const auto kHi = (juce::int64) std::ceil  (((double) hi / sr - g.startSec) / tick) + 1;
        for (auto k = kLo; k <= kHi; ++k)
        {
            const auto pos = (juce::int64) std::llround ((g.startSec + (double) k * tick) * sr);
            if (pos >= lo && pos < hi) fn (pos);
        }
    }
}

void TempoMap::forEachClick (juce::int64 s0, juce::int64 s1, double sr, int subdiv, const ClickFn& fn) const
{
    if (s1 <= s0 || sr <= 0)
        return;

    for (size_t i = 0; i < segs.size(); ++i)
    {
        auto& g = segs[i];
        const juce::int64 segStart = i == 0 ? std::numeric_limits<juce::int64>::min()
                                            : (juce::int64) std::llround (g.startSec * sr);
        const juce::int64 segEnd = i + 1 < segs.size() ? (juce::int64) std::llround (segs[i + 1].startSec * sr)
                                                       : std::numeric_limits<juce::int64>::max();
        const auto lo = juce::jmax (s0, segStart);
        const auto hi = juce::jmin (s1, segEnd);
        if (lo >= hi)
            continue;

        // clicks per pulse: auto = one per denominator note (6/8 dotted pulse -> 3)
        const int sub = subdiv > 0 ? subdiv
                                   : juce::jmax (1, (int) std::llround (g.pulseSec / g.denSec));
        const double subSec = g.pulseSec / sub;

        const auto barLo = (juce::int64) std::floor (((double) lo / sr - g.startSec) / g.barSec) - 1;
        const auto barHi = (juce::int64) std::ceil  (((double) hi / sr - g.startSec) / g.barSec) + 1;

        for (auto b = barLo; b <= barHi; ++b)
        {
            const double barStart = g.startSec + (double) b * g.barSec;
            for (int j = 0; j * subSec < g.barSec - 1e-9; ++j)
            {
                const auto pos = (juce::int64) std::llround ((barStart + j * subSec) * sr);
                if (pos < lo || pos >= hi)
                    continue;
                fn (pos, j == 0 ? 0 : (j % sub == 0 ? 1 : 2));
            }
        }
    }
}

//==============================================================================
// helpers
//==============================================================================
juce::String endModeToString (EndMode m)
{
    switch (m)
    {
        case EndMode::Segue: return "segue";
        case EndMode::Gap:   return "gap";
        case EndMode::Vamp:  return "vamp";
        case EndMode::Stop:  break;
    }
    return "stop";
}

EndMode endModeFromString (const juce::String& s, EndMode fallback)
{
    auto t = s.trim().toLowerCase();
    if (t == "stop")  return EndMode::Stop;
    if (t == "segue") return EndMode::Segue;
    if (t == "gap")   return EndMode::Gap;
    if (t == "vamp")  return EndMode::Vamp;
    return fallback;
}

juce::String outsToString (const Outs& o)
{
    if (o.empty()) return "-";
    if (o.size() == 2 && o[1] == o[0] + 1)
        return juce::String (o[0] + 1) + "-" + juce::String (o[1] + 1);
    juce::StringArray parts;
    for (auto c : o) parts.add (juce::String (c + 1));
    return parts.joinIntoString (",");
}

Outs outsFromString (const juce::String& text)
{
    Outs o;
    for (auto tok : juce::StringArray::fromTokens (text, ",; ", ""))
    {
        tok = tok.trim();
        if (tok.isEmpty()) continue;
        if (tok.containsChar ('-'))
        {
            auto a = tok.upToFirstOccurrenceOf ("-", false, false).getIntValue();
            auto b = tok.fromFirstOccurrenceOf ("-", false, false).getIntValue();
            for (int c = a; c <= b && c - a < 64; ++c)
                if (c >= 1) o.push_back (c - 1);
        }
        else if (tok.getIntValue() >= 1)
            o.push_back (tok.getIntValue() - 1);
    }
    return o;
}

static Outs outsFromVar (const juce::var& v)
{
    Outs o;
    if (auto* arr = v.getArray())
    {
        for (auto& x : *arr)
            if ((int) x >= 1) o.push_back ((int) x - 1);
    }
    else if (v.isString())
        o = outsFromString (v.toString());
    else if (! v.isVoid() && (int) v >= 1)
        o.push_back ((int) v - 1);
    return o;
}

static juce::var outsToVar (const Outs& o)
{
    juce::Array<juce::var> a;
    for (auto c : o) a.add (c + 1);
    return a;
}

static juce::var get (const juce::var& obj, const char* key, juce::var fallback = {})
{
    if (auto* d = obj.getDynamicObject())
        if (d->hasProperty (key))
            return d->getProperty (key);
    return fallback;
}

static juce::String portable (const juce::File& f, const juce::File& base)
{
    return f.getRelativePathFrom (base).replaceCharacter ('\\', '/');
}

//==============================================================================
// SongDef
//==============================================================================
static bool looksLikeSongJson (const juce::File& f)
{
    if (! f.hasFileExtension ("json")) return false;
    juce::var v;
    if (juce::JSON::parse (f.loadFileAsString(), v).failed()) return false;
    if (auto* d = v.getDynamicObject())
        return d->getProperty ("format").toString() == "shedlive-song"
            || (d->hasProperty ("stems") && ! d->hasProperty ("items"));
    return false;
}

juce::File SongDef::findSongFile (const juce::File& dir)
{
    if (! dir.isDirectory()) return {};
    auto named = dir.getChildFile (dir.getFileName() + ".json");
    if (named.existsAsFile() && looksLikeSongJson (named)) return named;
    auto legacy = dir.getChildFile (legacyFileName);
    if (legacy.existsAsFile()) return legacy;
    for (auto& f : dir.findChildFiles (juce::File::findFiles, false, "*.json"))
        if (looksLikeSongJson (f))
            return f;
    return {};
}

bool SongDef::load (const juce::File& where, juce::String& error)
{
    auto jf = where.isDirectory() ? findSongFile (where) : where;
    if (! jf.existsAsFile())
    {
        error = "No song file in " + where.getFullPathName();
        return false;
    }

    juce::var root;
    auto res = juce::JSON::parse (jf.loadFileAsString(), root);
    if (res.failed() || ! root.isObject())
    {
        error = jf.getFileName() + ": " + (res.failed() ? res.getErrorMessage() : "not a JSON object");
        return false;
    }

    *this = SongDef();
    folder = jf.getParentDirectory();
    jsonFile = jf;
    name = get (root, "name", folder.getFileName()).toString();

    // tempo: either "tempo": [{bar,bpm,num,den}] or "bpm" + "timeSig"
    tempo.clear();
    if (auto* arr = get (root, "tempo").getArray())
    {
        for (auto& t : *arr)
        {
            TempoSegment s;
            s.bar = (int) get (t, "bar", 1);
            s.bpm = (double) get (t, "bpm", 120.0);
            s.num = (int) get (t, "num", 4);
            s.den = (int) get (t, "den", 4);
            s.pulse = pulseFromString (get (t, "pulse", "quarter").toString()); // v0.1 files: quarter BPM
            tempo.push_back (s);
        }
    }
    if (tempo.empty())
    {
        TempoSegment s;
        s.bpm = (double) get (root, "bpm", 120.0);
        auto sig = get (root, "timeSig", "4/4").toString();
        s.num = juce::jmax (1, sig.upToFirstOccurrenceOf ("/", false, false).getIntValue());
        s.den = juce::jmax (1, sig.fromFirstOccurrenceOf ("/", false, false).getIntValue());
        tempo.push_back (s);
    }

    countInBars = juce::jlimit (-1, 8, (int) get (root, "countInBars", -1));
    midiClockOff = get (root, "midiClock", "default").toString() == "off";
    warnSec = (double) get (root, "warnSec", -1.0);
    alertSec = (double) get (root, "alertSec", -1.0);

    if (auto* arr = get (root, "markers").getArray())
        for (auto& m : *arr)
        {
            MarkerDef d;
            d.bar = (double) get (m, "bar", 1.0);
            d.name = get (m, "name", "").toString();
            d.vamp = (bool) get (m, "vamp", false);
            d.cueFile = get (m, "cue", "").toString();
            markers.push_back (d);
        }
    std::sort (markers.begin(), markers.end(), [] (auto& a, auto& b) { return a.bar < b.bar; });

    if (auto* arr = get (root, "stems").getArray())
        for (auto& s : *arr)
        {
            StemDef d;
            d.file = get (s, "file", "").toString();
            d.name = get (s, "name", juce::File::createFileWithoutCheckingPath (d.file).getFileNameWithoutExtension()).toString();
            d.outs = outsFromVar (get (s, "out"));
            d.gainDb = (float) (double) get (s, "gainDb", 0.0);
            d.mute = (bool) get (s, "mute", false);
            d.pad = (bool) get (s, "pad", false);
            if (d.file.isNotEmpty())
                stems.push_back (d);
        }

    auto c = get (root, "click");
    if (c.isObject())
    {
        auto mode = get (c, "mode", "generate").toString().toLowerCase();
        click.mode = mode == "file" ? ClickDef::Mode::File : mode == "off" ? ClickDef::Mode::Off : ClickDef::Mode::Generate;
        click.file = get (c, "file", "").toString();
        click.outs = outsFromVar (get (c, "out"));
        click.gainDb = (float) (double) get (c, "gainDb", -6.0);
        click.subdiv = juce::jlimit (0, 8, (int) get (c, "subdiv", 0));
        click.accentOne = (bool) get (c, "accentOne", true);
        click.accentPulse = (bool) get (c, "accentPulse", true);
        click.accentHz = (float) (double) get (c, "accentHz", 1600.0);
        click.beatHz = (float) (double) get (c, "beatHz", 1100.0);
        click.secondary = (bool) get (c, "secondary", false);
        click.outs2 = outsFromVar (get (c, "out2"));
        click.gainDb2 = (float) (double) get (c, "gainDb2", -12.0);
        click.subdiv2 = juce::jlimit (0, 8, (int) get (c, "subdiv2", 2));
        click.hz2 = (float) (double) get (c, "hz2", 800.0);
    }

    auto cue = get (root, "cues");
    if (cue.isObject())
    {
        cueOuts = outsFromVar (get (cue, "out"));
        cueGainDb = (float) (double) get (cue, "gainDb", 0.0);
        cueLeadBars = (double) get (cue, "leadBars", 1.0);
    }

    midiFile = get (root, "midi", "").toString();

    auto e = get (root, "end");
    if (e.isObject())
    {
        end = endModeFromString (get (e, "mode", "stop").toString());
        gapSeconds = (double) get (e, "gapSeconds", 5.0);
    }
    else if (e.isString())
        end = endModeFromString (e.toString());

    lengthSeconds = (double) get (root, "lengthSeconds", 0.0);
    startOffsetSec = (double) get (root, "startOffsetSec", 0.0);

    if (auto* r = get (root, "midiRoutes").getDynamicObject())
        for (auto& p : r->getProperties())
        {
            const int ch = p.name.toString().getIntValue();
            if (ch >= 1 && ch <= 16)
                midiRoutes[(size_t) ch - 1] = p.value.toString();
        }
    return true;
}

juce::var SongDef::toVar() const
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("format", "shedlive-song");
    root->setProperty ("version", 2);
    root->setProperty ("name", name);

    juce::Array<juce::var> t;
    for (auto& s : tempo)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("bar", s.bar);
        o->setProperty ("bpm", s.bpm);
        o->setProperty ("num", s.num);
        o->setProperty ("den", s.den);
        o->setProperty ("pulse", pulseToString (s.pulse));
        t.add (juce::var (o));
    }
    root->setProperty ("tempo", t);
    if (countInBars >= 0) root->setProperty ("countInBars", countInBars);
    if (midiClockOff) root->setProperty ("midiClock", "off");
    if (warnSec >= 0) root->setProperty ("warnSec", warnSec);
    if (alertSec >= 0) root->setProperty ("alertSec", alertSec);

    juce::Array<juce::var> m;
    for (auto& d : markers)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("bar", d.bar);
        o->setProperty ("name", d.name);
        if (d.vamp) o->setProperty ("vamp", true);
        if (d.cueFile.isNotEmpty()) o->setProperty ("cue", d.cueFile);
        m.add (juce::var (o));
    }
    root->setProperty ("markers", m);

    juce::Array<juce::var> st;
    for (auto& d : stems)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("name", d.name);
        o->setProperty ("file", d.file);
        o->setProperty ("out", outsToVar (d.outs));
        if (d.gainDb != 0.0f) o->setProperty ("gainDb", d.gainDb);
        if (d.mute) o->setProperty ("mute", true);
        if (d.pad) o->setProperty ("pad", true);
        st.add (juce::var (o));
    }
    root->setProperty ("stems", st);

    auto* c = new juce::DynamicObject();
    c->setProperty ("mode", click.mode == ClickDef::Mode::File ? "file" : click.mode == ClickDef::Mode::Off ? "off" : "generate");
    if (click.file.isNotEmpty()) c->setProperty ("file", click.file);
    c->setProperty ("out", outsToVar (click.outs));
    c->setProperty ("gainDb", click.gainDb);
    c->setProperty ("subdiv", click.subdiv);
    c->setProperty ("accentOne", click.accentOne);
    c->setProperty ("accentPulse", click.accentPulse);
    c->setProperty ("accentHz", click.accentHz);
    c->setProperty ("beatHz", click.beatHz);
    if (click.secondary)
    {
        c->setProperty ("secondary", true);
        c->setProperty ("out2", outsToVar (click.outs2));
        c->setProperty ("gainDb2", click.gainDb2);
        c->setProperty ("subdiv2", click.subdiv2);
        c->setProperty ("hz2", click.hz2);
    }
    root->setProperty ("click", juce::var (c));

    auto* cu = new juce::DynamicObject();
    cu->setProperty ("out", outsToVar (cueOuts));
    cu->setProperty ("gainDb", cueGainDb);
    cu->setProperty ("leadBars", cueLeadBars);
    root->setProperty ("cues", juce::var (cu));

    if (midiFile.isNotEmpty()) root->setProperty ("midi", midiFile);

    auto* e = new juce::DynamicObject();
    e->setProperty ("mode", endModeToString (end));
    e->setProperty ("gapSeconds", gapSeconds);
    root->setProperty ("end", juce::var (e));

    if (lengthSeconds > 0) root->setProperty ("lengthSeconds", lengthSeconds);
    if (startOffsetSec != 0.0) root->setProperty ("startOffsetSec", startOffsetSec);

    auto* routes = new juce::DynamicObject();
    for (size_t i = 0; i < midiRoutes.size(); ++i)
        if (midiRoutes[i].isNotEmpty())
            routes->setProperty (juce::String ((int) i + 1), midiRoutes[i]);
    if (routes->getProperties().size() > 0)
        root->setProperty ("midiRoutes", juce::var (routes));
    else
        delete routes;
    return juce::var (root);
}

bool SongDef::save (juce::String& error)
{
    if (! folder.isDirectory() && ! folder.createDirectory())
    {
        error = "Can't create " + folder.getFullPathName();
        return false;
    }
    if (name.trim().isEmpty())
        name = folder.getFileName();

    auto f = folder.getChildFile (juce::File::createLegalFileName (name.trim()) + ".json");
    if (! f.replaceWithText (juce::JSON::toString (toVar(), false)))
    {
        error = "Can't write " + f.getFullPathName();
        return false;
    }
    // renamed, or upgraded from v0.1's song.json: remove the old file so there's only one
    if (jsonFile.existsAsFile() && jsonFile != f && jsonFile.getParentDirectory() == folder)
        jsonFile.deleteFile();
    jsonFile = f;
    return true;
}

bool SongDef::saveIntoLibrary (const juce::File& libraryDir, juce::String& error)
{
    if (name.trim().isEmpty())
    {
        error = "Give the song a name first";
        return false;
    }
    auto dest = libraryDir.getChildFile (juce::File::createLegalFileName (name.trim()));
    if (dest == folder)
        return save (error);
    if (dest.exists() && ! dest.findChildFiles (juce::File::findFilesAndDirectories, false).isEmpty())
    {
        error = "There's already a song folder called " + dest.getFileName();
        return false;
    }
    if (! dest.createDirectory())
    {
        error = "Can't create " + dest.getFullPathName();
        return false;
    }

    auto copyIn = [&] (juce::String& rel) -> bool
    {
        if (rel.isEmpty()) return true;
        auto src = folder.getChildFile (rel);
        auto target = dest.getChildFile (src.getFileName());
        if (! src.existsAsFile() || ! src.copyFileTo (target))
        {
            error = "Couldn't copy " + src.getFullPathName();
            return false;
        }
        rel = target.getFileName();
        return true;
    };

    for (auto& s : stems)
        if (! copyIn (s.file)) return false;
    for (auto& m : markers)
        if (! copyIn (m.cueFile)) return false;
    if (! copyIn (midiFile) || ! copyIn (click.file))
        return false;

    folder = dest;
    jsonFile = juce::File();
    return save (error);
}

// "01_Drums" -> 1, "Drums_12" -> 12, else 0
static int numberFromName (const juce::String& base, juce::String& cleanName)
{
    auto lead = base.initialSectionContainingOnly ("0123456789");
    if (lead.isNotEmpty() && lead.length() < base.length()
        && juce::String ("_- .").containsChar (base[lead.length()]))
    {
        cleanName = base.substring (lead.length() + 1);
        return lead.getIntValue();
    }

    int i = base.length();
    while (i > 0 && juce::CharacterFunctions::isDigit (base[i - 1])) --i;
    if (i < base.length() && i > 1 && juce::String ("_- .").containsChar (base[i - 1]))
    {
        cleanName = base.substring (0, i - 1);
        return base.substring (i).getIntValue();
    }
    cleanName = base;
    return 0;
}

SongDef SongDef::fromWavFolder (const juce::File& dir, const std::function<int (const juce::File&)>& channelCount)
{
    SongDef s;
    s.folder = dir;
    s.name = dir.getFileName();

    auto files = dir.findChildFiles (juce::File::findFiles, false, "*.wav;*.WAV;*.aif;*.aiff;*.flac");
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
               { return a.getFileName().compareNatural (b.getFileName()) < 0; });

    std::set<int> used;
    struct Pending { juce::File f; juce::String name; int num; int ch; };
    std::vector<Pending> list;
    for (auto& f : files)
    {
        juce::String clean;
        auto n = numberFromName (f.getFileNameWithoutExtension(), clean);
        auto ch = juce::jlimit (1, 2, channelCount ? channelCount (f) : 1);
        list.push_back ({ f, clean.replaceCharacter ('_', ' ').trim(), n, ch });
    }

    // numbered first (claim their outputs), then the rest fill the gaps
    for (int pass = 0; pass < 2; ++pass)
        for (auto& p : list)
        {
            if ((pass == 0) != (p.num > 0)) continue;

            StemDef d;
            d.file = p.f.getFileName();
            d.name = p.name.isNotEmpty() ? p.name : p.f.getFileNameWithoutExtension();

            int first = p.num > 0 ? p.num - 1 : -1;
            if (first < 0 || used.count (first) || (p.ch == 2 && used.count (first + 1)))
            {
                first = 0;
                while (used.count (first) || (p.ch == 2 && used.count (first + 1)))
                    ++first;
            }
            for (int c = 0; c < p.ch; ++c)
            {
                d.outs.push_back (first + c);
                used.insert (first + c);
            }
            s.stems.push_back (d);
        }

    // click.outs stays empty = the default click output from Settings

    if (auto mid = dir.findChildFiles (juce::File::findFiles, false, "*.mid;*.midi"); ! mid.isEmpty())
        s.midiFile = mid[0].getFileName();

    return s;
}

//==============================================================================
// SetDef
//==============================================================================
bool SetDef::load (const juce::File& f, juce::String& error)
{
    juce::var root;
    auto res = juce::JSON::parse (f.loadFileAsString(), root);
    if (res.failed() || ! root.isObject())
    {
        error = f.getFileName() + ": " + (res.failed() ? res.getErrorMessage() : "not a JSON object");
        return false;
    }

    *this = SetDef();
    file = f;
    name = get (root, "name", f.getFileNameWithoutExtension()).toString();

    if (auto* arr = get (root, "items").getArray())
        for (auto& v : *arr)
        {
            SetItem it;
            if (get (v, "interlude").isString())
            {
                it.type = SetItem::Type::Interlude;
                it.path = get (v, "interlude").toString();
                auto o = outsFromVar (get (v, "out"));
                if (! o.empty()) it.outs = o;
                it.gainDb = (float) (double) get (v, "gainDb", 0.0);
                it.fadeSeconds = (double) get (v, "fadeSeconds", 3.0);
                it.displayName = get (v, "name", "").toString();
                if (it.displayName.isEmpty())
                    it.displayName = juce::File::createFileWithoutCheckingPath (it.path).getFileNameWithoutExtension();
            }
            else
            {
                it.path = get (v, "song", "").toString();
                if (it.path.isEmpty()) continue;
                auto e = get (v, "end");
                if (e.isString())
                {
                    it.overrideEnd = true;
                    it.end = endModeFromString (e.toString());
                }
                it.gapSeconds = (double) get (v, "gapSeconds", -1.0);
                it.countInBars = (int) get (v, "countInBars", -1);

                SongDef sd; juce::String err;
                it.displayName = sd.load (resolve (it), err) ? sd.name
                                                             : juce::File::createFileWithoutCheckingPath (it.path).getFileName();
            }
            items.push_back (it);
        }
    return true;
}

bool SetDef::save (juce::String& error) const
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("format", "shedlive-set");
    root->setProperty ("version", 1);
    root->setProperty ("name", name);

    juce::Array<juce::var> arr;
    for (auto& it : items)
    {
        auto* o = new juce::DynamicObject();
        if (it.type == SetItem::Type::Interlude)
        {
            o->setProperty ("interlude", it.path);
            if (it.displayName.isNotEmpty()) o->setProperty ("name", it.displayName);
            o->setProperty ("out", outsToVar (it.outs));
            o->setProperty ("gainDb", it.gainDb);
            o->setProperty ("fadeSeconds", it.fadeSeconds);
        }
        else
        {
            o->setProperty ("song", it.path);
            if (it.overrideEnd) o->setProperty ("end", endModeToString (it.end));
            if (it.gapSeconds >= 0) o->setProperty ("gapSeconds", it.gapSeconds);
            if (it.countInBars >= 0) o->setProperty ("countInBars", it.countInBars);
        }
        arr.add (juce::var (o));
    }
    root->setProperty ("items", arr);

    if (! file.replaceWithText (juce::JSON::toString (juce::var (root), false)))
    {
        error = "Can't write " + file.getFullPathName();
        return false;
    }
    return true;
}

juce::File SetDef::resolve (const SetItem& it) const
{
    return file.getParentDirectory().getChildFile (it.path);
}

juce::String relativePathForSet (const juce::File& target, const juce::File& setFile)
{
    return portable (target, setFile.getParentDirectory());
}

} // namespace shedlive
