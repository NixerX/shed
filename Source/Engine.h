#pragma once
#include <JuceHeader.h>
#include <bitset>
#include "SongMap.h"

//==============================================================================
// Data model
//==============================================================================
struct MidiNote
{
    int note = 60;
    int velocity = 100;
    double start = 0.0;   // beats, relative to clip start
    double length = 1.0;  // beats
    bool sel = false;     // piano-roll selection (editor state only; not saved, ignored by playback)
};

// exact equality, written so -Wfloat-equal stays quiet (undo compares snapshots bit-for-bit on purpose)
inline bool sameValue (double a, double b) { return ! (a < b) && ! (b < a); }

inline bool sameNote (const MidiNote& a, const MidiNote& b)
{
    return a.note == b.note && a.velocity == b.velocity && sameValue (a.start, b.start) && sameValue (a.length, b.length);
}

// Program change, controller, pitch bend or channel pressure event inside a MIDI clip
// (sent on the track's channel).
struct MidiCtl
{
    enum Type { CC = 0, ProgramChange = 1, PitchBend = 2, ChannelPressure = 3 };
    int type = CC;
    int number = 0;       // CC number (unused for the other types)
    int value = 0;        // CC value / program number / channel pressure 0-127; pitch bend 0-16383 (8192 = centre)
    double start = 0.0;   // beats, relative to clip start

    static int maxValue (int type) { return type == PitchBend ? 16383 : 127; }

    juce::MidiMessage toMessage (int channel) const
    {
        switch (type)
        {
            case ProgramChange:   return juce::MidiMessage::programChange (channel, juce::jlimit (0, 127, value));
            case PitchBend:       return juce::MidiMessage::pitchWheel (channel, juce::jlimit (0, 16383, value));
            case ChannelPressure: return juce::MidiMessage::channelPressureChange (channel, juce::jlimit (0, 127, value));
            default:              return juce::MidiMessage::controllerEvent (channel, number, juce::jlimit (0, 127, value));
        }
    }

    // Builds a MidiCtl from an incoming message; returns false for messages that aren't one of these types.
    static bool fromMessage (const juce::MidiMessage& m, MidiCtl& out)
    {
        if (m.isController())          out = { CC, m.getControllerNumber(), m.getControllerValue(), 0.0 };
        else if (m.isProgramChange())  out = { ProgramChange, 0, m.getProgramChangeNumber(), 0.0 };
        else if (m.isPitchWheel())     out = { PitchBend, 0, m.getPitchWheelValue(), 0.0 };
        else if (m.isChannelPressure()) out = { ChannelPressure, 0, m.getChannelPressureValue(), 0.0 };
        else return false;
        return true;
    }
};

inline bool sameCtl (const MidiCtl& a, const MidiCtl& b)
{
    return a.type == b.type && a.number == b.number && a.value == b.value && sameValue (a.start, b.start);
}

struct MidiClip
{
    juce::String name { "MIDI" };
    double start = 0.0;   // beats on timeline
    double length = 16.0; // beats
    std::vector<MidiNote> notes;
    std::vector<MidiCtl> ctls;   // sorted by start
};

struct AudioClip
{
    juce::File file;
    double start = 0.0;        // seconds on timeline
    double offset = 0.0;       // seconds into the source
    double length = 0.0;       // seconds of source played
    double sourceLength = 0.0; // seconds
    std::shared_ptr<juce::AudioBuffer<float>> data; // resampled to engine rate
    std::vector<float> peaks;                       // abs peak per peakBlock samples
    static constexpr int peakBlock = 256;
};

enum class TrackType { Audio, Midi };

struct PluginSlot
{
    std::unique_ptr<juce::AudioPluginInstance> instance;
    bool bypassed = false;
    juce::PluginDescription desc; // as scanned (the instance's own description can point inside the bundle)
};

// A send from a track, sub-output to a bus
struct Send
{
    int bus = 0;            // index into Engine::getBuses()
    float levelDb = 0.0f;
    bool pre = false;       // pre-fader (taken before the channel's volume/pan)
};

// One extra output of a multi-out instrument (Superior Drummer, Kontakt...), shown in the mixer under its track
struct SubOut
{
    juce::String name;
    int firstChannel = 2;   // first channel of this output in the instrument's process buffer
    int numChannels = 2;    // 1 = mono, 2 = stereo
    float volumeDb = 0.0f, pan = 0.0f;
    bool mute = false, solo = false;
    int output = -1;        // -1 = master, otherwise a bus index
    std::vector<Send> sends;
    std::vector<PluginSlot> fx;

    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
    juce::AudioBuffer<float> buf;
};

// A mix bus: tracks / sub-outputs feed it through their output or sends; it plays into the master
struct Bus
{
    juce::String name;
    float volumeDb = 0.0f, pan = 0.0f;
    bool mute = false;
    std::vector<PluginSlot> fx;

    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
    juce::AudioBuffer<float> buf;
};

struct RecordedMidiEvent
{
    juce::int64 pos;
    juce::uint8 b0, b1, b2;
};

struct Track
{
    juce::String name;
    TrackType type = TrackType::Audio;
    juce::Colour colour;
    float volumeDb = 0.0f;
    float pan = 0.0f;          // -1..1
    bool mute = false, solo = false, armed = false, monitor = false;
    int inputChannel = -1;     // -1 = stereo 1/2, otherwise mono channel index
    juce::String liveOut;      // Shed Live output for this track's stem, e.g. "1-2" or "17" (empty = automatic)
    int midiChannel = 1;       // channel used when this MIDI track is exported to Shed Live
    juce::String liveMidiDevice; // Shed Live MIDI output for that channel (empty = Shed Live's default)

    juce::OwnedArray<AudioClip> audioClips;
    juce::OwnedArray<MidiClip> midiClips;
    std::vector<PluginSlot> plugins;

    // mixer routing
    int output = -1;               // -1 = master, otherwise a bus index
    std::vector<Send> sends;
    juce::OwnedArray<SubOut> subOuts;   // extra outputs of the instrument (plugins[0]), if multi-out is on
    bool subOutsOpen = true;            // folder open in the mixer

    // --- runtime (engine-owned) ---
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
    std::atomic<bool> needNotesOff { false };
    std::bitset<128> activeNotes;
    juce::AudioBuffer<float> scratch;
    juce::AudioBuffer<float> fxScratch;   // for FX after a multi-out instrument (keeps the extra outputs intact)
    juce::MidiBuffer midi;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> recWriter;
    juce::File recFile;
    std::vector<RecordedMidiEvent> recEvents;
};

//==============================================================================
class Engine : public juce::AudioIODeviceCallback,
               public juce::AudioPlayHead,
               public juce::ChangeBroadcaster
{
public:
    Engine();
    ~Engine() override;

    void initialise (juce::PropertiesFile* props);
    void shutdown();

    juce::AudioDeviceManager& getDeviceManager() { return deviceManager; }
    juce::AudioPluginFormatManager& getFormatManager() { return formatManager; }
    juce::KnownPluginList& getKnownPlugins() { return knownPlugins; }
    juce::AudioFormatManager& getAudioFormats() { return audioFormats; }
    juce::CriticalSection& getLock() { return lock; }

    // ---- regions (one per song, for Shed Live) ----
    std::vector<Region>& getRegions() { return regions; }

    // ---- tracks ----
    juce::OwnedArray<Track>& getTracks() { return tracks; }
    Track* addTrack (TrackType type, const juce::String& name = {});
    void removeTrack (int index);
    void clearProject();
    int indexOf (const Track* t) const;
    Track* findTrackForMidiClip (const MidiClip* c, int* indexOut = nullptr) const;

    // ---- clips ----
    AudioClip* addAudioClip (Track& t, const juce::File& file, double startSeconds, juce::String& error);
    MidiClip* addMidiClip (Track& t, double startBeat, double lengthBeats);
    void deleteAudioClip (Track& t, AudioClip* c);
    void deleteMidiClip (Track& t, MidiClip* c);
    void splitClipsAt (Track& t, double seconds);

    // ---- undo / redo (clip and note edits) ----
    // Wrap any edit to clips or notes in beginEdit()/endEdit() (or a ScopedEdit). The clips of every track are
    // snapshotted at the outermost beginEdit(); endEdit() stores the tracks that changed as one undo step.
    void beginEdit();
    void endEdit (const juce::String& name);
    struct ScopedEdit
    {
        ScopedEdit (Engine& e, juce::String n) : engine (e), name (std::move (n)) { engine.beginEdit(); }
        ~ScopedEdit() { engine.endEdit (name); }
        Engine& engine;
        juce::String name;
        JUCE_DECLARE_NON_COPYABLE (ScopedEdit)
    };
    bool undo();
    bool redo();
    bool canUndo() const { return undoManager.canUndo(); }
    bool canRedo() const { return undoManager.canRedo(); }
    juce::String getUndoName() const { return undoManager.getUndoDescription(); }
    juce::String getRedoName() const { return undoManager.getRedoDescription(); }
    void clearUndoHistory();
    int getEditGeneration() const { return editGeneration.load(); }   // bumps on undo/redo so editors refresh

    // MIDI recording: true = takes recorded over an existing clip are merged into it; false = always a new clip
    std::atomic<bool> midiOverdub { true };

    // ---- plugins ----
    juce::AudioPluginInstance* addPlugin (Track& t, const juce::PluginDescription& desc, juce::String& error);
    std::unique_ptr<juce::AudioPluginInstance> takePlugin (Track& t, int slot); // caller destroys (after closing UI)

    // FX chains on sub-outputs, buses and the master (chain = SubOut::fx, Bus::fx or getMasterFx())
    juce::AudioPluginInstance* addChainPlugin (std::vector<PluginSlot>& chain, juce::AudioBuffer<float>& buf,
                                               const juce::PluginDescription& desc, juce::String& error);
    std::unique_ptr<juce::AudioPluginInstance> takeChainPlugin (std::vector<PluginSlot>& chain, int slot);
    std::vector<PluginSlot>& getMasterFx() { return masterFx; }
    juce::AudioBuffer<float>& getMasterBuffer() { return master; }

    // ---- multi-out instruments ----
    // Turns on every output of the track's instrument (plugins[0]) and makes a SubOut for each extra one.
    bool enableMultiOut (Track& t, juce::String& error);
    void disableMultiOut (Track& t);   // caller closes plugin windows of the sub-outs' FX first

    // ---- buses ----
    juce::OwnedArray<Bus>& getBuses() { return buses; }
    Bus* addBus (const juce::String& name = {});
    void removeBus (int index);   // re-points outputs / drops sends that used it; caller closes its FX windows first
    juce::String outputName (int output) const;   // "Master" or the bus name

    // ---- transport ----
    void play();
    void stop();
    void toggleRecord();
    bool isPlaying() const { return playing.load(); }
    bool isRecording() const { return recording.load(); }
    juce::int64 getPlayPosition() const { return position.load(); }
    void setPosition (juce::int64 samples);
    juce::int64 getRecordStart() const { return recordStart; }

    double getSampleRate() const { return sampleRate; }
    double getBpm() const { return bpm.load(); }
    void setBpm (double b) { bpm = juce::jlimit (20.0, 400.0, b); }
    double samplesPerBeat() const { return sampleRate * 60.0 / bpm.load(); }
    double secondsToBeats (double s) const { return s * bpm.load() / 60.0; }
    double beatsToSeconds (double b) const { return b * 60.0 / bpm.load(); }

    std::atomic<bool> metronomeOn { false };
    std::atomic<float> masterGainDb { 0.0f };
    std::atomic<float> masterPeakL { 0.0f }, masterPeakR { 0.0f };

    double getProjectEndSeconds() const;
    juce::File getRecordingsFolder() const;

    // Live note preview from the piano roll
    void previewNote (int trackIndex, int note, int velocity, bool on);

    // ---- offline render ----
    struct RenderTarget
    {
        juce::File file;
        bool mp3 = false;
        bool mono = false;   // write one channel: (L + R) / 2
    };
    // What a render produces: the full mix, or one channel as a stem (its own output after its FX, fader and pan;
    // no master FX; a bus stem is everything that reaches that bus, through the bus).
    struct StemSource
    {
        enum Kind { Mix, Track, SubOut, Bus } kind = Mix;
        int track = -1, sub = -1, bus = -1;
    };
    bool render (const std::vector<RenderTarget>& targets, const StemSource& what, int mp3QualityIndex,
                 const juce::File& lameExe, std::function<bool (double)> progress, juce::String& error,
                 double startSeconds = 0.0, double endSeconds = -1.0); // range: used by Export Song
    // older form: onlyTrack = -1 for the full mix, otherwise that track as a stem
    bool render (const std::vector<RenderTarget>& targets, int onlyTrack, int mp3QualityIndex,
                 const juce::File& lameExe, std::function<bool (double)> progress, juce::String& error,
                 double startSeconds = 0.0, double endSeconds = -1.0);

    // ---- persistence ----
    std::unique_ptr<juce::XmlElement> saveProject() const;
    bool loadProject (const juce::XmlElement& xml, juce::StringArray& problems);

    // AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numIn,
                                           float* const* outputs, int numOut, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;

    // AudioPlayHead
    juce::Optional<PositionInfo> getPosition() const override;

private:
    void renderTracks (int numSamples, juce::int64 pos, bool play,
                       const float* const* inputs, int numIn,
                       const juce::MidiBuffer* live, const juce::MidiBuffer* preview,
                       const StemSource& stem, bool realtime);
    void processChain (std::vector<PluginSlot>& chain, juce::AudioBuffer<float>& buf, int n);
    void prepareChain (std::vector<PluginSlot>& chain, juce::AudioBuffer<float>& buf);
    void forEachPlugin (const std::function<void (juce::AudioPluginInstance&)>& fn);
    std::unique_ptr<juce::AudioPluginInstance> createPlugin (const juce::PluginDescription& desc, juce::String& error);
    void prepareTrack (Track& t);
    void prepareAll();
    void loadClipData (AudioClip& c, juce::String& error);
    void finishRecording();
    void flagAllNotesOff();
    void chaseMidi (Track&, juce::int64 pos, double spb);

    struct TrackClips
    {
        Track* track = nullptr;
        std::vector<AudioClip> audio;
        std::vector<MidiClip> midi;
    };
    static TrackClips captureClips (Track&);
    static bool sameClips (const TrackClips&, const TrackClips&);
    void restoreClips (const TrackClips&);
    friend struct ClipsAction;

    juce::UndoManager undoManager { 0, 200 };
    int editDepth = 0;
    std::vector<TrackClips> editBefore;
    std::atomic<int> editGeneration { 0 };
    std::atomic<bool> chasePending { false };

    juce::AudioDeviceManager deviceManager;
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;
    juce::AudioFormatManager audioFormats;
    juce::TimeSliceThread writerThread { "Shed recorder" };

    juce::CriticalSection lock;
    juce::OwnedArray<Track> tracks;
    juce::OwnedArray<Bus> buses;
    std::vector<PluginSlot> masterFx;
    juce::MidiBuffer emptyMidi;
    std::vector<Region> regions;

    double sampleRate = 44100.0;
    int blockSize = 512;
    std::atomic<double> bpm { 120.0 };
    std::atomic<bool> playing { false }, recording { false }, offline { false };
    std::atomic<juce::int64> position { 0 };
    juce::int64 recordStart = 0;
    int recordLatency = 0;

    // playhead info for plugins during a render pass
    juce::int64 renderPos = 0;
    bool renderPlaying = false;

    juce::MidiMessageCollector midiInput, previewInput;
    std::atomic<int> previewTrack { -1 };
    juce::MidiBuffer liveMidi, previewMidi;

    juce::AudioBuffer<float> master;
    std::vector<float> zeros;
    double clickPhase = 0.0;
    int clickRemaining = 0;
    float clickFreq = 1000.0f;

    int colourIndex = 0;
    bool isShutdown = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Engine)
};
