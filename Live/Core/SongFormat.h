#pragma once
// Shed Live — song / set file format and tempo map.
// Only depends on juce_core so Shed (the DAW) can include it to export songs.
#include <juce_core/juce_core.h>
#include <vector>
#include <functional>

namespace shedlive
{

//==============================================================================
// Tempo map. Tempo is in quarter notes per minute (like every DAW). The click
// ticks once per denominator note: 4/4 = 4 quarter clicks, 6/8 = 6 eighth clicks.
struct TempoSegment
{
    int bar = 1;        // 1-based bar this segment starts on
    double bpm = 120.0;
    int num = 4, den = 4;
};

struct BarBeat
{
    int bar = 1;         // 1-based; count-in bars are 0, -1, ...
    int beat = 1;        // 1-based
    double beatFraction = 0.0;
    int num = 4, den = 4;
    double bpm = 120.0;
};

class TempoMap
{
public:
    void set (std::vector<TempoSegment> segments);
    const std::vector<TempoSegment>& getSegments() const { return input; }

    double secondsForBar (double bar) const;   // bar 1.0 == 0 seconds; < 1 is count-in
    BarBeat barBeatAt (double seconds) const;
    double bpmAt (double seconds) const { return barBeatAt (seconds).bpm; }

    // Calls fn (sample, isDownbeat) for every click whose sample position is in [s0, s1).
    // Integer sample maths so consecutive blocks never double up or drop a click.
    void forEachClick (juce::int64 s0, juce::int64 s1, double sampleRate,
                       const std::function<void (juce::int64, bool)>& fn) const;

private:
    struct Seg
    {
        int bar; double bpm; int num, den;
        double startSec, beatSec, barSec;
    };
    const Seg& segAt (double seconds) const;

    std::vector<TempoSegment> input;
    std::vector<Seg> segs;
};

//==============================================================================
enum class EndMode { Stop, Segue, Gap, Vamp };
juce::String endModeToString (EndMode);
EndMode endModeFromString (const juce::String&, EndMode fallback = EndMode::Stop);

// Output channels are stored 0-based in memory and written 1-based in JSON.
using Outs = std::vector<int>;
juce::String outsToString (const Outs&);              // "3-4", "17"
Outs outsFromString (const juce::String&);            // "3-4", "3,4", "17"

struct StemDef
{
    juce::String name;
    juce::String file;      // relative to the song folder
    Outs outs;              // mono stem: 1 out (2 = duplicate), stereo: 2 outs (1 = that + next)
    float gainDb = 0.0f;
    bool mute = false;
};

struct MarkerDef
{
    double bar = 1.0;
    juce::String name;
    bool vamp = false;      // this section (to the next marker) loops until Continue
    juce::String cueFile;   // optional audio cue, starts cueLeadBars before the marker
};

struct ClickDef
{
    enum class Mode { Generate, File, Off };
    Mode mode = Mode::Generate;
    juce::String file;      // when mode == File
    Outs outs;
    float gainDb = -6.0f;
};

struct SongDef
{
    juce::File folder;      // where song.json lives
    juce::String name;
    std::vector<TempoSegment> tempo { TempoSegment {} };
    int countInBars = 1;
    std::vector<MarkerDef> markers;
    std::vector<StemDef> stems;
    ClickDef click;
    Outs cueOuts;           // empty = same as click
    float cueGainDb = 0.0f;
    double cueLeadBars = 1.0;
    juce::String midiFile;  // relative; events at time 0 fire when Play is hit (before the count-in)
    EndMode end = EndMode::Stop;
    double gapSeconds = 5.0;
    double lengthSeconds = 0.0; // 0 = longest stem

    static constexpr const char* fileName = "song.json";
    bool load (const juce::File& folderOrJson, juce::String& error);
    bool save (juce::String& error) const;
    juce::var toVar() const;

    // LP-16 style: build a song from a folder of WAVs. Files named "01_Drums.wav"
    // or "Drums_01.wav" go to that output, the rest fill in alphabetically.
    // channelCount tells it which files are stereo (needs an audio reader, so the caller provides it).
    static SongDef fromWavFolder (const juce::File& folder,
                                  const std::function<int (const juce::File&)>& channelCount);
};

//==============================================================================
struct SetItem
{
    enum class Type { Song, Interlude };
    Type type = Type::Song;
    juce::String path;          // song folder or interlude audio file, relative to the set file

    // song overrides
    bool overrideEnd = false;
    EndMode end = EndMode::Stop;
    double gapSeconds = -1.0;   // < 0 = song default

    // interlude
    Outs outs { 0, 1 };
    float gainDb = 0.0f;
    double fadeSeconds = 3.0;

    juce::String displayName;   // filled at load time
};

struct SetDef
{
    juce::File file;
    juce::String name;
    std::vector<SetItem> items;

    bool load (const juce::File& f, juce::String& error);
    bool save (juce::String& error) const;
    juce::File resolve (const SetItem&) const;
};

// Path to store in a set file: relative, always with forward slashes (portable Mac <-> Windows).
juce::String relativePathForSet (const juce::File& target, const juce::File& setFile);

} // namespace shedlive
