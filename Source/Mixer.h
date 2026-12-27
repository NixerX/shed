#pragma once
#include "Engine.h"

// Hooks the mixer needs from the main window (which owns plugin editor windows)
struct MixerHooks
{
    std::function<void (juce::AudioPluginInstance*, const juce::String& title)> openPlugin;
    std::function<void (juce::AudioPluginInstance*)> closePlugin;   // close its editor (before the plugin goes away)
    std::function<void (Track&)> toggleMultiOut;
    std::function<void (int busIndex)> removeBus;
};

class MixerPanel;

class MixerWindow : public juce::DocumentWindow
{
public:
    MixerWindow (Engine&, MixerHooks);
    ~MixerWindow() override;
    void closeButtonPressed() override { setVisible (false); }
    void refreshNow();   // rebuild now if tracks / buses changed (call right after deleting a track)
};
