#pragma once
#include "Engine.h"

struct ExportSettings
{
    juce::String name;
    bool mixWav = true, mixMp3 = true, stemsWav = true, stemsMp3 = false;
    int mp3Quality = 23;

    struct Stem
    {
        Engine::StemSource source;
        juce::String label;   // used in the file name
        bool include = true;
        bool mono = false;
    };
    std::vector<Stem> stems;
};

// The export window: mix (WAV / MP3), and a list of every channel that can be a stem - tracks, the separate outputs
// of multi-out instruments, and buses - each with its own mono / stereo choice.
class ExportDialog : public juce::Component
{
public:
    ExportDialog (Engine&, const juce::String& defaultName, std::function<void (const ExportSettings&)> onExport);
    ~ExportDialog() override;

    static void show (Engine&, const juce::String& defaultName, std::function<void (const ExportSettings&)> onExport);

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    struct Row;
    void setAllMono (int mode);   // 0 auto, 1 all stereo, 2 all mono
    void close();

    Engine& engine;
    std::function<void (const ExportSettings&)> callback;
    juce::Label nameLabel, stemsLabel, mp3Label;
    juce::TextEditor nameEd;
    juce::ToggleButton mixWav { "Master mix - WAV (24-bit)" }, mixMp3 { "Master mix - MP3" },
                       stemsWav { "Stems as WAV" }, stemsMp3 { "Stems as MP3 too" };
    juce::ComboBox quality;
    juce::TextButton autoB { "Auto mono/stereo" }, allStereoB { "All stereo" }, allMonoB { "All mono" },
                     allB { "All" }, noneB { "None" }, exportB { "Choose folder & export" }, cancelB { "Cancel" };
    juce::Viewport viewport;
    juce::Component list;
    juce::OwnedArray<Row> rows;
};
