#pragma once
#include "Engine.h"

class PianoRollEditor;

class PianoRollWindow : public juce::DocumentWindow
{
public:
    // onUndoRedo (redo) is called (asynchronously) when the editor asks for undo / redo, so the main window can
    // run it and close editors whose clips went away.
    PianoRollWindow (Engine&, MidiClip&, std::function<void (PianoRollWindow*)> onClose,
                     std::function<void (bool redo)> onUndoRedo);
    ~PianoRollWindow() override;
    void closeButtonPressed() override;
    MidiClip* getClip() const { return clip; }

private:
    MidiClip* clip;
    std::function<void (PianoRollWindow*)> closeCallback;
};
