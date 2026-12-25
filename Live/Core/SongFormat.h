#pragma once
// Shed Live — song / set file format and tempo map.
// Only depends on juce_core so Shed (the DAW) can include it to export songs.
#include <juce_core/juce_core.h>
#include <vector>
#include <functional>
#include <array>

namespace shedlive
{

//==============================================================================
// Tempo map. "bpm" is counted in the segment's pulse, the way you'd count it:
// 6/8 felt in two = dotted-quarter pulse, so 6/8 @ 60 means two big beats a second-ish.
// Files from v0.1 have no pulse and are quarter-note BPM (Pulse::Quarter).
enum class Pulse { Quarter, Eighth, DottedQuarter, Half };
double pulseQuarters (Pulse);                       // 1, 0.5, 1.5, 2
juce::String pulseToString (Pulse);
Pulse pulseFromString (const juce::String&, Pulse fallback = Pulse::Quarter);
Pulse defaultPulseFor (int num, int den);           // 6/8, 9/8, 12/8 -> dotted quarter; x/8 -> eighth; x/2 -> half

struct TempoSegment
{
    int bar = 1;        // 1-based bar this segment starts on
    double bpm = 120.0; // in pulses per minute
    int num = 4, den = 4;
    Pulse pulse = Pulse::Quarter;
};

// One click: sample position and level (0 = bar downbeat, 1 = pulse, 2 = subdivision)
using ClickFn = std::function<void (juce::int64, int)>;

struct BarBeat
{
    int bar = 1;         // 1-based; count-in bars are 0, -1, ...
    int beat = 1;        // 1-based, in pulses
    double beatFraction = 0.0;
    int num = 4, den = 4;
    double bpm = 120.0;  // as written (pulses per minute)
    Pulse pulse = Pulse::Quarter;
};

class TempoMap
{
public:
    void set (std::vector<TempoSegment> segments);
    const std::vector<TempoSegment>& getSegments() const { return input; }

    double secondsForBar (double bar) const;   // bar 1.0 == 0 seconds; < 1 is count-in
    BarBeat barBeatAt (double seconds) const;
    double bpmAt (double seconds) const { return barBeatAt (seconds).bpm; }

    // Calls fn for every MIDI clock tick (24 per quarter note) in [s0, s1).
    void forEachClockTick (juce::int64 s0, juce::int64 s1, double sampleRate, const std::function<void (juce::int64)>& fn) const;
    double quarterBpmAt (double seconds) const;

    // Calls fn for every click whose sample position is in [s0, s1). subdiv = clicks per
    // pulse (0 = auto: one per denominator note). Integer sample maths, so consecutive
    // blocks never double up or drop a click. Each bar restarts the pattern (odd meters work).
    void forEachClick (juce::int64 s0, juce::int64 s1, double sampleRate, int subdiv, const ClickFn& fn) const;

private:
    struct Seg
    {
        int bar; double bpm; int num, den; Pulse pulse;
        double startSec, pulseSec, barSec, denSec;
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
    bool pad = false;       // -12 dB, like a console pad
    static constexpr float padDb = -12.0f;
    float totalGainDb() const { return gainDb + (pad ? padDb : 0.0f); }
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
    Outs outs;              // empty = the default click output from Settings
    float gainDb = -6.0f;
    int subdiv = 0;         // clicks per pulse, 0 = auto (one per denominator note)
    bool accentOne = true;  // different sound on beat 1
    bool accentPulse = true;// subdivisions quieter than the pulse
    float accentHz = 1600.0f, beatHz = 1100.0f;

    // Secondary click: a second generated click on its own output / level / subdivision / pitch
    // (e.g. eighth-note ticks to a different in-ear mix, or a quiet click for the drummer).
    bool secondary = false;
    Outs outs2;                 // empty = same as the main click
    float gainDb2 = -12.0f;
    int subdiv2 = 2;            // clicks per pulse
    float hz2 = 800.0f;
};

struct SongDef
{
    juce::File folder;      // the song's folder
    juce::File jsonFile;    // <Name>.json in that folder (v0.1 used song.json)
    juce::String name;
    std::vector<TempoSegment> tempo { TempoSegment {} };
    int countInBars = -1;   // -1 = the default from Settings
    bool midiClockOff = false;  // no MIDI clock during this song (free-running delays etc.)
    double warnSec = -1, alertSec = -1; // countdown ring colours, -1 = Settings default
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
    double startOffsetSec = 0.0; // where bar 1 is in the stems: > 0 skips a lead-in, < 0 delays the stems
    std::array<juce::String, 16> midiRoutes; // per MIDI channel: output device name, empty = Settings default

    static constexpr const char* legacyFileName = "song.json";
    static juce::File findSongFile (const juce::File& folder); // <folder name>.json, song.json, or any song json
    static bool isSongFolder (const juce::File& folder) { return findSongFile (folder) != juce::File(); }

    bool load (const juce::File& folderOrJson, juce::String& error);
    // Writes <folder>/<Name>.json (replacing an older song.json / old-name json in that folder).
    bool save (juce::String& error);
    // Import: makes <libraryDir>/<Name>/, copies the stems/MIDI/cues/click file in, and saves there.
    bool saveIntoLibrary (const juce::File& libraryDir, juce::String& error);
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
    int countInBars = -1;       // < 0 = song / Settings default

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
