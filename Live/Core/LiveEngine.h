#pragma once
// Shed Live playback engine. Device-agnostic: the app feeds it from an
// AudioIODeviceCallback, the test tool calls process() offline.
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "SongFormat.h"
#include <memory>
#include <atomic>

namespace shedlive
{

struct MidiSink
{
    virtual ~MidiSink() = default;
    // Called on the audio thread. Event sample positions are offsets into this block.
    // routes: the playing song's per-channel output overrides (device names, empty = default), may be null.
    virtual void sendBlock (const juce::MidiBuffer& events, int numSamples, double sampleRate,
                            const std::array<juce::String, 16>* routes) = 0;
};

// Show-wide defaults a song falls back on when it doesn't set its own.
struct LoadDefaults
{
    Outs clickOuts;   // where the click goes if the song doesn't say
    Outs cueOuts;     // where cues go if the song doesn't say (empty = with the click)
    int countInBars = 1;
    bool ramPreload = true;  // load whole stems into memory: instant starts, gapless jumps, no disk hiccups
    double warnSec = 30.0, alertSec = 10.0;
    float clickTrimDb = 0.0f;  // added to every song's click level (Settings > Defaults)
    // secondary click for songs that don't set their own
    bool secondary = false;
    Outs outs2;
    float gainDb2 = -12.0f;
    int subdiv2 = 2;
    float hz2 = 800.0f;
    int numOutputs = 0;        // outputs on the current interface (0 = unknown): used to warn about missing ones
};

// Reads [start, start+length) device-rate samples of a file into RAM, resampled to deviceRate.
// length < 0 reads the whole file.
bool readFileRegion (juce::AudioFormatManager&, const juce::File&, juce::int64 start, juce::int64 length,
                     double deviceRate, juce::AudioBuffer<float>& out, juce::String& error);

//==============================================================================
// A loaded, ready-to-play song. One instance plays once (its disk streams advance);
// the controller loads a fresh one to replay.
class SongInstance
{
public:
    static std::shared_ptr<SongInstance> load (const SongDef&, juce::AudioFormatManager&, juce::TimeSliceThread&,
                                               double sampleRate, int blockSize, juce::StringArray& problems,
                                               const LoadDefaults& defaults = {});
    ~SongInstance();

    SongDef def;
    TempoMap tempo;
    double sampleRate = 48000.0;
    juce::int64 length = 0;          // samples, bar 1 = sample 0
    juce::int64 countInSamples = 0;
    juce::int64 startOffset = 0;     // samples: where bar 1 sits inside the stem files

    struct Stem
    {
        juce::String name;
        juce::File file;
        std::unique_ptr<juce::AudioSource> top;   // owns the whole chain (streaming mode)
        juce::AudioBuffer<float> ram;             // whole stem at device rate (RAM mode)
        juce::BufferingAudioSource* buffering = nullptr;
        double ratio = 1.0;                       // file rate / device rate
        int numChannels = 1;
        Outs outs;
        float gain = 1.0f;
        std::atomic<bool> mute { false };
    };
    std::vector<std::unique_ptr<Stem>> stems;

    struct Region
    {
        juce::int64 start = 0, end = 0;
        juce::String name;
        std::vector<juce::AudioBuffer<float>> ram; // one per stem, in RAM for gapless looping
    };
    std::vector<Region> vamps;

    struct Cue { juce::int64 start = 0; juce::AudioBuffer<float> data; };
    std::vector<Cue> cues;
    Outs cueOuts;
    float cueGain = 1.0f;

    struct MidiEvent { juce::int64 pos; juce::MidiMessage msg; };
    std::vector<MidiEvent> midi;
    juce::uint16 midiChannels = 0; // bit per channel used, for all-notes-off

    bool generateClick = true;
    Outs clickOuts;
    float clickGain = 0.5f;
    Outs clickOuts2;
    float clickGain2 = 0.25f;
    ClickDef click;

    juce::String sectionAt (juce::int64 pos) const;
    int regionIndexAt (juce::int64 pos) const;

private:
    SongInstance() = default;
};

//==============================================================================
struct Bed
{
    juce::String name;
    juce::AudioBuffer<float> data;
    Outs outs;
    float gain = 1.0f;
    double fadeSeconds = 3.0;
};

//==============================================================================
class LiveEngine
{
public:
    LiveEngine();
    ~LiveEngine();

    void prepare (double sampleRate, int maxBlockSize);
    void process (float* const* outputs, int numOutputs, int numSamples);

    double getSampleRate() const { return sampleRate; }
    int getBlockSize() const { return blockSize; }
    juce::TimeSliceThread& getReaderThread() { return readerThread; }

    void setMidiSink (MidiSink* s);
    void setOffline (bool o) { offline = o; }   // wait for disk instead of dropping out (tests / bouncing)

    // ---- slots: message thread. The caller keeps the objects alive while they're set. ----
    void setCurrent (SongInstance*);
    void setNext (SongInstance*, bool segue);
    void setBed (Bed*);
    void reset();   // stop dead and drop every slot (shutdown / device change)

    // ---- transport: any thread ----
    void requestPlay()            { playRequest = true; }
    void requestStop()            { stopRequest = true; }
    void requestContinue()        { continueRequest = true; }
    void requestJump (juce::int64 targetSample) { jumpRequest = targetSample; } // happens on the next bar line
    juce::int64 getPendingJump() const { return pendingJumpAtomic.load(); }
    void setMidiClockMode (int m) { clockMode = m; }   // 0 off, 1 while playing, 2 always
    void cancelContinue()         { continueRequest = false; }
    void fadeOutBed (double secs) { bedFadeRequest = secs; }

    // ---- status ----
    bool isPlaying() const                 { return playingFlag.load(); }
    juce::int64 getPosition() const        { return positionAtomic.load(); }
    bool isLooping() const                 { return loopingAtomic.load(); }
    bool isContinuePending() const         { return continueRequest.load(); }
    bool isBedPlaying() const              { return bedPlayingAtomic.load(); }
    juce::int64 getSamplesProcessed() const { return samplesProcessed.load(); }

    // counters the controller polls
    std::atomic<int> endedCount { 0 }, seguedCount { 0 }, stoppedCount { 0 }, bedDoneCount { 0 };

private:
    void start (SongInstance&, bool countIn, int offset);
    void renderSong (float* const* outs, int numOuts, int numSamples);
    void renderSpan (SongInstance&, float* const* outs, int numOuts, int offset, int len,
                     juce::int64 pos, const SongInstance::Region* region);
    void renderBed (float* const* outs, int numOuts, int numSamples);
    void addAllNotesOff (const SongInstance&, int offset);
    bool clockOn (const SongInstance& s) const { return clockMode.load() >= 1 && ! s.def.midiClockOff; }
    void doJump (SongInstance&, juce::int64 target);
    size_t midiIndexAt (const SongInstance&, juce::int64 pos) const;

    double sampleRate = 48000.0;
    int blockSize = 512;
    int scratchSize = 0;
    bool offline = false;

    juce::TimeSliceThread readerThread { "Shed Live disk" };
    juce::SpinLock slotLock;   // audio thread try-locks it for the whole block

    SongInstance* current = nullptr;
    SongInstance* next = nullptr;
    bool segueArmed = false;
    Bed* bed = nullptr;
    MidiSink* midiSink = nullptr;

    // audio-thread state
    enum class State { Idle, Playing };
    State state = State::Idle;
    juce::int64 pos = 0;
    bool looping = false;
    size_t midiCursor = 0;
    juce::AudioBuffer<float> scratch;
    juce::MidiBuffer midiOut;

    struct ClickVoice { double phase = 0, freq = 1000; int remaining = 0, total = 1; float amp = 0; };
    ClickVoice click, click2;

    juce::int64 bedPos = 0;
    juce::int64 bedFadeTotal = 0, bedFadeRemain = -1, bedFadeIn = 0;
    Bed* lastBed = nullptr;
    bool bedFinished = false;

    std::atomic<bool> playRequest { false }, stopRequest { false }, continueRequest { false };
    std::atomic<juce::int64> jumpRequest { -1 }, pendingJumpAtomic { -1 };
    juce::int64 jumpAt = -1, jumpTarget = -1;
    std::atomic<int> clockMode { 0 };
    double idleClockNext = 0.0;
    std::atomic<double> bedFadeRequest { -1.0 };
    std::atomic<bool> playingFlag { false }, loopingAtomic { false }, bedPlayingAtomic { false };
    std::atomic<juce::int64> positionAtomic { 0 }, samplesProcessed { 0 };

    JUCE_DECLARE_NON_COPYABLE (LiveEngine)
};

} // namespace shedlive
