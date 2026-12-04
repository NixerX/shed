#pragma once
// The song editor: everything in a song file, edited in the app.
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "SongFormat.h"

class SongEditor : public juce::Component
{
public:
    // isNew: an import. Saving copies the stems into <library>/<Name>/ instead of saving in place.
    SongEditor (juce::AudioFormatManager&, shedlive::SongDef, bool isNew, juce::StringArray midiOutputNames);
    ~SongEditor() override;

    // Where imports go. Return an empty File and the editor asks with a folder chooser.
    std::function<juce::File()> getLibraryDir;
    std::function<void (const juce::File&)> onLibraryDirChosen;
    std::function<void (const shedlive::SongDef&)> onSaved;

    // Opens the editor in its own window. The window deletes itself when closed.
    static SongEditor* openWindow (SongEditor* editor, const juce::String& title);

    void resized() override;
    void paint (juce::Graphics&) override;

    // The selected interface's output count; fills the Out dropdowns (singles and stereo pairs).
    static void setOutputCount (int numOutputs);
    static int outputCount();
    static void fillOutBox (juce::ComboBox&, const juce::String& value, const juce::String& hint);

    void detectTempo();   // guess BPM + bar 1 (runs in the background)
    void findBarOne();    // bar 1 only, with the BPM that's typed in

private:
    struct TempoRow;
    struct StemRow;
    struct MarkerRow;
    class Content;

    shedlive::SongDef collect() const;
    void load (const shedlive::SongDef&);
    void save();
    void finishSave (shedlive::SongDef, const juce::File& libraryDir);
    void close();
    void addStemFiles (const juce::Array<juce::File>&);
    void nudge (double seconds);
    double pulseSeconds() const;
    double barSeconds() const;
    double beatsPerBar() const;
    juce::Array<juce::File> analysisFiles() const;
    void layoutContent();
    void setStatus (const juce::String&, bool warn = false);

    juce::AudioFormatManager& formats;
    shedlive::SongDef original;
    bool isNew;
    juce::StringArray midiOuts;

    std::unique_ptr<Content> content;
    juce::Viewport viewport;
    juce::TextButton saveBtn { "Save" }, cancelBtn { "Cancel" };
    juce::Label status;
    std::unique_ptr<juce::FileChooser> chooser;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SongEditor)
};
