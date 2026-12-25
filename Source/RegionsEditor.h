#pragma once
#include "Engine.h"

// "Songs & Markers": the regions in the project (one per song for Shed Live) with their tempo
// list, markers and MIDI program changes / CCs. Changes apply immediately.
class RegionsEditor : public juce::Component,
                      private juce::ListBoxModel
{
public:
    explicit RegionsEditor (Engine&);
    ~RegionsEditor() override;

    // Opens the editor in its own window (deletes itself when closed).
    static void openWindow (Engine&, int selectRegion = -1);
    static void closeWindow();
    static void refresh();   // after regions change elsewhere (the timeline)
    void reloadFromEngine();

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    void selectedRowsChanged (int row) override;

    Region* current();
    void show();
    void commit();
    void addRegion();
    void deleteRegion();
    void setFromPlayhead (bool start);

    Engine& engine;
    juce::ListBox list;
    juce::TextButton addBtn { "+ Song" }, delBtn { "Delete" };

    juce::Label nameL, startL, endL, endModeL, gapL, countL, tempoL, markersL, eventsL, hint;
    juce::TextEditor name, start, end, gap, tempo, markers, events;
    juce::TextButton startPh { "Playhead" }, endPh { "Playhead" };
    juce::ComboBox endMode, countIn;
    bool loading = false, eventsDirty = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RegionsEditor)
};
