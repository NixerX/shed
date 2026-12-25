#pragma once
#include "Engine.h"

// Standard MIDI file import / export for MIDI clips.
namespace midiio
{
    struct ImportedTrack
    {
        juce::String name;
        MidiClip clip;   // clip.start = 0; notes/ctls in beats from the start of the file
    };

    // Reads a .mid file. Each MIDI file track (or, for type-0 files, each channel) with notes or
    // controllers becomes one ImportedTrack. bpm is set from the file's first tempo, or left alone.
    bool readFile (const juce::File& file, std::vector<ImportedTrack>& out, double& bpm, juce::String& error);

    // Writes clips (their notes and controllers, cut at each clip's end) as a type-1 .mid file.
    // originBeat is the timeline beat that becomes the start of the file.
    bool writeFile (const juce::File& file, const std::vector<const MidiClip*>& clips, double originBeat,
                    double bpm, const juce::String& trackName, juce::String& error);
}
