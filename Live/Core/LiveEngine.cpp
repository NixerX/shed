#include "LiveEngine.h"
#include <cmath>

namespace shedlive
{

//==============================================================================
bool readFileRegion (juce::AudioFormatManager& fm, const juce::File& file, juce::int64 start, juce::int64 length,
                     double deviceRate, juce::AudioBuffer<float>& out, juce::String& error)
{
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (file));
    if (r == nullptr)
    {
        error = "Can't read " + file.getFileName();
        return false;
    }

    const double ratio = r->sampleRate / deviceRate;
    const int ch = juce::jlimit (1, 2, (int) r->numChannels);
    const juce::int64 devLen = length < 0 ? (juce::int64) std::floor ((double) r->lengthInSamples / ratio) : length;

    if (devLen > (juce::int64) (deviceRate * 60.0 * 15.0))
    {
        error = file.getFileName() + " is too long to hold in memory (15 min max)";
        return false;
    }

    out.setSize (ch, (int) juce::jmax ((juce::int64) 0, devLen));
    out.clear();
    if (devLen <= 0)
        return true;

    const auto srcStart = (juce::int64) std::llround ((double) start * ratio);
    const int srcLen = (int) std::ceil ((double) devLen * ratio) + 8;
    juce::AudioBuffer<float> src (ch, srcLen);
    src.clear();
    r->read (&src, 0, srcLen, srcStart, true, ch > 1);

    if (std::abs (ratio - 1.0) < 1e-9)
    {
        for (int c = 0; c < ch; ++c)
            out.copyFrom (c, 0, src, c, 0, (int) devLen);
    }
    else
    {
        for (int c = 0; c < ch; ++c)
        {
            juce::LagrangeInterpolator li;
            li.process (ratio, src.getReadPointer (c), out.getWritePointer (c), (int) devLen);
        }
    }
    return true;
}

//==============================================================================
// SongInstance
//==============================================================================
std::shared_ptr<SongInstance> SongInstance::load (const SongDef& def, juce::AudioFormatManager& fm,
                                                  juce::TimeSliceThread& thread, double sr, int blockSize,
                                                  juce::StringArray& problems, const LoadDefaults& defaults)
{
    std::shared_ptr<SongInstance> s (new SongInstance());
    s->def = def;
    s->sampleRate = sr;
    s->tempo.set (def.tempo);
    const int countIn = def.countInBars >= 0 ? def.countInBars : juce::jlimit (0, 8, defaults.countInBars);
    s->countInSamples = (juce::int64) std::llround (-s->tempo.secondsForBar (1.0 - countIn) * sr);

    const auto prefix = def.name + ": ";
    s->startOffset = (juce::int64) std::llround (def.startOffsetSec * sr);
    const Outs clickOuts = def.click.outs.empty() ? defaults.clickOuts : def.click.outs;

    auto stemDefs = def.stems;
    if (def.click.mode == ClickDef::Mode::File && def.click.file.isNotEmpty())
    {
        StemDef c;
        c.name = "Click";
        c.file = def.click.file;
        c.outs = clickOuts;
        c.gainDb = def.click.gainDb;
        stemDefs.push_back (c);
    }

    juce::int64 longest = 0;
    for (auto& d : stemDefs)
    {
        auto f = def.folder.getChildFile (d.file);
        if (! f.existsAsFile())
        {
            problems.add (prefix + "missing " + d.file);
            continue;
        }
        if (defaults.ramPreload)
        {
            auto st = std::make_unique<Stem>();
            st->name = d.name;
            st->file = f;
            juce::String err;
            if (! readFileRegion (fm, f, 0, -1, sr, st->ram, err))
            {
                problems.add (prefix + err);
                continue;
            }
            st->numChannels = juce::jlimit (1, 2, st->ram.getNumChannels());
            longest = juce::jmax (longest, (juce::int64) st->ram.getNumSamples() - s->startOffset);
            st->outs = d.outs;
            if (st->numChannels == 2 && st->outs.size() == 1)
                st->outs.push_back (st->outs[0] + 1);
            if (st->outs.empty())
                problems.add (prefix + d.name + " has no output, it won't be heard");
            st->gain = juce::Decibels::decibelsToGain (d.totalGainDb());
            st->mute = d.mute;
            s->stems.push_back (std::move (st));
            continue;
        }

        auto* reader = fm.createReaderFor (f);
        if (reader == nullptr)
        {
            problems.add (prefix + "can't read " + d.file);
            continue;
        }

        auto st = std::make_unique<Stem>();
        st->name = d.name;
        st->file = f;
        st->numChannels = juce::jlimit (1, 2, (int) reader->numChannels);
        st->ratio = reader->sampleRate / sr;
        longest = juce::jmax (longest, (juce::int64) std::floor ((double) reader->lengthInSamples / st->ratio) - s->startOffset);

        const int bufferSamples = (int) (reader->sampleRate * 4.0);
        auto* readerSource = new juce::AudioFormatReaderSource (reader, true);
        st->buffering = new juce::BufferingAudioSource (readerSource, thread, true, bufferSamples, st->numChannels, true);
        juce::AudioSource* top = st->buffering;
        if (std::abs (st->ratio - 1.0) > 1e-9)
        {
            auto* rs = new juce::ResamplingAudioSource (st->buffering, true, st->numChannels);
            rs->setResamplingRatio (st->ratio);
            top = rs;
        }
        st->top.reset (top);

        st->outs = d.outs;
        if (st->numChannels == 2 && st->outs.size() == 1)
            st->outs.push_back (st->outs[0] + 1);
        if (st->outs.empty())
            problems.add (prefix + d.name + " has no output, it won't be heard");

        st->gain = juce::Decibels::decibelsToGain (d.totalGainDb());
        st->mute = d.mute;
        const auto firstFileSample = s->startOffset > 0 ? (juce::int64) std::llround ((double) s->startOffset * st->ratio) : 0;
        st->buffering->setNextReadPosition (firstFileSample);
        st->top->prepareToPlay (blockSize, sr); // starts buffering (and prefills)
        st->buffering->setNextReadPosition (firstFileSample);
        s->stems.push_back (std::move (st));
    }

    // MIDI
    if (def.midiFile.isNotEmpty())
    {
        auto f = def.folder.getChildFile (def.midiFile);
        juce::FileInputStream in (f);
        juce::MidiFile mf;
        if (in.openedOk() && mf.readFrom (in))
        {
            mf.convertTimestampTicksToSeconds();
            for (int t = 0; t < mf.getNumTracks(); ++t)
                if (auto* seq = mf.getTrack (t))
                    for (auto* e : *seq)
                        if (! e->message.isMetaEvent())
                            // MIDI is timed against the audio file (exported from the same start), so shift by bar 1's offset
                            s->midi.push_back ({ (juce::int64) std::llround (e->message.getTimeStamp() * sr) - s->startOffset, e->message });
            for (auto& e : s->midi)
                if (e.msg.getChannel() > 0)
                    s->midiChannels |= (juce::uint16) (1u << (e.msg.getChannel() - 1));
            std::stable_sort (s->midi.begin(), s->midi.end(),
                              [] (const MidiEvent& a, const MidiEvent& b) { return a.pos < b.pos; });
        }
        else
            problems.add (prefix + "can't read MIDI file " + def.midiFile);
    }

    // length
    if (def.lengthSeconds > 0)
        s->length = (juce::int64) std::llround (def.lengthSeconds * sr);
    else
        s->length = longest;
    if (s->length == 0 && ! s->midi.empty())
        s->length = s->midi.back().pos + (juce::int64) sr;
    if (s->length == 0)
        problems.add (prefix + "song is empty (no stems, no length)");

    auto barSample = [&] (double bar) { return (juce::int64) std::llround (s->tempo.secondsForBar (bar) * sr); };

    // vamp regions, kept in RAM so the loop is gapless
    const auto& mk = def.markers;
    if (def.end == EndMode::Vamp && mk.empty())
        problems.add (prefix + "end is 'vamp' but there are no markers, so there's nothing to loop");

    for (size_t i = 0; i < mk.size(); ++i)
    {
        const bool isVamp = mk[i].vamp || (def.end == EndMode::Vamp && i + 1 == mk.size());
        if (! isVamp)
            continue;

        Region r;
        r.name = mk[i].name;
        r.start = juce::jmax ((juce::int64) 0, barSample (mk[i].bar));
        r.end = juce::jmin (s->length, i + 1 < mk.size() ? barSample (mk[i + 1].bar) : s->length);
        if (r.end <= r.start)
            continue;
        if ((double) (r.end - r.start) > sr * 120.0)
        {
            problems.add (prefix + "vamp section '" + r.name + "' is over 2 minutes, skipped");
            continue;
        }
        for (auto& st : s->stems)
        {
            juce::AudioBuffer<float> b;
            if (st->ram.getNumSamples() > 0)   // RAM mode: loops read straight from the stem
            {
                r.ram.push_back (std::move (b));
                continue;
            }
            juce::String err;
            if (! readFileRegion (fm, st->file, r.start + s->startOffset, r.end - r.start, sr, b, err))
            {
                problems.add (prefix + err);
                b.setSize (st->numChannels, (int) (r.end - r.start));
                b.clear();
            }
            r.ram.push_back (std::move (b));
        }
        s->vamps.push_back (std::move (r));
    }

    // cues
    for (auto& m : mk)
    {
        if (m.cueFile.isEmpty())
            continue;
        Cue c;
        c.start = barSample (m.bar - def.cueLeadBars);
        juce::String err;
        if (readFileRegion (fm, def.folder.getChildFile (m.cueFile), 0, -1, sr, c.data, err))
            s->cues.push_back (std::move (c));
        else
            problems.add (prefix + err);
    }
    s->cueOuts = ! def.cueOuts.empty() ? def.cueOuts : ! defaults.cueOuts.empty() ? defaults.cueOuts : clickOuts;
    s->cueGain = juce::Decibels::decibelsToGain (def.cueGainDb);

    s->generateClick = def.click.mode == ClickDef::Mode::Generate;
    s->clickOuts = clickOuts;
    s->clickGain = juce::Decibels::decibelsToGain (def.click.gainDb + defaults.clickTrimDb);
    s->click = def.click;
    if (! def.click.secondary && defaults.secondary)
    {
        s->click.secondary = true;
        s->click.outs2 = defaults.outs2;
        s->click.gainDb2 = defaults.gainDb2;
        s->click.subdiv2 = defaults.subdiv2;
        s->click.hz2 = defaults.hz2;
    }
    s->clickOuts2 = s->click.outs2;
    s->clickGain2 = juce::Decibels::decibelsToGain (s->click.gainDb2 + defaults.clickTrimDb);
    if (def.click.mode != ClickDef::Mode::Off && s->clickOuts.empty())
        problems.add (prefix + "click has no output");

    // outputs that don't exist on this interface
    if (defaults.numOutputs > 0)
    {
        auto check = [&] (const juce::String& what, const Outs& outs)
        {
            for (auto o : outs)
                if (o >= defaults.numOutputs)
                {
                    problems.add (prefix + what + " goes to output " + juce::String (o + 1) + ", but this interface only has "
                                  + juce::String (defaults.numOutputs));
                    return;
                }
        };
        for (auto& st : def.stems) check (st.name, st.outs);
        if (s->generateClick || def.click.mode == ClickDef::Mode::File) check ("click", s->clickOuts);
        if (s->generateClick && s->click.secondary) check ("secondary click", s->clickOuts2);
        if (! def.markers.empty()) check ("cues", s->cueOuts);
    }

    return s;
}

SongInstance::~SongInstance()
{
    for (auto& st : stems)
        if (st->top != nullptr)
            st->top->releaseResources();
}

juce::String SongInstance::sectionAt (juce::int64 p) const
{
    juce::String name;
    for (auto& m : def.markers)
        if ((juce::int64) std::llround (tempo.secondsForBar (m.bar) * sampleRate) <= p)
            name = m.name;
    return name;
}

int SongInstance::regionIndexAt (juce::int64 p) const
{
    for (size_t i = 0; i < vamps.size(); ++i)
        if (p >= vamps[i].start && p < vamps[i].end)
            return (int) i;
    return -1;
}

//==============================================================================
// LiveEngine
//==============================================================================
LiveEngine::LiveEngine()
{
    readerThread.startThread (juce::Thread::Priority::high);
}

LiveEngine::~LiveEngine()
{
    readerThread.stopThread (2000);
}

void LiveEngine::prepare (double sr, int maxBlock)
{
    juce::SpinLock::ScopedLockType sl (slotLock);
    sampleRate = sr;
    blockSize = juce::jmax (32, maxBlock);
    scratchSize = juce::jmax (blockSize, 1024) * 4 + 64;
    scratch.setSize (2, scratchSize);
    midiOut.ensureSize (8192);
    state = State::Idle;
    playingFlag = false;
}

void LiveEngine::setMidiSink (MidiSink* s)
{
    juce::SpinLock::ScopedLockType sl (slotLock);
    midiSink = s;
}

void LiveEngine::setCurrent (SongInstance* s)
{
    juce::SpinLock::ScopedLockType sl (slotLock);
    if (state == State::Playing)
    {
        jassertfalse; // controller should only swap while stopped
        return;
    }
    current = s;
    pos = s != nullptr ? -s->countInSamples : 0;
    positionAtomic = pos;
}

void LiveEngine::reset()
{
    juce::SpinLock::ScopedLockType sl (slotLock);
    state = State::Idle;
    current = next = nullptr;
    segueArmed = false;
    bed = nullptr;
    looping = false;
    playingFlag = false;
    loopingAtomic = false;
    bedPlayingAtomic = false;
}

void LiveEngine::setNext (SongInstance* s, bool segue)
{
    juce::SpinLock::ScopedLockType sl (slotLock);
    next = s;
    segueArmed = segue && s != nullptr;
}

void LiveEngine::setBed (Bed* b)
{
    juce::SpinLock::ScopedLockType sl (slotLock);
    bed = b;
    if (b == nullptr)
        bedPlayingAtomic = false;
}

size_t LiveEngine::midiIndexAt (const SongInstance& s, juce::int64 p) const
{
    auto it = std::lower_bound (s.midi.begin(), s.midi.end(), p,
                                [] (const SongInstance::MidiEvent& e, juce::int64 v) { return e.pos < v; });
    return (size_t) std::distance (s.midi.begin(), it);
}

void LiveEngine::addAllNotesOff (const SongInstance& s, int offset)
{
    for (int ch = 1; ch <= 16; ++ch)
        if (s.midiChannels & (1u << (ch - 1)))
            midiOut.addEvent (juce::MidiMessage::allNotesOff (ch), offset);
}

void LiveEngine::start (SongInstance& s, bool countIn, int offset)
{
    pos = countIn ? -s.countInSamples : 0;
    looping = false;
    continueRequest = false;
    click.remaining = click2.remaining = 0;
    state = State::Playing;
    jumpAt = jumpTarget = -1;
    jumpRequest = -1;
    if (clockOn (s))
        midiOut.addEvent (juce::MidiMessage::midiStart(), offset);

    // anything at the very top of the MIDI file (Kemper preset, light scene) goes out right away,
    // before the count-in, so gear has time to switch.
    midiCursor = 0;
    const auto thresh = (juce::int64) (sampleRate * 0.001);
    while (midiCursor < s.midi.size() && s.midi[midiCursor].pos <= thresh)
        midiOut.addEvent (s.midi[midiCursor++].msg, offset);
}

void LiveEngine::process (float* const* outputs, int numOutputs, int numSamples)
{
    for (int c = 0; c < numOutputs; ++c)
        if (outputs[c] != nullptr)
            juce::FloatVectorOperations::clear (outputs[c], numSamples);

    {
        juce::SpinLock::ScopedTryLockType tl (slotLock);
        if (tl.isLocked() && scratchSize > 0)
        {
            midiOut.clear();

            if (playRequest.exchange (false) && state == State::Idle && current != nullptr)
                start (*current, true, 0);

            const bool stopNow = stopRequest.exchange (false) && state == State::Playing;

            if (auto t = jumpRequest.exchange (-1); t >= 0 && state == State::Playing && current != nullptr)
            {
                // quantized: land on the next bar line
                jumpTarget = juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, current->length - 1), t);
                if (pos < 0)
                    jumpAt = 0;
                else
                {
                    const auto bb = current->tempo.barBeatAt ((double) pos / sampleRate);
                    jumpAt = (juce::int64) std::llround (current->tempo.secondsForBar (bb.bar + 1) * sampleRate);
                    if (jumpAt <= pos) jumpAt = pos;
                }
            }

            if (state == State::Playing)
                renderSong (outputs, numOutputs, numSamples);

            if (stopNow && state == State::Playing)
            {
                // quick fade over this block, then stop
                for (int c = 0; c < numOutputs; ++c)
                    if (auto* o = outputs[c])
                        for (int i = 0; i < numSamples; ++i)
                            o[i] *= 1.0f - (float) i / (float) numSamples;
                state = State::Idle;
                jumpAt = jumpTarget = -1;
                if (current != nullptr)
                {
                    addAllNotesOff (*current, numSamples - 1);
                    if (clockOn (*current))
                        midiOut.addEvent (juce::MidiMessage::midiStop(), numSamples - 1);
                }
                ++stoppedCount;
            }

            renderBed (outputs, numOutputs, numSamples);

            // "always" MIDI clock keeps ticking between songs at the cued song's tempo
            if (state == State::Idle && clockMode.load() == 2)
            {
                const double bpm = current != nullptr ? current->tempo.quarterBpmAt (0.0) : 120.0;
                const double tickLen = sampleRate * 60.0 / (bpm * 24.0);
                while (idleClockNext < numSamples)
                {
                    midiOut.addEvent (juce::MidiMessage::midiClock(), (int) idleClockNext);
                    idleClockNext += tickLen;
                }
                idleClockNext -= numSamples;
            }
            else
                idleClockNext = 0.0;
            pendingJumpAtomic = state == State::Playing && jumpAt >= 0 ? jumpTarget : (juce::int64) -1;

            positionAtomic = pos;
            playingFlag = state == State::Playing;
            loopingAtomic = looping && state == State::Playing;

            if (midiSink != nullptr && ! midiOut.isEmpty())
                midiSink->sendBlock (midiOut, numSamples, sampleRate,
                                     current != nullptr ? &current->def.midiRoutes : nullptr);
        }
    }
    samplesProcessed += numSamples;
}

void LiveEngine::renderSong (float* const* outs, int numOuts, int n)
{
    int off = 0;
    while (off < n && state == State::Playing && current != nullptr)
    {
        auto& s = *current;
        const int ri = pos >= 0 ? s.regionIndexAt (pos) : -1;
        const SongInstance::Region* r = ri >= 0 ? &s.vamps[(size_t) ri] : nullptr;

        juce::int64 chunk = juce::jmin ((juce::int64) (n - off), (juce::int64) (scratchSize / 4));
        if (pos < 0)
            chunk = juce::jmin (chunk, -pos);
        else
        {
            if (r != nullptr) chunk = juce::jmin (chunk, r->end - pos);
            chunk = juce::jmin (chunk, s.length - pos);
        }
        if (jumpAt >= 0 && jumpAt > pos)
            chunk = juce::jmin (chunk, jumpAt - pos);

        if (chunk > 0)
        {
            renderSpan (s, outs, numOuts, off, (int) chunk, pos, (looping && r != nullptr) ? r : nullptr);
            pos += chunk;
            off += (int) chunk;
        }

        if (jumpAt >= 0 && pos >= jumpAt)
        {
            doJump (s, jumpTarget);
            jumpAt = jumpTarget = -1;
            continue;
        }

        if (r != nullptr && pos >= r->end)
        {
            if (continueRequest.exchange (false))
                looping = false;  // play on past the loop
            else
            {
                pos = r->start;   // go round again, from RAM
                looping = true;
                midiCursor = midiIndexAt (s, r->start);
                continue;
            }
        }

        if (pos >= 0 && pos >= s.length)
        {
            addAllNotesOff (s, juce::jmin (off, n - 1));
            if (clockOn (s) && ! (segueArmed && next != nullptr))
                midiOut.addEvent (juce::MidiMessage::midiStop(), juce::jmin (off, n - 1));
            if (segueArmed && next != nullptr)
            {
                current = next;
                next = nullptr;
                segueArmed = false;
                start (*current, false, juce::jmin (off, n - 1));
                ++seguedCount;
            }
            else
            {
                state = State::Idle;
                looping = false;
                ++endedCount;
            }
        }
        else if (chunk <= 0)
            break; // shouldn't happen, but never spin
    }
}

void LiveEngine::doJump (SongInstance& s, juce::int64 target)
{
    pos = target;
    looping = false;
    continueRequest = false;
    click.remaining = click2.remaining = 0;
    midiCursor = midiIndexAt (s, target);
    for (auto& st : s.stems)
        if (st->ram.getNumSamples() == 0 && st->buffering != nullptr)
            st->buffering->setNextReadPosition ((juce::int64) std::llround ((double) juce::jmax ((juce::int64) 0, target + s.startOffset) * st->ratio));
}

void LiveEngine::renderSpan (SongInstance& s, float* const* outs, int numOuts, int offset, int len,
                             juce::int64 p, const SongInstance::Region* ram)
{
    auto addTo = [&] (int out, const float* src, float gain, int dstOffset, int count)
    {
        if (out >= 0 && out < numOuts && outs[out] != nullptr && count > 0)
            juce::FloatVectorOperations::addWithMultiply (outs[out] + dstOffset, src, gain, count);
    };

    // ---- stems (only from bar 1 on) ----
    if (p >= 0)
    {
        for (size_t i = 0; i < s.stems.size(); ++i)
        {
            auto& st = *s.stems[i];
            scratch.clear();

            if (st.ram.getNumSamples() > 0)
            {
                // RAM mode: copy straight from the stem (bar 1 may sit anywhere in the file)
                const auto filePos = p + s.startOffset;
                const auto a = juce::jmax ((juce::int64) 0, filePos);
                const auto b = juce::jmin ((juce::int64) st.ram.getNumSamples(), filePos + len);
                if (a < b)
                    for (int c = 0; c < juce::jmin (2, st.ram.getNumChannels()); ++c)
                        scratch.copyFrom (c, (int) (a - filePos), st.ram, c, (int) a, (int) (b - a));
            }
            else if (ram != nullptr)
            {
                auto& b = ram->ram[i];
                const int o = (int) (p - ram->start);
                const int count = juce::jlimit (0, len, b.getNumSamples() - o);
                for (int c = 0; c < juce::jmin (2, b.getNumChannels()); ++c)
                    scratch.copyFrom (c, 0, b, c, o, count);
            }
            else
            {
                if (offline)
                {
                    juce::AudioSourceChannelInfo want (&scratch, 0,
                        juce::jmin (scratchSize, (int) std::ceil (len * st.ratio) + 8));
                    st.buffering->waitForNextAudioBlockReady (want, 5000);
                }
                // bar 1 before the start of the file (negative offset): silence until the file starts
                const auto filePos = p + s.startOffset;
                const int silent = filePos < 0 ? (int) juce::jmin ((juce::int64) len, -filePos) : 0;
                if (silent < len)
                {
                    juce::AudioSourceChannelInfo info (&scratch, silent, len - silent);
                    st.top->getNextAudioBlock (info); // always read, even muted, to stay in sync
                }
            }

            if (st.mute.load() || st.outs.empty())
                continue;

            if (st.numChannels == 1)
            {
                for (auto o : st.outs)
                    addTo (o, scratch.getReadPointer (0), st.gain, offset, len);
            }
            else
            {
                addTo (st.outs[0], scratch.getReadPointer (0), st.gain, offset, len);
                if (st.outs.size() > 1)
                    addTo (st.outs[1], scratch.getReadPointer (1), st.gain, offset, len);
            }
        }
    }

    // ---- generated click (count-in too): main, plus an optional secondary on its own output ----
    auto renderClick = [&] (ClickVoice& v, const Outs& outsList, float gain, int subdiv, float accentHz, float beatHz, bool accentOne)
    {
        if (outsList.empty()) return;
        std::array<std::pair<int, int>, 128> starts;
        size_t numStarts = 0;
        s.tempo.forEachClick (p, p + len, sampleRate, subdiv, [&] (juce::int64 at, int level)
        {
            if (numStarts < starts.size())
                starts[numStarts++] = { (int) (at - p), level };
        });
        if (numStarts == 0 && v.remaining == 0) return;

        auto* buf = scratch.getWritePointer (0);
        juce::FloatVectorOperations::clear (buf, len);
        size_t ns = 0;
        for (int i = 0; i < len; ++i)
        {
            while (ns < numStarts && starts[ns].first <= i)
            {
                const int level = starts[ns].second;
                const bool accent = level == 0 && accentOne;
                const bool quiet = level == 2 && s.click.accentPulse;
                v.freq = accent ? accentHz : beatHz;
                v.amp = accent ? 1.0f : quiet ? 0.4f : 0.75f;
                v.total = v.remaining = (int) (sampleRate * 0.035);
                v.phase = 0;
                ++ns;
            }
            if (v.remaining > 0)
            {
                const double t = (double) (v.total - v.remaining) / sampleRate;
                buf[i] = v.amp * (float) (std::exp (-t / 0.008) * std::sin (v.phase));
                v.phase += juce::MathConstants<double>::twoPi * v.freq / sampleRate;
                --v.remaining;
            }
        }
        for (auto o : outsList)
            addTo (o, buf, gain, offset, len);
    };

    if (s.generateClick)
    {
        renderClick (click, s.clickOuts, s.clickGain, s.click.subdiv, s.click.accentHz, s.click.beatHz, s.click.accentOne);
        if (s.click.secondary)
            renderClick (click2, s.clickOuts2.empty() ? s.clickOuts : s.clickOuts2, s.clickGain2,
                         s.click.subdiv2, s.click.hz2, s.click.hz2, false);
    }

    // ---- audio cues (can start in the count-in) ----
    for (auto& c : s.cues)
    {
        const auto cs = c.start, ce = c.start + c.data.getNumSamples();
        const auto a = juce::jmax (p, cs), b = juce::jmin (p + len, ce);
        if (a >= b) continue;
        for (size_t j = 0; j < s.cueOuts.size(); ++j)
        {
            const int ch = juce::jmin ((int) j, c.data.getNumChannels() - 1);
            addTo (s.cueOuts[j], c.data.getReadPointer (ch, (int) (a - cs)), s.cueGain,
                   offset + (int) (a - p), (int) (b - a));
        }
    }

    // ---- MIDI clock (follows the tempo map, count-in included) ----
    if (clockOn (s))
        s.tempo.forEachClockTick (p, p + len, sampleRate, [&] (juce::int64 at)
        {
            midiOut.addEvent (juce::MidiMessage::midiClock(), offset + (int) (at - p));
        });

    // ---- MIDI ----
    while (midiCursor < s.midi.size() && s.midi[midiCursor].pos < p + len)
    {
        auto& e = s.midi[midiCursor++];
        if (e.pos >= p)
            midiOut.addEvent (e.msg, offset + (int) (e.pos - p));
    }
}

void LiveEngine::renderBed (float* const* outs, int numOuts, int n)
{
    if (bed != lastBed)
    {
        lastBed = bed;
        bedPos = 0;
        bedFadeRemain = -1;
        bedFadeIn = (juce::int64) (0.5 * sampleRate);
        bedFinished = false;
        bedFadeRequest = -1.0;
    }

    if (bed == nullptr || bedFinished || bed->data.getNumSamples() == 0)
    {
        bedPlayingAtomic = false;
        return;
    }

    if (auto f = bedFadeRequest.exchange (-1.0); f >= 0.0 && bedFadeRemain < 0)
        bedFadeRemain = bedFadeTotal = juce::jmax ((juce::int64) 1, (juce::int64) (f * sampleRate));

    const int len = bed->data.getNumSamples();
    const int numCh = bed->data.getNumChannels();
    const auto fadeInTotal = (double) (0.5 * sampleRate);

    for (int i = 0; i < n; ++i)
    {
        float g = bed->gain;
        if (bedFadeIn > 0)
        {
            g *= 1.0f - (float) ((double) bedFadeIn / fadeInTotal);
            --bedFadeIn;
        }
        if (bedFadeRemain >= 0)
        {
            if (bedFadeRemain == 0)
            {
                bedFinished = true;
                ++bedDoneCount;
                break;
            }
            g *= (float) ((double) bedFadeRemain / (double) bedFadeTotal);
            --bedFadeRemain;
        }
        for (size_t j = 0; j < bed->outs.size(); ++j)
        {
            const int o = bed->outs[j];
            if (o >= 0 && o < numOuts && outs[o] != nullptr)
                outs[o][i] += bed->data.getSample (juce::jmin ((int) j, numCh - 1), (int) bedPos) * g;
        }
        if (++bedPos >= len)
            bedPos = 0;
    }
    bedPlayingAtomic = ! bedFinished;
}

} // namespace shedlive
