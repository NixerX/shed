#pragma once
// Shed <-> Shed Live: export regions as songs / sets, and import Shed Live sets as regions.
#include "Engine.h"

namespace liveexport
{
    // Renders each region's stems (from its bar 1), writes the MIDI file and <Name>.json into
    // <outDir>/<Song name>/, and, when setName is not empty, <outDir>/<setName>.json in region order.
    // Shows its own progress window and result message, then deletes itself.
    void exportRegions (Engine&, const std::vector<int>& regionIndexes, const juce::File& outDir, const juce::String& setName);

    // Brings a Shed Live set (or a single song folder / song json) into the project, one region per song,
    // after the current end of the project. Returns false and fills `report` if nothing could be read.
    bool importLiveSet (Engine&, const juce::File& setOrSongFile, juce::String& report);

    // The MIDI file for one song: note clips, clip PC/CC (on each track's channel) and the song's typed events.
    bool writeSongMidi (Engine&, const Region&, double endSec, const juce::File& dest);
}
