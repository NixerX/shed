#pragma once
// Tempo and "where is bar 1" detection for imported stems or full mixes.
#include <juce_audio_formats/juce_audio_formats.h>

namespace shedlive
{

struct Analysis
{
    bool ok = false;
    double bpm = 0.0;            // beats per minute guess (may be half/double: that's what the x2 / /2 buttons are for)
    double startOffsetSec = 0.0; // where bar 1 lands in the files
    int barsMovedBack = 0;       // intro with no beat: bar 1 was moved back this many bars
    juce::String note;
};

// Mixes the files (first maxSeconds), builds an onset envelope and:
//  - knownBpm <= 0: guesses the tempo, then finds bar 1 on that grid
//  - knownBpm  > 0: only finds bar 1, using a beat every 60/knownBpm seconds
Analysis analyseAudio (juce::AudioFormatManager&, const juce::Array<juce::File>& files,
                       double knownBpm = 0.0, double maxSeconds = 90.0, double beatsPerBar = 4.0);

} // namespace shedlive
