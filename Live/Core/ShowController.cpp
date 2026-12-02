#include "ShowController.h"

namespace shedlive
{

ShowController::ShowController (LiveEngine& e, juce::AudioFormatManager& f) : engine (e), formats (f)
{
    seenEnded = engine.endedCount;
    seenSegued = engine.seguedCount;
    seenStopped = engine.stoppedCount;
    seenBedDone = engine.bedDoneCount;
}

ShowController::~ShowController()
{
    engine.reset();
}

//==============================================================================
bool ShowController::loadSet (const juce::File& f, juce::String& error)
{
    SetDef s;
    if (! s.load (f, error))
        return false;

    engine.reset();
    set = s;
    cursor = 0;
    bed.reset();
    nextSong.reset();
    nextIndex = -1;
    gapEndsAt = -1;
    cue (0);
    changed();
    return true;
}

void ShowController::loadSongsAsSet (const juce::Array<juce::File>& folders, const juce::File& setFile)
{
    SetDef s;
    s.file = setFile;
    s.name = setFile.getFileNameWithoutExtension();
    for (auto& f : folders)
    {
        SetItem it;
        it.path = relativePathForSet (f, setFile);
        SongDef d; juce::String err;
        it.displayName = d.load (f, err) ? d.name : f.getFileName();
        s.items.push_back (it);
    }

    engine.reset();
    set = s;
    cursor = 0;
    bed.reset();
    nextSong.reset();
    gapEndsAt = -1;
    cue (0);
    changed();
}

void ShowController::setEdited()
{
    if (! engine.isPlaying())
        cue (juce::jlimit (0, (int) set.items.size(), cursor));
    else
    {
        engine.setNext (nullptr, false);
        retire (nextSong);
        nextSong.reset();
        armNext();
    }
    changed();
}

void ShowController::reloadAll()
{
    engine.reset();
    bed.reset();
    retire (nextSong);
    nextSong.reset();
    gapEndsAt = -1;
    cue (cursor);
    changed();
}

//==============================================================================
bool ShowController::isSong (int i) const
{
    return i >= 0 && i < (int) set.items.size() && set.items[(size_t) i].type == SetItem::Type::Song;
}

EndMode ShowController::effectiveEnd (int i) const
{
    if (! isSong (i)) return EndMode::Stop;
    auto& it = set.items[(size_t) i];
    if (it.overrideEnd) return it.end;
    if (current != nullptr && i == cursor) return current->def.end;
    SongDef d; juce::String err;
    return d.load (set.resolve (it), err) ? d.end : EndMode::Stop;
}

double ShowController::effectiveGap (int i) const
{
    if (! isSong (i)) return 0.0;
    auto& it = set.items[(size_t) i];
    if (it.gapSeconds >= 0) return it.gapSeconds;
    if (current != nullptr && i == cursor) return current->def.gapSeconds;
    SongDef d; juce::String err;
    return d.load (set.resolve (it), err) ? d.gapSeconds : 5.0;
}

std::shared_ptr<SongInstance> ShowController::loadSong (int i)
{
    if (! isSong (i)) return {};
    SongDef d;
    juce::String err;
    if (! d.load (set.resolve (set.items[(size_t) i]), err))
    {
        problems.add (err);
        return {};
    }
    return SongInstance::load (d, formats, engine.getReaderThread(), engine.getSampleRate(),
                               engine.getBlockSize(), problems, defaults);
}

void ShowController::retire (std::shared_ptr<SongInstance> s)
{
    if (s != nullptr)
        graveyard.push_back (std::move (s));
}

void ShowController::cue (int i)
{
    if (engine.isPlaying())
        return;

    engine.setNext (nullptr, false);
    retire (nextSong);
    nextSong.reset();
    nextIndex = -1;
    gapEndsAt = -1;

    auto fresh = loadSong (i);
    engine.setCurrent (fresh.get());
    retire (current);
    current = fresh;
}

void ShowController::armNext()
{
    if (current == nullptr || nextSong != nullptr)
        return;
    if (effectiveEnd (cursor) == EndMode::Segue && isSong (cursor + 1))
    {
        nextSong = loadSong (cursor + 1);
        nextIndex = cursor + 1;
        engine.setNext (nextSong.get(), true);
    }
}

void ShowController::startBed (int i)
{
    auto& it = set.items[(size_t) i];
    auto b = std::make_shared<Bed>();
    b->name = it.displayName;
    b->outs = it.outs;
    b->gain = juce::Decibels::decibelsToGain (it.gainDb);
    b->fadeSeconds = it.fadeSeconds;

    juce::String err;
    if (! readFileRegion (formats, set.resolve (it), 0, -1, engine.getSampleRate(), b->data, err))
    {
        problems.add (err);
        return;
    }
    engine.setBed (b.get());
    bed = b; // old one is no longer referenced by the engine
}

//==============================================================================
void ShowController::play()
{
    if (engine.isPlaying())
        return;

    gapEndsAt = -1;

    if (cursor < (int) set.items.size() && ! isSong (cursor))
    {
        // standing on an interlude: start the bed and cue the song after it
        startBed (cursor);
        cursor = juce::jmin (cursor + 1, (int) set.items.size());
        cue (cursor);
        changed();
        return;
    }

    if (current == nullptr)
        return;

    if (bed != nullptr)
        engine.fadeOutBed (bed->fadeSeconds);

    engine.requestPlay();
    armNext();
    changed();
}

void ShowController::stop()
{
    gapEndsAt = -1;
    if (engine.isPlaying())
        engine.requestStop();
    else if (bed != nullptr)
        engine.fadeOutBed (0.5);
    changed();
}

void ShowController::playStop()
{
    if (engine.isPlaying()) stop();
    else play();
}

void ShowController::next()     { select (cursor + 1); }
void ShowController::previous() { select (cursor - 1); }

void ShowController::select (int i)
{
    if (engine.isPlaying() || set.items.empty())
        return;
    cursor = juce::jlimit (0, (int) set.items.size() - 1, i);
    cue (cursor);
    changed();
}

void ShowController::continueVamp()
{
    if (engine.isPlaying())
        engine.requestContinue();
}

//==============================================================================
void ShowController::advanceAfterEnd (double gapSeconds)
{
    int idx = cursor + 1;
    while (idx < (int) set.items.size() && ! isSong (idx))
        startBed (idx++);

    cursor = juce::jmin (idx, (int) set.items.size());
    cue (cursor);

    if (gapSeconds >= 0 && current != nullptr)
        gapEndsAt = engine.getSamplesProcessed() + (juce::int64) (gapSeconds * engine.getSampleRate());
    changed();
}

void ShowController::poll()
{
    if (engine.bedDoneCount != seenBedDone)
    {
        seenBedDone = engine.bedDoneCount;
        engine.setBed (nullptr);
        bed.reset();
        changed();
    }

    while (seenSegued != engine.seguedCount.load())
    {
        ++seenSegued;
        retire (current);
        current = nextSong;
        nextSong.reset();
        cursor = nextIndex;
        nextIndex = -1;
        armNext();
        changed();
    }

    if (engine.endedCount != seenEnded)
    {
        seenEnded = engine.endedCount;
        const double gap = effectiveEnd (cursor) == EndMode::Gap ? effectiveGap (cursor) : -1.0;
        advanceAfterEnd (gap);
    }

    if (engine.stoppedCount != seenStopped)
    {
        seenStopped = engine.stoppedCount;
        cue (cursor); // fresh copy from the top
        changed();
    }

    if (gapEndsAt >= 0 && engine.getSamplesProcessed() >= gapEndsAt)
    {
        gapEndsAt = -1;
        play();
    }

    graveyard.clear(); // the engine has let go of all of these by now
}

//==============================================================================
juce::String ShowController::phaseName (Phase p)
{
    switch (p)
    {
        case Phase::Empty:    return "NO SET";
        case Phase::Cued:     return "READY";
        case Phase::CountIn:  return "COUNT-IN";
        case Phase::Playing:  return "PLAYING";
        case Phase::Vamping:  return "VAMP";
        case Phase::Gap:      return "NEXT IN";
        case Phase::EndOfSet: return "END OF SET";
    }
    return {};
}

ShowController::Status ShowController::getStatus() const
{
    Status s;
    s.cursor = cursor;
    s.hasSet = set.file != juce::File();
    const int n = (int) set.items.size();
    if (bed != nullptr && engine.isBedPlaying())
        s.bedName = bed->name;

    if (n == 0) { s.phase = Phase::Empty; return s; }
    if (cursor >= n) { s.phase = Phase::EndOfSet; return s; }

    auto& it = set.items[(size_t) cursor];
    s.songName = (current != nullptr && isSong (cursor)) ? current->def.name : it.displayName;
    if (cursor + 1 < n)
    {
        auto& nx = set.items[(size_t) cursor + 1];
        s.nextName = (nx.type == SetItem::Type::Interlude ? "~ " : "") + nx.displayName;
    }
    s.endMode = effectiveEnd (cursor);
    s.continuePending = engine.isContinuePending();

    if (current != nullptr)
    {
        const auto sr = current->sampleRate;
        const auto pos = engine.getPosition();
        s.positionSec = (double) pos / sr;
        s.lengthSec = (double) current->length / sr;
        s.barBeat = current->tempo.barBeatAt (s.positionSec);
        s.section = current->sectionAt (pos);
    }

    if (engine.isPlaying())
        s.phase = engine.getPosition() < 0 ? Phase::CountIn : engine.isLooping() ? Phase::Vamping : Phase::Playing;
    else if (gapEndsAt >= 0)
    {
        s.phase = Phase::Gap;
        s.gapRemainingSec = (double) (gapEndsAt - engine.getSamplesProcessed()) / engine.getSampleRate();
    }
    else
        s.phase = Phase::Cued;
    return s;
}

} // namespace shedlive
