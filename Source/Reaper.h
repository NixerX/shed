#pragma once
// Reaper session (.RPP) import and export: tracks, audio clips, tempo (incl. tempo/time-signature changes
// inside songs), markers and regions. Not carried over: effects, automation, MIDI items.
#include "Engine.h"

namespace reaper
{
    struct MissingItem
    {
        int trackIndex = -1;
        juce::String file;          // as written in the .rpp
        double pos = 0, len = 0, soffs = 0;
    };

    bool importProject (Engine&, const juce::File& rpp, juce::String& report, std::vector<MissingItem>* missing = nullptr);

    // Looks for the missing files by name anywhere under `folder` and adds the clips it finds.
    // Found items are removed from `missing`. Returns how many were found.
    int relinkMissing (Engine&, std::vector<MissingItem>& missing, const juce::File& folder);

    // Writes the .rpp and copies the audio into a Media folder next to it (relative paths),
    // so the session opens on any computer.
    bool exportProject (Engine&, const juce::File& rpp, juce::String& report);
}
