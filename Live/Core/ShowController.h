#pragma once
// Show logic: setlist cursor, cueing, end-of-song behaviour, interludes.
// Message thread only. Call poll() regularly (the app does it from a 30 Hz timer).
#include "LiveEngine.h"

namespace shedlive
{

class ShowController
{
public:
    ShowController (LiveEngine&, juce::AudioFormatManager&);
    ~ShowController();

    bool loadSet (const juce::File&, juce::String& error);
    void loadSongsAsSet (const juce::Array<juce::File>& songFolders, const juce::File& setFileToCreate);
    SetDef& getSet() { return set; }
    void setEdited();                    // call after changing items (reorder, end overrides)
    void reloadAll();                    // after the audio device / sample rate changed
    void setDefaults (const LoadDefaults& d) { defaults = d; }   // call reloadAll() after
    const LoadDefaults& getDefaults() const { return defaults; }
    const SongDef* getCurrentSongDef() const { return current != nullptr ? &current->def : nullptr; }
    bool isPlaying() const { return engine.isPlaying(); }

    // ---- controls ----
    void play();
    void stop();
    void playStop();
    void next();
    void previous();
    void continueVamp();
    void jumpToSection (int markerIndex);   // quantized to the next bar line
    void nextSection();
    void previousSection();
    void select (int index);

    void poll();

    enum class Phase { Empty, Cued, CountIn, Playing, Vamping, Gap, EndOfSet };
    struct Status
    {
        Phase phase = Phase::Empty;
        int cursor = 0;
        juce::String songName, nextName, section, bedName;
        double positionSec = 0, lengthSec = 0, gapRemainingSec = 0;
        BarBeat barBeat;
        bool continuePending = false;
        bool hasSet = false;             // a set file is open (it may still be empty)
        juce::StringArray sections;      // marker names of the current song
        int sectionIndex = -1, pendingJumpIndex = -1;
        double ringRemainingSec = 0, ringTotalSec = 0;  // countdown: to the end, or to the vamp on a vamp ending
        double warnSec = 30, alertSec = 10;
        EndMode endMode = EndMode::Stop;
    };
    Status getStatus() const;
    static juce::String phaseName (Phase);

    EndMode effectiveEnd (int index) const;
    double effectiveGap (int index) const;

    juce::StringArray takeProblems() { auto p = problems; problems.clear(); return p; }
    std::function<void()> onChange; // cursor moved / set changed

private:
    bool isSong (int i) const;
    int currentSectionIndex() const;
    std::shared_ptr<SongInstance> loadSong (int index);
    void cue (int index);
    void armNext();
    void startBed (int index);
    void advanceAfterEnd (double gapSeconds); // < 0 = no auto-start
    void retire (std::shared_ptr<SongInstance>);
    void changed() { if (onChange) onChange(); }

    LiveEngine& engine;
    juce::AudioFormatManager& formats;
    SetDef set;
    int cursor = 0;

    std::shared_ptr<SongInstance> current, nextSong;
    int nextIndex = -1;
    std::shared_ptr<Bed> bed;
    std::vector<std::shared_ptr<SongInstance>> graveyard;

    int seenEnded = 0, seenSegued = 0, seenStopped = 0, seenBedDone = 0;
    juce::int64 gapEndsAt = -1;
    LoadDefaults defaults;
    juce::StringArray problems;
};

} // namespace shedlive
