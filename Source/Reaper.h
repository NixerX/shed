#pragma once
// Reaper session (.RPP) import and export: tracks, audio clips, tempo, markers and regions.
// Not carried over: effects, automation, tempo envelopes, MIDI items.
#include "Engine.h"

namespace reaper
{
    bool importProject (Engine&, const juce::File& rpp, juce::String& report);
    bool exportProject (Engine&, const juce::File& rpp, juce::String& report);
}
