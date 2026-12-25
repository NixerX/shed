#pragma once
// Regions (one per song), their tempo lists, markers and MIDI events (program changes / CCs).
// Everything about a song that Shed Live needs lives in its Region, so Export Song / Export Set
// is a straight copy into the Shed Live song format.
#include <juce_core/juce_core.h>
#include "../Live/Core/SongFormat.h"

struct SongEvent
{
    enum Type { ProgramChange = 0, ControlChange = 1 };
    double sec = 0.0;      // seconds after the region start (bar 1)
    int type = ProgramChange;
    int channel = 1;       // 1-16
    int number = 0;        // program or CC number
    int value = 0;         // CC value
};

struct SongMarker
{
    double bar = 1.0;      // bars in the region, 1 = region start
    juce::String name;
    bool vamp = false;
};

struct Region
{
    juce::String name { "Song" };
    double startSec = 0.0;   // where bar 1 of the song sits on the Shed timeline
    double endSec = 0.0;     // 0 = end of the project
    std::vector<shedlive::TempoSegment> tempo { shedlive::TempoSegment {} };
    int endMode = 0;         // shedlive::EndMode as int: stop, segue, gap, vamp
    double gapSec = 5.0;
    int countInBars = -1;    // -1 = Shed Live default
    std::vector<SongMarker> markers;
    std::vector<SongEvent> events;

    shedlive::TempoMap tempoMap() const;
    double barToSec (double bar) const;
    double secToBar (double sec) const;
};

namespace songmap
{
    juce::String tempoToText (const std::vector<shedlive::TempoSegment>&);
    std::vector<shedlive::TempoSegment> tempoFromText (const juce::String&);

    juce::String markersToText (const std::vector<SongMarker>&);
    std::vector<SongMarker> markersFromText (const juce::String&);

    juce::String eventsToText (const Region&);
    std::vector<SongEvent> eventsFromText (const Region&, const juce::String&);

    std::unique_ptr<juce::XmlElement> regionToXml (const Region&);
    Region regionFromXml (const juce::XmlElement&);

    juce::String timeToText (double sec);       // m:ss.mmm
    double timeFromText (const juce::String&);  // "1:23.5", "83.5" -> seconds
}
