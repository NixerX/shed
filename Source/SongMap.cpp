#include "SongMap.h"

using namespace shedlive;

shedlive::TempoMap Region::tempoMap() const
{
    TempoMap m;
    m.set (tempo.empty() ? std::vector<TempoSegment> { TempoSegment {} } : tempo);
    return m;
}

double Region::barToSec (double bar) const { return tempoMap().secondsForBar (bar); }

double Region::secToBar (double sec) const
{
    auto m = tempoMap();
    double lo = -64.0, hi = 20000.0;
    for (int i = 0; i < 60; ++i)
    {
        const double mid = 0.5 * (lo + hi);
        if (m.secondsForBar (mid) < sec) lo = mid; else hi = mid;
    }
    return 0.5 * (lo + hi);
}

namespace songmap
{
static juce::String num (double v, int dp = 3)
{
    auto s = juce::String (v, dp);
    if (s.containsChar ('.')) s = s.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    return s;
}

static const char* pulseCodes[] = { "q", "e", "dq", "h" };

juce::String tempoToText (const std::vector<TempoSegment>& segs)
{
    juce::StringArray lines;
    for (auto& s : segs)
        lines.add (juce::String (s.bar) + "  " + num (s.bpm, 3) + "  " + juce::String (s.num) + "/" + juce::String (s.den)
                   + (s.pulse != Pulse::Quarter ? juce::String ("  ") + pulseCodes[(int) s.pulse] : juce::String()));
    return lines.joinIntoString ("\n");
}

std::vector<TempoSegment> tempoFromText (const juce::String& text)
{
    std::vector<TempoSegment> out;
    for (auto line : juce::StringArray::fromLines (text))
    {
        auto tok = juce::StringArray::fromTokens (line.trim(), " \t;,", "");
        tok.removeEmptyStrings();
        if (tok.size() < 2) continue;
        TempoSegment s;
        s.bar = juce::jmax (1, tok[0].getIntValue());
        s.bpm = juce::jlimit (20.0, 400.0, tok[1].getDoubleValue());
        if (tok.size() > 2 && tok[2].containsChar ('/'))
        {
            s.num = juce::jlimit (1, 32, tok[2].upToFirstOccurrenceOf ("/", false, false).getIntValue());
            s.den = tok[2].fromFirstOccurrenceOf ("/", false, false).getIntValue();
            if (s.den != 1 && s.den != 2 && s.den != 4 && s.den != 8 && s.den != 16) s.den = 4;
        }
        s.pulse = defaultPulseFor (s.num, s.den);
        if (tok.size() > 3)
        {
            const auto p = tok[3].toLowerCase();
            for (int i = 0; i < 4; ++i)
                if (p == pulseCodes[i]) s.pulse = (Pulse) i;
        }
        out.push_back (s);
    }
    if (out.empty()) out.push_back ({});
    std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.bar < b.bar; });
    out.front().bar = 1;
    return out;
}

juce::String markersToText (const std::vector<SongMarker>& ms)
{
    juce::StringArray lines;
    for (auto& m : ms)
        lines.add (num (m.bar) + "  " + m.name + (m.vamp ? "  vamp" : ""));
    return lines.joinIntoString ("\n");
}

std::vector<SongMarker> markersFromText (const juce::String& text)
{
    std::vector<SongMarker> out;
    for (auto line : juce::StringArray::fromLines (text))
    {
        line = line.trim();
        if (line.isEmpty()) continue;
        const auto first = line.initialSectionNotContaining (" \t");
        SongMarker m;
        m.bar = juce::jmax (1.0, first.getDoubleValue());
        auto rest = line.substring (first.length()).trim();
        if (rest.endsWithIgnoreCase (" vamp") || rest.equalsIgnoreCase ("vamp"))
        {
            m.vamp = true;
            rest = rest.dropLastCharacters (4).trim();
        }
        m.name = rest.isEmpty() ? juce::String ("Section") : rest;
        out.push_back (m);
    }
    std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.bar < b.bar; });
    return out;
}

juce::String eventsToText (const Region& r)
{
    juce::StringArray lines;
    for (auto& e : r.events)
    {
        const auto bar = num (r.secToBar (e.sec), 3);
        if (e.type == SongEvent::ProgramChange)
            lines.add (bar + "  PC  " + juce::String (e.channel) + "  " + juce::String (e.number));
        else
            lines.add (bar + "  CC  " + juce::String (e.channel) + "  " + juce::String (e.number) + "  " + juce::String (e.value));
    }
    return lines.joinIntoString ("\n");
}

std::vector<SongEvent> eventsFromText (const Region& r, const juce::String& text)
{
    std::vector<SongEvent> out;
    auto map = r.tempoMap();
    for (auto line : juce::StringArray::fromLines (text))
    {
        auto tok = juce::StringArray::fromTokens (line.trim(), " \t,;", "");
        tok.removeEmptyStrings();
        if (tok.size() < 4) continue;
        SongEvent e;
        e.sec = juce::jmax (0.0, map.secondsForBar (tok[0].getDoubleValue()));
        const auto kind = tok[1].toUpperCase();
        if (kind == "PC") e.type = SongEvent::ProgramChange;
        else if (kind == "CC") e.type = SongEvent::ControlChange;
        else continue;
        e.channel = juce::jlimit (1, 16, tok[2].getIntValue());
        e.number = juce::jlimit (0, 127, tok[3].getIntValue());
        e.value = e.type == SongEvent::ControlChange && tok.size() > 4 ? juce::jlimit (0, 127, tok[4].getIntValue()) : 0;
        out.push_back (e);
    }
    std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.sec < b.sec; });
    return out;
}

juce::String timeToText (double sec)
{
    sec = juce::jmax (0.0, sec);
    const int m = (int) (sec / 60.0);
    return juce::String (m) + ":" + juce::String (sec - m * 60.0, 3).paddedLeft ('0', 6);
}

double timeFromText (const juce::String& t)
{
    const auto s = t.trim();
    if (s.containsChar (':'))
        return s.upToFirstOccurrenceOf (":", false, false).getIntValue() * 60.0
               + s.fromFirstOccurrenceOf (":", false, false).getDoubleValue();
    return s.getDoubleValue();
}

std::unique_ptr<juce::XmlElement> regionToXml (const Region& r)
{
    auto x = std::make_unique<juce::XmlElement> ("Region");
    x->setAttribute ("name", r.name);
    x->setAttribute ("start", r.startSec);
    x->setAttribute ("end", r.endSec);
    x->setAttribute ("endMode", r.endMode);
    x->setAttribute ("gap", r.gapSec);
    x->setAttribute ("countIn", r.countInBars);
    x->setAttribute ("tempo", tempoToText (r.tempo));
    for (auto& m : r.markers)
    {
        auto* e = x->createNewChildElement ("Marker");
        e->setAttribute ("bar", m.bar);
        e->setAttribute ("name", m.name);
        e->setAttribute ("vamp", m.vamp);
    }
    for (auto& v : r.events)
    {
        auto* e = x->createNewChildElement ("Event");
        e->setAttribute ("sec", v.sec);
        e->setAttribute ("type", v.type);
        e->setAttribute ("ch", v.channel);
        e->setAttribute ("num", v.number);
        e->setAttribute ("val", v.value);
    }
    return x;
}

Region regionFromXml (const juce::XmlElement& x)
{
    Region r;
    r.name = x.getStringAttribute ("name", "Song");
    r.startSec = x.getDoubleAttribute ("start");
    r.endSec = x.getDoubleAttribute ("end");
    r.endMode = x.getIntAttribute ("endMode", 0);
    r.gapSec = x.getDoubleAttribute ("gap", 5.0);
    r.countInBars = x.getIntAttribute ("countIn", -1);
    r.tempo = tempoFromText (x.getStringAttribute ("tempo", "1 120 4/4"));
    for (auto* e : x.getChildWithTagNameIterator ("Marker"))
        r.markers.push_back ({ e->getDoubleAttribute ("bar", 1.0), e->getStringAttribute ("name"), e->getBoolAttribute ("vamp") });
    for (auto* e : x.getChildWithTagNameIterator ("Event"))
    {
        SongEvent v;
        v.sec = e->getDoubleAttribute ("sec");
        v.type = e->getIntAttribute ("type");
        v.channel = e->getIntAttribute ("ch", 1);
        v.number = e->getIntAttribute ("num");
        v.value = e->getIntAttribute ("val");
        r.events.push_back (v);
    }
    return r;
}
} // namespace songmap
