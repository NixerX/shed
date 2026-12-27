#include "Engine.h"

using namespace juce;

namespace
{
    const Colour trackPalette[] = {
        Colour (0xff5b9bd5), Colour (0xffed7d31), Colour (0xff70ad47), Colour (0xffffc000),
        Colour (0xff9e72c3), Colour (0xff4bc4c4), Colour (0xffe06c75), Colour (0xffa9a9a9)
    };

    constexpr int maxBlock = 8192;
}

Engine::Engine()
{
    midiInput.reset (sampleRate);
    previewInput.reset (sampleRate);
    master.setSize (8, maxBlock);   // extra channels for master FX with side inputs
    zeros.assign ((size_t) maxBlock, 0.0f);
    liveMidi.ensureSize (4096);
    previewMidi.ensureSize (4096);
}

Engine::~Engine()
{
    shutdown();
}

void Engine::initialise (PropertiesFile* props)
{
    formatManager.addDefaultFormats();
    audioFormats.registerBasicFormats();

    if (props != nullptr)
        if (auto xml = props->getXmlValue ("pluginList"))
            knownPlugins.recreateFromXml (*xml);

    std::unique_ptr<XmlElement> savedDevice;
    if (props != nullptr)
        savedDevice = props->getXmlValue ("audioDevice");

    auto err = deviceManager.initialise (8, 2, savedDevice.get(), true);
    if (err.isNotEmpty())
    {
        DBG ("Audio device error: " << err);
    }

    for (auto& d : MidiInput::getAvailableDevices())
        deviceManager.setMidiInputDeviceEnabled (d.identifier, true);

    deviceManager.addMidiInputDeviceCallback ({}, &midiInput);
    writerThread.startThread();
    deviceManager.addAudioCallback (this);
}

void Engine::shutdown()
{
    if (isShutdown) return;
    isShutdown = true;

    if (recording)
        finishRecording();

    deviceManager.removeAudioCallback (this);
    deviceManager.removeMidiInputDeviceCallback ({}, &midiInput);
    deviceManager.closeAudioDevice();

    OwnedArray<Track> old;
    OwnedArray<Bus> oldBuses;
    std::vector<PluginSlot> oldFx;
    {
        const ScopedLock sl (lock);
        old.swapWith (tracks);
        oldBuses.swapWith (buses);
        oldFx.swap (masterFx);
    }
    old.clear();
    oldBuses.clear();
    oldFx.clear();
    writerThread.stopThread (2000);
}

//==============================================================================
void Engine::prepareTrack (Track& t)
{
    int maxCh = 2;
    for (auto& slot : t.plugins)
    {
        if (slot.instance == nullptr) continue;
        slot.instance->setPlayHead (this);
        slot.instance->prepareToPlay (sampleRate, blockSize);
        maxCh = jmax (maxCh, slot.instance->getTotalNumInputChannels(), slot.instance->getTotalNumOutputChannels());
    }
    t.scratch.setSize (jmin (maxCh, 64), maxBlock, false, true, true);
    t.fxScratch.setSize (8, maxBlock, false, true, true);
    for (auto* so : t.subOuts) prepareChain (so->fx, so->buf);
    t.midi.ensureSize (8192);
    if (t.recEvents.capacity() < 65536)
        t.recEvents.reserve (65536);
}

void Engine::prepareAll()
{
    for (auto* t : tracks)
        prepareTrack (*t);
    for (auto* b : buses)
        prepareChain (b->fx, b->buf);
    prepareChain (masterFx, master);
}

void Engine::prepareChain (std::vector<PluginSlot>& chain, AudioBuffer<float>& buf)
{
    int maxCh = 2;
    for (auto& slot : chain)
    {
        if (slot.instance == nullptr) continue;
        slot.instance->setPlayHead (this);
        slot.instance->prepareToPlay (sampleRate, blockSize);
        maxCh = jmax (maxCh, slot.instance->getTotalNumInputChannels(), slot.instance->getTotalNumOutputChannels());
    }
    buf.setSize (jlimit (8, 32, maxCh), maxBlock, true, true, true);
}

void Engine::forEachPlugin (const std::function<void (AudioPluginInstance&)>& fn)
{
    auto chain = [&] (std::vector<PluginSlot>& c) { for (auto& s : c) if (s.instance != nullptr) fn (*s.instance); };
    for (auto* t : tracks)
    {
        chain (t->plugins);
        for (auto* so : t->subOuts) chain (so->fx);
    }
    for (auto* b : buses) chain (b->fx);
    chain (masterFx);
}

void Engine::audioDeviceAboutToStart (AudioIODevice* device)
{
    const ScopedLock sl (lock);
    const double newRate = device->getCurrentSampleRate();
    const bool rateChanged = std::abs (newRate - sampleRate) > 0.5;
    sampleRate = newRate;
    blockSize = jlimit (16, maxBlock, device->getCurrentBufferSizeSamples());
    recordLatency = device->getInputLatencyInSamples() + device->getOutputLatencyInSamples();
    midiInput.reset (sampleRate);
    previewInput.reset (sampleRate);

    if (rateChanged)
    {
        for (auto* t : tracks)
            for (auto* c : t->audioClips)
            {
                String err;
                loadClipData (*c, err);
            }
    }

    prepareAll();
}

void Engine::audioDeviceStopped()
{
    const ScopedLock sl (lock);
    forEachPlugin ([] (AudioPluginInstance& p) { p.releaseResources(); });
}

//==============================================================================
Track* Engine::addTrack (TrackType type, const String& name)
{
    auto t = std::make_unique<Track>();
    t->type = type;
    int count = 1;
    for (auto* other : tracks)
        if (other->type == type) ++count;
    t->name = name.isNotEmpty() ? name : (type == TrackType::Audio ? "Audio " : "MIDI ") + String (count);
    t->colour = trackPalette[colourIndex++ % numElementsInArray (trackPalette)];
    prepareTrack (*t);

    auto* raw = t.get();
    {
        const ScopedLock sl (lock);
        tracks.add (t.release());
    }
    sendChangeMessage();
    return raw;
}

void Engine::removeTrack (int index)
{
    std::unique_ptr<Track> doomed;
    {
        const ScopedLock sl (lock);
        if (! isPositiveAndBelow (index, tracks.size())) return;
        doomed.reset (tracks.removeAndReturn (index));
    }
    clearUndoHistory();   // the history refers to tracks by pointer
    doomed.reset();
    sendChangeMessage();
}

void Engine::clearProject()
{
    stop();
    OwnedArray<Track> old;
    OwnedArray<Bus> oldBuses;
    std::vector<PluginSlot> oldFx;
    {
        const ScopedLock sl (lock);
        old.swapWith (tracks);
        oldBuses.swapWith (buses);
        oldFx.swap (masterFx);
    }
    old.clear();
    oldBuses.clear();
    oldFx.clear();
    clearUndoHistory();
    position = 0;
    bpm = 120.0;
    masterGainDb = 0.0f;
    colourIndex = 0;
    regions.clear();
    sendChangeMessage();
}

int Engine::indexOf (const Track* t) const
{
    for (int i = 0; i < tracks.size(); ++i)
        if (tracks[i] == t) return i;
    return -1;
}

Track* Engine::findTrackForMidiClip (const MidiClip* c, int* indexOut) const
{
    for (int i = 0; i < tracks.size(); ++i)
        if (tracks[i]->midiClips.contains (c))
        {
            if (indexOut != nullptr) *indexOut = i;
            return tracks[i];
        }
    return nullptr;
}

//==============================================================================
void Engine::loadClipData (AudioClip& c, String& error)
{
    std::unique_ptr<AudioFormatReader> reader (audioFormats.createReaderFor (c.file));
    if (reader == nullptr)
    {
        error = "Couldn't read " + c.file.getFileName();
        return;
    }

    if (reader->lengthInSamples > (int64) std::numeric_limits<int>::max() / 2)
    {
        error = c.file.getFileName() + " is too long";
        return;
    }

    const int len = (int) reader->lengthInSamples;
    const int numCh = (int) jmin (2u, reader->numChannels);
    AudioBuffer<float> src (numCh, len + 16);
    src.clear();
    reader->read (&src, 0, len, 0, true, numCh > 1);

    std::shared_ptr<AudioBuffer<float>> data;
    const double ratio = reader->sampleRate / sampleRate;

    if (std::abs (ratio - 1.0) > 1.0e-6)
    {
        const int outLen = (int) std::floor (len / ratio);
        data = std::make_shared<AudioBuffer<float>> (numCh, outLen);
        for (int ch = 0; ch < numCh; ++ch)
        {
            LagrangeInterpolator interp;
            interp.process (ratio, src.getReadPointer (ch), data->getWritePointer (ch), outLen);
        }
    }
    else
    {
        data = std::make_shared<AudioBuffer<float>> (numCh, len);
        for (int ch = 0; ch < numCh; ++ch)
            data->copyFrom (ch, 0, src, ch, 0, len);
    }

    std::vector<float> peaks ((size_t) (data->getNumSamples() / AudioClip::peakBlock + 1), 0.0f);
    for (size_t b = 0; b < peaks.size(); ++b)
    {
        const int s0 = (int) b * AudioClip::peakBlock;
        const int count = jmin (AudioClip::peakBlock, data->getNumSamples() - s0);
        if (count <= 0) break;
        float m = 0.0f;
        for (int ch = 0; ch < numCh; ++ch)
            m = jmax (m, data->getMagnitude (ch, s0, count));
        peaks[b] = m;
    }

    const ScopedLock sl (lock);
    c.data = std::move (data);
    c.peaks = std::move (peaks);
    c.sourceLength = c.data->getNumSamples() / sampleRate;
}

AudioClip* Engine::addAudioClip (Track& t, const File& file, double startSeconds, String& error)
{
    auto c = std::make_unique<AudioClip>();
    c->file = file;
    c->start = jmax (0.0, startSeconds);
    loadClipData (*c, error);
    if (c->data == nullptr)
        return nullptr;

    c->length = c->sourceLength;
    auto* raw = c.get();
    {
        const ScopedLock sl (lock);
        t.audioClips.add (c.release());
    }
    sendChangeMessage();
    return raw;
}

MidiClip* Engine::addMidiClip (Track& t, double startBeat, double lengthBeats)
{
    auto c = std::make_unique<MidiClip>();
    c->start = jmax (0.0, startBeat);
    c->length = jmax (0.25, lengthBeats);
    c->name = t.name;
    auto* raw = c.get();
    {
        const ScopedLock sl (lock);
        t.midiClips.add (c.release());
    }
    sendChangeMessage();
    return raw;
}

void Engine::deleteAudioClip (Track& t, AudioClip* c)
{
    {
        const ScopedLock sl (lock);
        t.audioClips.removeObject (c);
    }
    sendChangeMessage();
}

void Engine::deleteMidiClip (Track& t, MidiClip* c)
{
    {
        const ScopedLock sl (lock);
        t.midiClips.removeObject (c);
        t.needNotesOff = true;
    }
    sendChangeMessage();
}

void Engine::splitClipsAt (Track& t, double seconds)
{
    const ScopedLock sl (lock);

    for (int i = t.audioClips.size(); --i >= 0;)
    {
        auto* c = t.audioClips[i];
        const double rel = seconds - c->start;
        if (rel <= 0.001 || rel >= c->length - 0.001) continue;

        auto right = std::make_unique<AudioClip> (*c);
        right->start = seconds;
        right->offset = c->offset + rel;
        right->length = c->length - rel;
        c->length = rel;
        t.audioClips.add (right.release());
    }

    const double beat = secondsToBeats (seconds);
    for (int i = t.midiClips.size(); --i >= 0;)
    {
        auto* c = t.midiClips[i];
        const double rel = beat - c->start;
        if (rel <= 0.001 || rel >= c->length - 0.001) continue;

        auto right = std::make_unique<MidiClip>();
        right->name = c->name;
        right->start = beat;
        right->length = c->length - rel;

        std::vector<MidiNote> left;
        for (auto n : c->notes)
        {
            if (n.start >= rel) { n.start -= rel; right->notes.push_back (n); }
            else left.push_back (n);
        }
        c->notes = std::move (left);
        std::vector<MidiCtl> leftCtl;
        for (auto k : c->ctls)
        {
            if (k.start >= rel) { k.start -= rel; right->ctls.push_back (k); }
            else leftCtl.push_back (k);
        }
        c->ctls = std::move (leftCtl);
        c->length = rel;
        t.midiClips.add (right.release());
    }

    t.needNotesOff = true;
    sendChangeMessage();
}

//==============================================================================
std::unique_ptr<AudioPluginInstance> Engine::createPlugin (const PluginDescription& desc, String& error)
{
    auto inst = formatManager.createPluginInstance (desc, sampleRate, blockSize, error);
    if (inst == nullptr)
    {
        if (error.isEmpty()) error = "Couldn't load " + desc.name;
        return nullptr;
    }

    auto layout = inst->getBusesLayout();
    if (! layout.inputBuses.isEmpty())  layout.inputBuses.getReference (0)  = AudioChannelSet::stereo();
    if (! layout.outputBuses.isEmpty()) layout.outputBuses.getReference (0) = AudioChannelSet::stereo();
    inst->setBusesLayout (layout); // fine if the plugin refuses; we adapt to whatever it has

    inst->setPlayHead (this);
    inst->prepareToPlay (sampleRate, blockSize);
    return inst;
}

AudioPluginInstance* Engine::addPlugin (Track& t, const PluginDescription& desc, String& error)
{
    auto inst = createPlugin (desc, error);
    if (inst == nullptr) return nullptr;
    auto* raw = inst.get();

    const int need = jmin (64, jmax (2, inst->getTotalNumInputChannels(), inst->getTotalNumOutputChannels()));
    {
        const ScopedLock sl (lock);
        if (t.scratch.getNumChannels() < need)
            t.scratch.setSize (need, maxBlock, false, true, true);
        t.plugins.push_back ({ std::move (inst), false, desc });
    }
    sendChangeMessage();
    return raw;
}

AudioPluginInstance* Engine::addChainPlugin (std::vector<PluginSlot>& chain, AudioBuffer<float>& buf,
                                             const PluginDescription& desc, String& error)
{
    auto inst = createPlugin (desc, error);
    if (inst == nullptr) return nullptr;
    auto* raw = inst.get();
    const int need = jlimit (8, 32, jmax (inst->getTotalNumInputChannels(), inst->getTotalNumOutputChannels()));
    {
        const ScopedLock sl (lock);
        if (buf.getNumChannels() < need)
            buf.setSize (need, maxBlock, true, true, true);
        chain.push_back ({ std::move (inst), false, desc });
    }
    sendChangeMessage();
    return raw;
}

std::unique_ptr<AudioPluginInstance> Engine::takeChainPlugin (std::vector<PluginSlot>& chain, int slot)
{
    std::unique_ptr<AudioPluginInstance> out;
    {
        const ScopedLock sl (lock);
        if (! isPositiveAndBelow (slot, (int) chain.size())) return {};
        out = std::move (chain[(size_t) slot].instance);
        chain.erase (chain.begin() + slot);
    }
    if (out != nullptr)
        out->releaseResources();
    sendChangeMessage();
    return out;
}

//==============================================================================
// Multi-out instruments
bool Engine::enableMultiOut (Track& t, String& error)
{
    AudioPluginInstance* inst = t.plugins.empty() ? nullptr : t.plugins[0].instance.get();
    if (inst == nullptr)
    {
        error = "Load an instrument on this track first.";
        return false;
    }

    std::vector<std::unique_ptr<SubOut>> made;
    String busReport;
    {
        const ScopedLock sl (lock);
        inst->releaseResources();

        // Turn on every output the plugin offers (main stays stereo). Plugins differ in what they accept, so try
        // a few ways and stop at the first that gets extra channels going.
        auto extraChannels = [inst]
        {
            int n = 0;
            for (int b = 0; b < inst->getBusCount (false); ++b)
                if (auto* bus = inst->getBus (false, b))
                    if (bus->isEnabled()) n += bus->getNumberOfChannels();
            return n - 2;
        };
        auto wanted = [] (AudioProcessor::Bus* bus)
        {
            auto d = bus->getDefaultLayout();
            return d.isDisabled() ? AudioChannelSet::stereo() : d;
        };

        // Audio Units with a variable output count (Kontakt's AU) start with one output: add more first
        if (inst->canAddBus (false))
            while (inst->getBusCount (false) < 16 && inst->addBus (false)) {}

        // 1. every output at once, inputs left as they are
        {
            auto layout = inst->getBusesLayout();
            for (int b = 1; b < layout.outputBuses.size(); ++b)
                if (auto* bus = inst->getBus (false, b)) layout.outputBuses.getReference (b) = wanted (bus);
            inst->setBusesLayout (layout);
        }
        // 2. the same with the inputs switched off (an instrument doesn't need them; some won't change outputs otherwise)
        if (extraChannels() <= 0)
        {
            auto layout = inst->getBusesLayout();
            for (auto& in : layout.inputBuses) in = AudioChannelSet::disabled();
            for (int b = 1; b < layout.outputBuses.size(); ++b)
                if (auto* bus = inst->getBus (false, b)) layout.outputBuses.getReference (b) = wanted (bus);
            inst->setBusesLayout (layout);
        }
        // 3. one output at a time (VST3 plugins that only accept small changes)
        if (extraChannels() <= 0)
            for (int b = 1; b < inst->getBusCount (false); ++b)
                if (auto* bus = inst->getBus (false, b))
                    if (! bus->isEnabled() && ! bus->enable (true))
                        bus->setCurrentLayout (AudioChannelSet::stereo());
        // 4. JUCE's own "everything on"
        if (extraChannels() <= 0)
            inst->enableAllBuses();

        busReport = String (inst->getPluginDescription().pluginFormatName) + ", " + String (inst->getBusCount (false)) + " output bus(es):";
        for (int b = 0; b < inst->getBusCount (false); ++b)
            if (auto* bus = inst->getBus (false, b))
                busReport << " [" << bus->getName() << " " << (bus->isEnabled() ? bus->getCurrentLayout().getDescription() : String ("off")) << "]";
        inst->prepareToPlay (sampleRate, blockSize);

        auto addPairs = [&] (const String& base, int first, int count, bool numbered)
        {
            // split a wide bus into stereo pairs (and a mono one if it's odd)
            for (int c = 0; c < count; c += 2)
            {
                auto so = std::make_unique<SubOut>();
                so->firstChannel = first + c;
                so->numChannels = jmin (2, count - c);
                so->name = numbered ? base + " " + String (first + c + 1) + (so->numChannels == 2 ? "/" + String (first + c + 2) : String())
                                    : base;
                made.push_back (std::move (so));
            }
        };

        // a main bus wider than stereo: its channels past 1/2 are extra outputs
        if (auto* mainBus = inst->getBus (false, 0))
            if (mainBus->isEnabled() && mainBus->getNumberOfChannels() > 2)
                addPairs ("Out", 2, mainBus->getNumberOfChannels() - 2, true);

        for (int b = 1; b < inst->getBusCount (false); ++b)
        {
            auto* bus = inst->getBus (false, b);
            if (bus == nullptr || ! bus->isEnabled() || bus->getNumberOfChannels() == 0) continue;
            const int first = bus->getChannelIndexInProcessBlockBuffer (0);
            const int n = bus->getNumberOfChannels();
            auto name = bus->getName().trim();
            if (name.isEmpty()) name = "Out";
            if (n <= 2) addPairs (name, first, n, false);
            else        addPairs (name, first, n, true);
        }
    }

    if (made.empty())
    {
        error = inst->getName() + " didn't turn on any extra outputs.\n\n"
                "Some instruments only offer them once you route kit pieces / instruments to separate outputs inside "
                "the plugin (Kontakt: its Outputs panel; SD3: Mixer > apply multi-channel outputs). If the plugin comes "
                "in a multi-out version, load that one instead.\n\nWhat the plugin reported: " + busReport;
        prepareTrack (t);
        return false;
    }

    {
        const ScopedLock sl (lock);
        t.subOuts.clear();
        for (auto& so : made) t.subOuts.add (so.release());
        prepareTrack (t);
        t.needNotesOff = true;
    }
    sendChangeMessage();
    return true;
}

void Engine::disableMultiOut (Track& t)
{
    OwnedArray<SubOut> old;
    {
        const ScopedLock sl (lock);
        old.swapWith (t.subOuts);
        if (! t.plugins.empty() && t.plugins[0].instance != nullptr)
        {
            auto* inst = t.plugins[0].instance.get();
            inst->releaseResources();
            auto layout = inst->getBusesLayout();
            for (int b = 1; b < layout.outputBuses.size(); ++b)
                layout.outputBuses.getReference (b) = AudioChannelSet::disabled();
            inst->setBusesLayout (layout);   // if the plugin insists on its outputs, they're just ignored
        }
        prepareTrack (t);
    }
    old.clear();
    sendChangeMessage();
}

//==============================================================================
// Buses
Bus* Engine::addBus (const String& name)
{
    auto b = std::make_unique<Bus>();
    b->name = name.isNotEmpty() ? name : "Bus " + String (buses.size() + 1);
    prepareChain (b->fx, b->buf);
    auto* raw = b.get();
    {
        const ScopedLock sl (lock);
        buses.add (b.release());
    }
    sendChangeMessage();
    return raw;
}

void Engine::removeBus (int index)
{
    std::unique_ptr<Bus> doomed;
    {
        const ScopedLock sl (lock);
        if (! isPositiveAndBelow (index, buses.size())) return;
        auto fixOutput = [index] (int& o) { if (o == index) o = -1; else if (o > index) --o; };
        auto fixSends = [index] (std::vector<Send>& ss)
        {
            ss.erase (std::remove_if (ss.begin(), ss.end(), [index] (auto& x) { return x.bus == index; }), ss.end());
            for (auto& x : ss) if (x.bus > index) --x.bus;
        };
        for (auto* t : tracks)
        {
            fixOutput (t->output);
            fixSends (t->sends);
            for (auto* so : t->subOuts) { fixOutput (so->output); fixSends (so->sends); }
        }
        doomed.reset (buses.removeAndReturn (index));
    }
    doomed.reset();
    sendChangeMessage();
}

String Engine::outputName (int output) const
{
    return isPositiveAndBelow (output, buses.size()) ? buses[output]->name : String ("Master");
}

std::unique_ptr<AudioPluginInstance> Engine::takePlugin (Track& t, int slot)
{
    std::unique_ptr<AudioPluginInstance> out;
    {
        const ScopedLock sl (lock);
        if (! isPositiveAndBelow (slot, (int) t.plugins.size())) return {};
        out = std::move (t.plugins[(size_t) slot].instance);
        t.plugins.erase (t.plugins.begin() + slot);
        t.needNotesOff = true;
    }
    if (out != nullptr)
        out->releaseResources();
    sendChangeMessage();
    return out;
}

//==============================================================================
void Engine::play()
{
    chasePending = true;   // notes already sounding at the start point get retriggered
    playing = true;
    sendChangeMessage();
}

void Engine::stop()
{
    if (recording)
        finishRecording();
    playing = false;
    flagAllNotesOff();
    sendChangeMessage();
}

void Engine::flagAllNotesOff()
{
    for (auto* t : tracks)
        t->needNotesOff = true;
}

void Engine::setPosition (int64 samples)
{
    if (recording) return;
    position = jmax ((int64) 0, samples);
    flagAllNotesOff();
    chasePending = true;
    sendChangeMessage();
}

File Engine::getRecordingsFolder() const
{
    auto f = File::getSpecialLocation (File::userMusicDirectory).getChildFile ("Shed").getChildFile ("Recordings");
    f.createDirectory();
    return f;
}

void Engine::toggleRecord()
{
    if (recording)
    {
        stop();
        return;
    }

    const auto stamp = Time::getCurrentTime().formatted ("%Y%m%d_%H%M%S");
    const ScopedLock sl (lock);
    recordStart = position.load();

    for (auto* t : tracks)
    {
        if (! t->armed) continue;

        if (t->type == TrackType::Midi)
        {
            t->recEvents.clear();
            continue;
        }

        const int numCh = t->inputChannel < 0 ? 2 : 1;
        t->recFile = getRecordingsFolder().getNonexistentChildFile (File::createLegalFileName (t->name) + "_" + stamp, ".wav");
        auto stream = std::make_unique<FileOutputStream> (t->recFile);
        if (! stream->openedOk()) continue;

        WavAudioFormat wav;
        if (auto* w = wav.createWriterFor (stream.get(), sampleRate, (unsigned int) numCh, 24, {}, 0))
        {
            stream.release();
            t->recWriter = std::make_unique<AudioFormatWriter::ThreadedWriter> (w, writerThread, 65536);
        }
    }

    recording = true;
    chasePending = true;
    playing = true;
    sendChangeMessage();
}

void Engine::finishRecording()
{
    struct Pending
    {
        Track* track;
        std::unique_ptr<AudioFormatWriter::ThreadedWriter> writer;
        File file;
        std::vector<RecordedMidiEvent> events;
        bool isMidi;
    };
    std::vector<Pending> pending;
    int64 endPos = 0;

    {
        const ScopedLock sl (lock);
        recording = false;
        endPos = position.load();
        for (auto* t : tracks)
        {
            if (t->recWriter != nullptr)
                pending.push_back ({ t, std::move (t->recWriter), t->recFile, {}, false });
            else if (t->armed && t->type == TrackType::Midi && ! t->recEvents.empty())
            {
                Pending p { t, nullptr, {}, {}, true };
                p.events = t->recEvents;
                t->recEvents.clear();
                pending.push_back (std::move (p));
            }
        }
    }

    const double startSec = recordStart / sampleRate;
    const double latencySec = recordLatency / sampleRate;
    ScopedEdit undoStep (*this, "Record");

    for (auto& p : pending)
    {
        if (indexOf (p.track) < 0) continue;

        if (! p.isMidi)
        {
            p.writer.reset(); // flushes the file
            String err;
            if (auto* c = addAudioClip (*p.track, p.file, startSec, err))
            {
                const ScopedLock sl (lock);
                c->offset = jmin (latencySec, c->sourceLength);
                c->length = jmax (0.0, c->sourceLength - c->offset);
            }
            continue;
        }

        // Turn the recorded events into notes and controller events, in beats from the start of the timeline
        const double spb = samplesPerBeat();
        const double recBeat = recordStart / spb;
        const double endAbs = endPos / spb;
        double onAt[128];
        int onVel[128];
        for (int i = 0; i < 128; ++i) { onAt[i] = -1.0; onVel[i] = 0; }

        std::vector<MidiNote> notes;   // starts are absolute beats for now
        std::vector<MidiCtl> ctls;
        auto close = [&] (int n, double at)
        {
            if (onAt[n] < 0) return;
            MidiNote nt;
            nt.note = n; nt.velocity = onVel[n]; nt.start = onAt[n]; nt.length = jmax (1.0 / 64.0, at - onAt[n]);
            notes.push_back (nt);
            onAt[n] = -1.0;
        };

        for (auto& e : p.events)
        {
            const double beat = e.pos / spb;
            const int status = e.b0 & 0xf0;
            const int n = e.b1 & 0x7f;
            if (status == 0x90 && e.b2 > 0)
            {
                close (n, beat);
                onAt[n] = beat;
                onVel[n] = e.b2;
            }
            else if (status == 0x80 || status == 0x90)
                close (n, beat);
            else
            {
                MidiCtl k;
                const uint8 raw[3] = { e.b0, e.b1, e.b2 };
                const int len = (status == 0xC0 || status == 0xD0) ? 2 : 3;
                if (! MidiCtl::fromMessage (MidiMessage (raw, len), k)) continue;
                k.start = beat;
                // drop exact repeats (controllers often resend the same value)
                bool repeat = false;
                for (auto it = ctls.rbegin(); it != ctls.rend(); ++it)
                    if (it->type == k.type && it->number == k.number) { repeat = it->value == k.value; break; }
                if (! repeat) ctls.push_back (k);
            }
        }
        for (int n = 0; n < 128; ++n)
            close (n, endAbs);

        if (notes.empty() && ctls.empty()) continue;

        // Overdub: merge into the clip the take started in, if there is one
        MidiClip* target = nullptr;
        if (midiOverdub)
            for (auto* c : p.track->midiClips)
                if (recBeat >= c->start - 1.0e-6 && recBeat < c->start + c->length)
                    { target = c; break; }

        if (target == nullptr)
        {
            const double clipStart = std::floor (recBeat / 4.0) * 4.0;
            target = addMidiClip (*p.track, clipStart, jmax (4.0, std::ceil ((endAbs - clipStart) / 4.0) * 4.0));
        }

        const ScopedLock sl (lock);
        for (auto& nt : notes) { nt.start -= target->start; target->notes.push_back (nt); }
        for (auto& k : ctls)   { k.start = jmax (0.0, k.start - target->start); target->ctls.push_back (k); }
        std::stable_sort (target->ctls.begin(), target->ctls.end(), [] (auto& a, auto& b) { return a.start < b.start; });
        target->length = jmax (target->length, std::ceil ((endAbs - target->start) / 4.0) * 4.0);
        p.track->needNotesOff = true;
    }

    sendChangeMessage();
}

//==============================================================================
// Undo / redo
//==============================================================================
struct ClipsAction : public UndoableAction
{
    struct Entry { Engine::TrackClips before, after; };
    ClipsAction (Engine& e, std::vector<Entry> en) : engine (e), entries (std::move (en)) {}

    bool perform() override
    {
        if (firstPerform) { firstPerform = false; return true; }   // the edit itself already happened
        for (auto& en : entries) engine.restoreClips (en.after);
        return true;
    }
    bool undo() override
    {
        for (auto& en : entries) engine.restoreClips (en.before);
        return true;
    }
    int getSizeInUnits() override
    {
        size_t n = 0;
        for (auto& en : entries)
            for (auto* tc : { &en.before, &en.after })
            {
                for (auto& c : tc->midi) n += c.notes.size() + c.ctls.size() + 1;
                n += tc->audio.size();
            }
        return (int) jmin ((size_t) 1000000, n);
    }

    Engine& engine;
    std::vector<Entry> entries;
    bool firstPerform = true;
};

Engine::TrackClips Engine::captureClips (Track& t)
{
    TrackClips tc;
    tc.track = &t;
    for (auto* c : t.audioClips) tc.audio.push_back (*c);
    for (auto* c : t.midiClips)  tc.midi.push_back (*c);
    return tc;
}

bool Engine::sameClips (const TrackClips& a, const TrackClips& b)
{
    if (a.audio.size() != b.audio.size() || a.midi.size() != b.midi.size()) return false;
    for (size_t i = 0; i < a.audio.size(); ++i)
    {
        auto& x = a.audio[i]; auto& y = b.audio[i];
        if (x.file != y.file || ! sameValue (x.start, y.start) || ! sameValue (x.offset, y.offset) || ! sameValue (x.length, y.length) || x.data != y.data) return false;
    }
    for (size_t i = 0; i < a.midi.size(); ++i)
    {
        auto& x = a.midi[i]; auto& y = b.midi[i];
        if (x.name != y.name || ! sameValue (x.start, y.start) || ! sameValue (x.length, y.length)
            || x.notes.size() != y.notes.size() || x.ctls.size() != y.ctls.size()) return false;
        for (size_t j = 0; j < x.notes.size(); ++j) if (! sameNote (x.notes[j], y.notes[j])) return false;
        for (size_t j = 0; j < x.ctls.size(); ++j)  if (! sameCtl (x.ctls[j], y.ctls[j])) return false;
    }
    return true;
}

void Engine::restoreClips (const TrackClips& tc)
{
    if (indexOf (tc.track) < 0) return;
    auto& t = *tc.track;
    {
        // reuse the existing clip objects in order so open editors keep pointing at a live clip
        const ScopedLock sl (lock);
        for (size_t i = 0; i < tc.midi.size(); ++i)
        {
            if ((int) i < t.midiClips.size()) *t.midiClips[(int) i] = tc.midi[i];
            else t.midiClips.add (new MidiClip (tc.midi[i]));
        }
        while (t.midiClips.size() > (int) tc.midi.size()) t.midiClips.removeLast();

        for (size_t i = 0; i < tc.audio.size(); ++i)
        {
            if ((int) i < t.audioClips.size()) *t.audioClips[(int) i] = tc.audio[i];
            else t.audioClips.add (new AudioClip (tc.audio[i]));
        }
        while (t.audioClips.size() > (int) tc.audio.size()) t.audioClips.removeLast();
        t.needNotesOff = true;
    }
}

void Engine::beginEdit()
{
    if (editDepth++ > 0) return;
    editBefore.clear();
    for (auto* t : tracks) editBefore.push_back (captureClips (*t));
}

void Engine::endEdit (const String& name)
{
    if (editDepth <= 0) { editDepth = 0; return; }
    if (--editDepth > 0) return;

    std::vector<ClipsAction::Entry> changed;
    for (auto* t : tracks)
    {
        auto after = captureClips (*t);
        TrackClips before;
        before.track = t;
        for (auto& b : editBefore) if (b.track == t) { before = std::move (b); break; }
        if (! sameClips (before, after))
            changed.push_back ({ std::move (before), std::move (after) });
    }
    editBefore.clear();
    if (changed.empty()) return;

    undoManager.beginNewTransaction (name);
    undoManager.perform (new ClipsAction (*this, std::move (changed)), name);
    undoManager.beginNewTransaction();
    sendChangeMessage();
}

bool Engine::undo()
{
    if (editDepth > 0 || ! undoManager.canUndo()) return false;
    undoManager.undo();
    ++editGeneration;
    sendChangeMessage();
    return true;
}

bool Engine::redo()
{
    if (editDepth > 0 || ! undoManager.canRedo()) return false;
    undoManager.redo();
    ++editGeneration;
    sendChangeMessage();
    return true;
}

void Engine::clearUndoHistory()
{
    undoManager.clearUndoHistory();
    editBefore.clear();
    editDepth = 0;
}

//==============================================================================
// When playback starts (or jumps) mid-clip: retrigger notes that should already be sounding, and send the
// latest program / controller / pitch bend / pressure value set before that point.
void Engine::chaseMidi (Track& t, int64 pos, double spb)
{
    struct Last { double at = -1.0; int value = 0; };
    Last cc[128], pc, pb, at;

    for (auto* c : t.midiClips)
    {
        const double clipStartS = c->start * spb;
        if (clipStartS >= (double) pos) continue;

        for (auto& k : c->ctls)
        {
            if (k.start >= c->length) continue;
            const double atS = clipStartS + k.start * spb;
            if (atS >= (double) pos) continue;
            Last* slot = k.type == MidiCtl::ProgramChange ? &pc
                       : k.type == MidiCtl::PitchBend ? &pb
                       : k.type == MidiCtl::ChannelPressure ? &at
                       : &cc[jlimit (0, 127, k.number)];
            if (atS >= slot->at) { slot->at = atS; slot->value = k.value; }
        }

        for (auto& nt : c->notes)
        {
            if (nt.start >= c->length) continue;
            const double on = clipStartS + nt.start * spb;
            const double off = clipStartS + jmin (nt.start + nt.length, c->length) * spb;
            if (on < (double) pos - 0.5 && off > (double) pos + 0.5)
                t.midi.addEvent (MidiMessage::noteOn (1, nt.note, (uint8) jlimit (1, 127, nt.velocity)), 0);
        }
    }

    // controllers go first at sample 0 so a program change lands before the chased notes
    MidiBuffer pre;
    if (pc.at >= 0) pre.addEvent (MidiMessage::programChange (1, pc.value), 0);
    for (int i = 0; i < 128; ++i)
        if (cc[i].at >= 0) pre.addEvent (MidiMessage::controllerEvent (1, i, cc[i].value), 0);
    if (pb.at >= 0) pre.addEvent (MidiMessage::pitchWheel (1, pb.value), 0);
    if (at.at >= 0) pre.addEvent (MidiMessage::channelPressureChange (1, at.value), 0);
    if (! pre.isEmpty())
    {
        pre.addEvents (t.midi, 0, -1, 0);
        t.midi.swapWith (pre);
    }
}

void Engine::previewNote (int trackIndex, int note, int velocity, bool on)
{
    previewTrack = trackIndex;
    auto m = on ? MidiMessage::noteOn (1, note, (uint8) jlimit (1, 127, velocity))
                : MidiMessage::noteOff (1, note);
    m.setTimeStamp (Time::getMillisecondCounterHiRes() * 0.001);
    previewInput.addMessageToQueue (m);
}

double Engine::getProjectEndSeconds() const
{
    double end = 0.0;
    for (auto* t : tracks)
    {
        for (auto* c : t->audioClips) end = jmax (end, c->start + c->length);
        for (auto* c : t->midiClips)  end = jmax (end, beatsToSeconds (c->start + c->length));
    }
    return end;
}

//==============================================================================
Optional<AudioPlayHead::PositionInfo> Engine::getPosition() const
{
    PositionInfo info;
    const double b = bpm.load();
    const double secs = renderPos / sampleRate;
    const double ppq = secs * b / 60.0;
    info.setBpm (b);
    info.setTimeSignature (TimeSignature { 4, 4 });
    info.setTimeInSamples (renderPos);
    info.setTimeInSeconds (secs);
    info.setPpqPosition (ppq);
    info.setPpqPositionOfLastBarStart (std::floor (ppq / 4.0) * 4.0);
    info.setBarCount ((int64) std::floor (ppq / 4.0));
    info.setIsPlaying (renderPlaying);
    info.setIsRecording (recording.load());
    return info;
}

//==============================================================================
void Engine::audioDeviceIOCallbackWithContext (const float* const* inputs, int numIn,
                                               float* const* outputs, int numOut, int numSamples,
                                               const AudioIODeviceCallbackContext&)
{
    for (int ch = 0; ch < numOut; ++ch)
        if (outputs[ch] != nullptr)
            FloatVectorOperations::clear (outputs[ch], numSamples);

    liveMidi.clear();
    previewMidi.clear();
    midiInput.removeNextBlockOfMessages (liveMidi, numSamples);
    previewInput.removeNextBlockOfMessages (previewMidi, numSamples);

    if (offline) return;
    const ScopedTryLock sl (lock);
    if (! sl.isLocked()) return;

    const bool play = playing.load();
    int64 pos = position.load();
    int done = 0;

    while (done < numSamples)
    {
        const int n = jmin (blockSize, numSamples - done);

        // shift MIDI for this chunk (normally there's only one chunk)
        MidiBuffer* live = &liveMidi;
        MidiBuffer* prev = &previewMidi;
        MidiBuffer liveChunk, prevChunk;
        if (n != numSamples)
        {
            for (auto m : liveMidi)
                if (m.samplePosition >= done && m.samplePosition < done + n)
                    liveChunk.addEvent (m.data, m.numBytes, m.samplePosition - done);
            for (auto m : previewMidi)
                if (m.samplePosition >= done && m.samplePosition < done + n)
                    prevChunk.addEvent (m.data, m.numBytes, m.samplePosition - done);
            live = &liveChunk;
            prev = &prevChunk;
        }

        const float* in[64];
        const int inCount = jmin (numIn, 64);
        for (int ch = 0; ch < inCount; ++ch)
            in[ch] = inputs[ch] != nullptr ? inputs[ch] + done : zeros.data();

        auto chan = [&] (int c) -> const float* { return c < inCount ? in[c] : zeros.data(); };

        if (play && recording)
        {
            for (auto* t : tracks)
            {
                if (! t->armed) continue;
                if (t->recWriter != nullptr)
                {
                    const float* ptrs[2];
                    if (t->inputChannel < 0) { ptrs[0] = chan (0); ptrs[1] = chan (1); }
                    else                       { ptrs[0] = chan (t->inputChannel); ptrs[1] = ptrs[0]; }
                    t->recWriter->write (ptrs, n);
                }
                else if (t->type == TrackType::Midi)
                {
                    for (auto m : *live)
                    {
                        if (m.numBytes < 2 || t->recEvents.size() >= t->recEvents.capacity()) continue;
                        t->recEvents.push_back ({ pos + m.samplePosition, m.data[0], m.data[1],
                                                  (uint8) (m.numBytes > 2 ? m.data[2] : 0) });
                    }
                }
            }
        }

        renderTracks (n, pos, play, in, inCount, live, prev, StemSource{}, true);

        if (numOut >= 2)
        {
            if (outputs[0] != nullptr) FloatVectorOperations::copy (outputs[0] + done, master.getReadPointer (0), n);
            if (outputs[1] != nullptr) FloatVectorOperations::copy (outputs[1] + done, master.getReadPointer (1), n);
        }
        else if (numOut == 1 && outputs[0] != nullptr)
        {
            FloatVectorOperations::copyWithMultiply (outputs[0] + done, master.getReadPointer (0), 0.5f, n);
            FloatVectorOperations::addWithMultiply (outputs[0] + done, master.getReadPointer (1), 0.5f, n);
        }

        if (play) pos += n;
        done += n;
    }

    if (play)
        position = pos;
}

void Engine::processChain (std::vector<PluginSlot>& chain, AudioBuffer<float>& buf, int n)
{
    for (auto& slot : chain)
    {
        if (slot.bypassed || slot.instance == nullptr) continue;
        auto* p = slot.instance.get();
        const int need = jlimit (1, buf.getNumChannels(), jmax (p->getTotalNumInputChannels(), p->getTotalNumOutputChannels()));
        for (int ch = 2; ch < need; ++ch) buf.clear (ch, 0, n);   // side inputs get silence
        AudioBuffer<float> view (buf.getArrayOfWritePointers(), need, n);
        emptyMidi.clear();
        p->processBlock (view, emptyMidi);
        if (p->getTotalNumOutputChannels() == 1) buf.copyFrom (1, 0, buf, 0, 0, n);
    }
}

static float peakOf (const float* d, int n)
{
    auto r = FloatVectorOperations::findMinAndMax (d, n);
    return jmax (-r.getStart(), r.getEnd());
}

void Engine::renderTracks (int n, int64 pos, bool play, const float* const* inputs, int numIn,
                           const MidiBuffer* live, const MidiBuffer* preview, const StemSource& stem, bool realtime)
{
    renderPos = pos;
    renderPlaying = play;
    master.clear (0, n);

    const bool singleStem = stem.kind == StemSource::Track || stem.kind == StemSource::SubOut;
    bool anySolo = false;
    for (auto* t : tracks)
    {
        anySolo = anySolo || t->solo;
        for (auto* so : t->subOuts) anySolo = anySolo || so->solo;
    }
    for (auto* b : buses)
        for (int ch = 0; ch < 2; ++ch) b->buf.clear (ch, 0, n);

    // sends a channel's stereo signal to its output (master or a bus) and its sends
    auto busBuf = [&] (int b) -> AudioBuffer<float>* { return isPositiveAndBelow (b, buses.size()) ? &buses[b]->buf : nullptr; };
    auto route = [&] (const float* L, const float* R, float volumeDb, float pan, bool audible, int output,
                      const std::vector<Send>& sends, std::atomic<float>& pkL, std::atomic<float>& pkR, bool isTheStem)
    {
        const float g = Decibels::decibelsToGain (volumeDb, -96.0f);
        const float gl = g * jmin (1.0f, 1.0f - pan), gr = g * jmin (1.0f, 1.0f + pan);
        if (realtime)
        {
            pkL = jmax (pkL.load(), audible ? peakOf (L, n) * gl : 0.0f);
            pkR = jmax (pkR.load(), audible ? peakOf (R, n) * gr : 0.0f);
        }
        if (singleStem)
        {
            if (isTheStem) { master.addFrom (0, 0, L, n, gl); master.addFrom (1, 0, R, n, gr); }
            return;
        }
        if (! audible) return;
        for (auto& sd : sends)
            if (auto* b = busBuf (sd.bus))
            {
                const float sg = Decibels::decibelsToGain (sd.levelDb, -96.0f);
                b->addFrom (0, 0, L, n, sd.pre ? sg : sg * gl);
                b->addFrom (1, 0, R, n, sd.pre ? sg : sg * gr);
            }
        if (auto* b = busBuf (output))
        {
            b->addFrom (0, 0, L, n, gl);
            b->addFrom (1, 0, R, n, gr);
        }
        else if (stem.kind != StemSource::Bus)   // a bus stem only takes what reaches that bus
        {
            master.addFrom (0, 0, L, n, gl);
            master.addFrom (1, 0, R, n, gr);
        }
    };

    const double spb = samplesPerBeat();
    const int prevTrack = previewTrack.load();
    const int64 end = pos + n;
    const bool chase = play && chasePending.exchange (false);

    for (int i = 0; i < tracks.size(); ++i)
    {
        if (singleStem && i != stem.track) continue;
        auto& t = *tracks[i];
        auto& buf = t.scratch;
        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
            buf.clear (ch, 0, n);

        auto& midi = t.midi;
        midi.clear();

        if (t.needNotesOff.exchange (false))
        {
            for (int nn = 0; nn < 128; ++nn)
                if (t.activeNotes[(size_t) nn])
                    midi.addEvent (MidiMessage::noteOff (1, nn), 0);
            midi.addEvent (MidiMessage::controllerEvent (1, 64, 0), 0);
            midi.addEvent (MidiMessage::allNotesOff (1), 0);
            t.activeNotes.reset();
        }

        if (play)
        {
            if (t.type == TrackType::Audio)
            {
                for (auto* c : t.audioClips)
                {
                    if (c->data == nullptr) continue;
                    const int64 cs = (int64) std::llround (c->start * sampleRate);
                    const int64 cl = (int64) std::llround (c->length * sampleRate);
                    const int64 co = (int64) std::llround (c->offset * sampleRate);
                    const int64 s0 = jmax (pos, cs), s1 = jmin (end, cs + cl);
                    if (s1 <= s0) continue;

                    int64 src = co + (s0 - cs);
                    int count = (int) (s1 - s0);
                    const int avail = c->data->getNumSamples();
                    if (src >= avail) continue;
                    count = (int) jmin ((int64) count, avail - src);
                    const int dst = (int) (s0 - pos);
                    const int srcCh = c->data->getNumChannels();
                    for (int ch = 0; ch < 2; ++ch)
                        buf.addFrom (ch, dst, *c->data, jmin (ch, srcCh - 1), (int) src, count);
                }
            }
            else
            {
                if (chase)
                    chaseMidi (t, pos, spb);

                // offs first so a re-triggered note at the same sample works
                for (int pass = 0; pass < 2; ++pass)
                {
                    for (auto* c : t.midiClips)
                    {
                        const double clipStartS = c->start * spb;
                        const double clipEndS = (c->start + c->length) * spb;
                        if (clipEndS < pos || clipStartS >= end + 1) continue;

                        // program changes / CCs go out with the note-ons, before them at the same sample
                        if (pass == 1)
                            for (auto& k : c->ctls)
                            {
                                if (k.start >= c->length) continue;
                                const int64 at = (int64) std::llround (clipStartS + k.start * spb);
                                if (at >= pos && at < end)
                                    midi.addEvent (k.toMessage (1), (int) (at - pos));
                            }

                        for (auto& nt : c->notes)
                        {
                            if (nt.start >= c->length) continue;
                            if (pass == 1)
                            {
                                const int64 on = (int64) std::llround (clipStartS + nt.start * spb);
                                if (on >= pos && on < end)
                                    midi.addEvent (MidiMessage::noteOn (1, nt.note, (uint8) jlimit (1, 127, nt.velocity)), (int) (on - pos));
                            }
                            else
                            {
                                const double offBeat = jmin (nt.start + nt.length, c->length);
                                int64 off = (int64) std::llround (clipStartS + offBeat * spb);
                                if (off >= pos && off < end)
                                    midi.addEvent (MidiMessage::noteOff (1, nt.note), (int) (off - pos));
                            }
                        }
                    }
                }
            }
        }

        if (realtime && t.armed)
        {
            if (t.type == TrackType::Audio && t.monitor && inputs != nullptr && numIn > 0)
            {
                if (t.inputChannel < 0)
                {
                    buf.addFrom (0, 0, inputs[0], n);
                    buf.addFrom (1, 0, numIn > 1 ? inputs[1] : inputs[0], n);
                }
                else if (t.inputChannel < numIn)
                {
                    buf.addFrom (0, 0, inputs[t.inputChannel], n);
                    buf.addFrom (1, 0, inputs[t.inputChannel], n);
                }
            }
            else if (t.type == TrackType::Midi && live != nullptr)
                midi.addEvents (*live, 0, n, 0);
        }

        if (realtime && preview != nullptr && i == prevTrack)
            midi.addEvents (*preview, 0, n, 0);

        for (auto m : midi)
        {
            auto msg = m.getMessage();
            if (msg.isNoteOn())       t.activeNotes.set ((size_t) msg.getNoteNumber());
            else if (msg.isNoteOff()) t.activeNotes.reset ((size_t) msg.getNoteNumber());
        }

        // instrument + FX
        for (size_t si = 0; si < t.plugins.size(); ++si)
        {
            auto& slot = t.plugins[si];
            if (slot.bypassed || slot.instance == nullptr) continue;
            auto* p = slot.instance.get();
            // after a multi-out instrument, FX run on a copy of the main pair so the extra outputs stay intact
            const bool isolate = si > 0 && ! t.subOuts.isEmpty();
            auto& target = isolate ? t.fxScratch : buf;
            if (isolate)
                for (int ch = 0; ch < target.getNumChannels(); ++ch)
                {
                    if (ch < 2) target.copyFrom (ch, 0, buf, ch, 0, n);
                    else        target.clear (ch, 0, n);
                }
            const int need = jlimit (1, target.getNumChannels(),
                                     jmax (p->getTotalNumInputChannels(), p->getTotalNumOutputChannels()));
            if (! isolate)
                for (int ch = 2; ch < need; ++ch)
                    target.clear (ch, 0, n);

            AudioBuffer<float> view (target.getArrayOfWritePointers(), need, n);
            p->processBlock (view, midi);

            if (p->getTotalNumOutputChannels() == 1)
                target.copyFrom (1, 0, target, 0, 0, n);
            if (isolate)
            {
                buf.copyFrom (0, 0, target, 0, 0, n);
                buf.copyFrom (1, 0, target, 1, 0, n);
            }
        }

        const bool trackAudible = singleStem || (! t.mute && (! anySolo || t.solo));
        route (buf.getReadPointer (0), buf.getReadPointer (1), t.volumeDb, t.pan, trackAudible, t.output, t.sends,
               t.peakL, t.peakR, stem.kind == StemSource::Track && stem.track == i);

        // the instrument's extra outputs
        for (int si = 0; si < t.subOuts.size(); ++si)
        {
            auto& so = *t.subOuts[si];
            auto& sb = so.buf;
            const int src = so.firstChannel;
            if (src >= buf.getNumChannels()) continue;
            const int srcR = (so.numChannels > 1 && src + 1 < buf.getNumChannels()) ? src + 1 : src;
            sb.copyFrom (0, 0, buf, src, 0, n);
            sb.copyFrom (1, 0, buf, srcR, 0, n);
            for (int ch = 2; ch < sb.getNumChannels(); ++ch) sb.clear (ch, 0, n);
            processChain (so.fx, sb, n);
            const bool aud = singleStem || (! t.mute && ! so.mute && (! anySolo || t.solo || so.solo));
            route (sb.getReadPointer (0), sb.getReadPointer (1), so.volumeDb, so.pan, aud, so.output, so.sends,
                   so.peakL, so.peakR, stem.kind == StemSource::SubOut && stem.track == i && stem.sub == si);
        }
    }

    // buses into the master
    if (! singleStem)
        for (int bi = 0; bi < buses.size(); ++bi)
        {
            auto& b = *buses[bi];
            processChain (b.fx, b.buf, n);
            const float g = Decibels::decibelsToGain (b.volumeDb, -96.0f);
            const float gl = g * jmin (1.0f, 1.0f - b.pan), gr = g * jmin (1.0f, 1.0f + b.pan);
            if (realtime)
            {
                b.peakL = jmax (b.peakL.load(), b.mute ? 0.0f : b.buf.getMagnitude (0, 0, n) * gl);
                b.peakR = jmax (b.peakR.load(), b.mute ? 0.0f : b.buf.getMagnitude (1, 0, n) * gr);
            }
            if (b.mute || (stem.kind == StemSource::Bus && bi != stem.bus)) continue;
            master.addFrom (0, 0, b.buf, 0, 0, n, gl);
            master.addFrom (1, 0, b.buf, 1, 0, n, gr);
        }

    // master FX and fader: the full mix only (stems are each channel's own output)
    if (stem.kind == StemSource::Mix)
    {
        processChain (masterFx, master, n);
        master.applyGain (0, 0, n, Decibels::decibelsToGain (masterGainDb.load(), -96.0f));
        master.applyGain (1, 0, n, Decibels::decibelsToGain (masterGainDb.load(), -96.0f));
    }

    // metronome
    if (realtime && play && metronomeOn)
    {
        const int clickLen = (int) (sampleRate * 0.03);
        auto writeClick = [&] (int from)
        {
            for (int s = from; s < n && clickRemaining > 0; ++s, --clickRemaining)
            {
                const float env = (float) clickRemaining / (float) clickLen;
                const float v = 0.35f * env * (float) std::sin (clickPhase);
                clickPhase += MathConstants<double>::twoPi * clickFreq / sampleRate;
                master.addSample (0, s, v);
                master.addSample (1, s, v);
            }
        };
        writeClick (0);
        for (int64 b = (int64) std::ceil (pos / spb); (double) b * spb < (double) end; ++b)
        {
            const int off = (int) (std::llround ((double) b * spb) - pos);
            if (off < 0 || off >= n) continue;
            clickRemaining = clickLen;
            clickPhase = 0.0;
            clickFreq = (b % 4 == 0) ? 1600.0f : 1000.0f;
            writeClick (off);
        }
    }
    else
    {
        clickRemaining = 0;
    }

    if (realtime)
    {
        masterPeakL = jmax (masterPeakL.load(), master.getMagnitude (0, 0, n));
        masterPeakR = jmax (masterPeakR.load(), master.getMagnitude (1, 0, n));
    }
}

//==============================================================================
bool Engine::render (const std::vector<RenderTarget>& targets, int onlyTrack, int mp3QualityIndex,
                     const File& lameExe, std::function<bool (double)> progress, String& error,
                     double startSeconds, double endSeconds)
{
    StemSource what;
    if (onlyTrack >= 0) { what.kind = StemSource::Track; what.track = onlyTrack; }
    return render (targets, what, mp3QualityIndex, lameExe, std::move (progress), error, startSeconds, endSeconds);
}

bool Engine::render (const std::vector<RenderTarget>& targets, const StemSource& what, int mp3QualityIndex,
                     const File& lameExe, std::function<bool (double)> progress, String& error,
                     double startSeconds, double endSeconds)
{
    std::vector<std::unique_ptr<AudioFormatWriter>> writers;

    for (auto& target : targets)
    {
        target.file.deleteFile();
        auto stream = target.file.createOutputStream();
        if (stream == nullptr)
        {
            error = "Can't write to " + target.file.getFullPathName();
            return false;
        }

        AudioFormatWriter* w = nullptr;
        if (target.mp3)
        {
            if (! lameExe.existsAsFile())
            {
                error = "MP3 export needs the 'lame' encoder. Install it (e.g. sudo apt install lame / brew install lame) "
                        "or set its location under Options > Set LAME encoder path.";
                return false;
            }
            LAMEEncoderAudioFormat fmt (lameExe);
            w = fmt.createWriterFor (stream.get(), sampleRate, target.mono ? 1 : 2, 16, {}, mp3QualityIndex);
        }
        else
        {
            WavAudioFormat fmt;
            w = fmt.createWriterFor (stream.get(), sampleRate, target.mono ? 1 : 2, 24, {}, 0);
        }

        if (w == nullptr)
        {
            error = "Couldn't create writer for " + target.file.getFileName();
            return false;
        }
        stream.release();
        writers.emplace_back (w);
    }

    bool cancelled = false;
    AudioBuffer<float> monoBuf (1, maxBlock);
    {
        offline = true;
        const ScopedLock sl (lock);

        forEachPlugin ([] (AudioPluginInstance& p) { p.setNonRealtime (true); p.reset(); });
        for (auto* t : tracks) t->needNotesOff = true;
        chasePending = true;   // an export that starts mid-song still gets held notes / current programs

        const int64 total = endSeconds > 0.0 ? (int64) (endSeconds * sampleRate)
                                             : (int64) ((getProjectEndSeconds() + 2.0) * sampleRate);
        const int64 first = jmax ((int64) 0, (int64) (startSeconds * sampleRate));
        int64 pos = first;
        while (pos < total)
        {
            const int n = (int) jmin ((int64) blockSize, total - pos);
            renderTracks (n, pos, true, nullptr, 0, nullptr, nullptr, what, false);
            for (size_t wi = 0; wi < writers.size(); ++wi)
            {
                if (targets[wi].mono)
                {
                    monoBuf.copyFrom (0, 0, master, 0, 0, n);
                    monoBuf.addFrom (0, 0, master, 1, 0, n);
                    monoBuf.applyGain (0, 0, n, 0.5f);
                    writers[wi]->writeFromAudioSampleBuffer (monoBuf, 0, n);
                }
                else
                {
                    AudioBuffer<float> stereoView (master.getArrayOfWritePointers(), 2, n);
                    writers[wi]->writeFromAudioSampleBuffer (stereoView, 0, n);
                }
            }
            pos += n;

            if (progress && ! progress ((double) (pos - first) / (double) jmax ((int64) 1, total - first)))
            {
                cancelled = true;
                break;
            }
        }

        forEachPlugin ([] (AudioPluginInstance& p) { p.setNonRealtime (false); p.reset(); });
        for (auto* t : tracks) t->needNotesOff = true;
        offline = false;
    }

    writers.clear(); // closes files (and runs lame for MP3)

    if (cancelled)
    {
        for (auto& t : targets) t.file.deleteFile();
        error = "Export cancelled";
        return false;
    }
    return true;
}

//==============================================================================
static void saveChain (XmlElement& parent, const std::vector<PluginSlot>& chain)
{
    for (auto& slot : chain)
    {
        if (slot.instance == nullptr) continue;
        auto* pe = parent.createNewChildElement ("Plugin");
        pe->setAttribute ("bypass", slot.bypassed);
        pe->addChildElement (slot.desc.createXml().release());
        MemoryBlock mb;
        slot.instance->getStateInformation (mb);
        pe->createNewChildElement ("State")->addTextElement (mb.toBase64Encoding());
    }
}

static void saveSends (XmlElement& parent, const std::vector<Send>& sends)
{
    for (auto& sd : sends)
    {
        auto* e = parent.createNewChildElement ("Send");
        e->setAttribute ("bus", sd.bus);
        e->setAttribute ("level", (double) sd.levelDb);
        e->setAttribute ("pre", sd.pre);
    }
}

static std::vector<Send> loadSends (const XmlElement& parent)
{
    std::vector<Send> out;
    for (auto* e : parent.getChildWithTagNameIterator ("Send"))
        out.push_back ({ e->getIntAttribute ("bus"), (float) e->getDoubleAttribute ("level"), e->getBoolAttribute ("pre") });
    return out;
}

std::unique_ptr<XmlElement> Engine::saveProject() const
{
    auto xml = std::make_unique<XmlElement> ("ShedProject");
    xml->setAttribute ("version", 1);
    xml->setAttribute ("bpm", bpm.load());
    xml->setAttribute ("master", (double) masterGainDb.load());
    xml->setAttribute ("metronome", metronomeOn.load());

    for (auto* t : tracks)
    {
        auto* te = xml->createNewChildElement ("Track");
        te->setAttribute ("name", t->name);
        te->setAttribute ("type", t->type == TrackType::Audio ? "audio" : "midi");
        te->setAttribute ("colour", t->colour.toString());
        te->setAttribute ("volume", (double) t->volumeDb);
        te->setAttribute ("pan", (double) t->pan);
        te->setAttribute ("mute", t->mute);
        te->setAttribute ("solo", t->solo);
        te->setAttribute ("monitor", t->monitor);
        te->setAttribute ("input", t->inputChannel);
        te->setAttribute ("liveOut", t->liveOut);
        te->setAttribute ("midiCh", t->midiChannel);
        te->setAttribute ("liveMidiDev", t->liveMidiDevice);

        te->setAttribute ("output", t->output);
        te->setAttribute ("subOutsOpen", t->subOutsOpen);
        saveChain (*te, t->plugins);
        saveSends (*te, t->sends);
        for (auto* so : t->subOuts)
        {
            auto* se = te->createNewChildElement ("SubOut");
            se->setAttribute ("name", so->name);
            se->setAttribute ("volume", (double) so->volumeDb);
            se->setAttribute ("pan", (double) so->pan);
            se->setAttribute ("mute", so->mute);
            se->setAttribute ("solo", so->solo);
            se->setAttribute ("output", so->output);
            saveSends (*se, so->sends);
            saveChain (*se, so->fx);
        }

        for (auto* c : t->audioClips)
        {
            auto* ce = te->createNewChildElement ("AudioClip");
            ce->setAttribute ("file", c->file.getFullPathName());
            ce->setAttribute ("start", c->start);
            ce->setAttribute ("offset", c->offset);
            ce->setAttribute ("length", c->length);
        }

        for (auto* c : t->midiClips)
        {
            auto* ce = te->createNewChildElement ("MidiClip");
            ce->setAttribute ("name", c->name);
            ce->setAttribute ("start", c->start);
            ce->setAttribute ("length", c->length);
            for (auto& n : c->notes)
            {
                auto* ne = ce->createNewChildElement ("N");
                ne->setAttribute ("n", n.note);
                ne->setAttribute ("v", n.velocity);
                ne->setAttribute ("s", n.start);
                ne->setAttribute ("l", n.length);
            }
            for (auto& k : c->ctls)
            {
                auto* ke = ce->createNewChildElement ("C");
                ke->setAttribute ("t", k.type);
                ke->setAttribute ("n", k.number);
                ke->setAttribute ("v", k.value);
                ke->setAttribute ("s", k.start);
            }
        }
    }
    for (auto* b : buses)
    {
        auto* be = xml->createNewChildElement ("Bus");
        be->setAttribute ("name", b->name);
        be->setAttribute ("volume", (double) b->volumeDb);
        be->setAttribute ("pan", (double) b->pan);
        be->setAttribute ("mute", b->mute);
        saveChain (*be, b->fx);
    }
    if (! masterFx.empty())
        saveChain (*xml->createNewChildElement ("MasterFX"), masterFx);
    for (auto& r : regions)
        xml->addChildElement (songmap::regionToXml (r).release());
    return xml;
}

bool Engine::loadProject (const XmlElement& xml, StringArray& problems)
{
    if (! xml.hasTagName ("ShedProject"))
    {
        problems.add ("Not a Shed project");
        return false;
    }

    clearProject();   // also clears the undo history
    setBpm (xml.getDoubleAttribute ("bpm", 120.0));
    masterGainDb = (float) xml.getDoubleAttribute ("master", 0.0);
    metronomeOn = xml.getBoolAttribute ("metronome", false);

    // plugins of an FX chain: add = how to add one; returns it (or null)
    auto loadChain = [&] (const XmlElement& parent, const String& owner,
                          std::function<AudioPluginInstance* (const PluginDescription&, String&)> add,
                          std::vector<PluginSlot>& chain)
    {
        for (auto* pe : parent.getChildWithTagNameIterator ("Plugin"))
        {
            PluginDescription desc;
            auto* de = pe->getChildByName ("PLUGIN");
            if (de == nullptr || ! desc.loadFromXml (*de)) continue;
            String err;
            auto* inst = add (desc, err);
            if (inst == nullptr) { problems.add (owner + ": " + desc.name + " (" + err + ")"); continue; }
            const ScopedLock sl (lock);
            if (auto* se = pe->getChildByName ("State"))
            {
                MemoryBlock mb;
                if (mb.fromBase64Encoding (se->getAllSubText()))
                    inst->setStateInformation (mb.getData(), (int) mb.getSize());
            }
            chain.back().bypassed = pe->getBoolAttribute ("bypass");
        }
    };

    for (auto* be : xml.getChildWithTagNameIterator ("Bus"))
    {
        auto* b = addBus (be->getStringAttribute ("name"));
        b->volumeDb = (float) be->getDoubleAttribute ("volume");
        b->pan = (float) be->getDoubleAttribute ("pan");
        b->mute = be->getBoolAttribute ("mute");
        loadChain (*be, b->name, [this, b] (auto& d, auto& e) { return addChainPlugin (b->fx, b->buf, d, e); }, b->fx);
    }
    if (auto* me = xml.getChildByName ("MasterFX"))
        loadChain (*me, "Master", [this] (auto& d, auto& e) { return addChainPlugin (masterFx, master, d, e); }, masterFx);

    for (auto* te : xml.getChildWithTagNameIterator ("Track"))
    {
        const auto type = te->getStringAttribute ("type") == "midi" ? TrackType::Midi : TrackType::Audio;
        auto* t = addTrack (type, te->getStringAttribute ("name"));
        {
            const ScopedLock sl (lock);
            t->colour = Colour::fromString (te->getStringAttribute ("colour", t->colour.toString()));
            t->volumeDb = (float) te->getDoubleAttribute ("volume", 0.0);
            t->pan = (float) te->getDoubleAttribute ("pan", 0.0);
            t->mute = te->getBoolAttribute ("mute");
            t->solo = te->getBoolAttribute ("solo");
            t->monitor = te->getBoolAttribute ("monitor");
            t->inputChannel = te->getIntAttribute ("input", -1);
            t->liveOut = te->getStringAttribute ("liveOut");
            t->midiChannel = juce::jlimit (1, 16, te->getIntAttribute ("midiCh", 1));
            t->liveMidiDevice = te->getStringAttribute ("liveMidiDev");
            t->output = te->getIntAttribute ("output", -1);
            t->subOutsOpen = te->getBoolAttribute ("subOutsOpen", true);
            t->sends = loadSends (*te);
        }

        loadChain (*te, t->name, [this, t] (auto& d, auto& e) { return addPlugin (*t, d, e); }, t->plugins);

        // multi-out: turn the outputs back on (after the plugin state, which can decide what it offers), then
        // put each saved sub-output's settings back, matched by name where possible
        if (te->getChildByName ("SubOut") != nullptr)
        {
            String err;
            if (! enableMultiOut (*t, err))
                problems.add (t->name + ": couldn't restore multiple outputs (" + err + ")");
            int idx = 0;
            for (auto* se : te->getChildWithTagNameIterator ("SubOut"))
            {
                SubOut* so = nullptr;
                for (auto* cand : t->subOuts) if (cand->name == se->getStringAttribute ("name")) { so = cand; break; }
                if (so == nullptr && idx < t->subOuts.size()) so = t->subOuts[idx];
                ++idx;
                if (so == nullptr) continue;
                {
                    const ScopedLock sl (lock);
                    so->volumeDb = (float) se->getDoubleAttribute ("volume");
                    so->pan = (float) se->getDoubleAttribute ("pan");
                    so->mute = se->getBoolAttribute ("mute");
                    so->solo = se->getBoolAttribute ("solo");
                    so->output = se->getIntAttribute ("output", -1);
                    so->sends = loadSends (*se);
                }
                loadChain (*se, t->name + " / " + so->name,
                           [this, so] (auto& d, auto& e) { return addChainPlugin (so->fx, so->buf, d, e); }, so->fx);
            }
        }

        for (auto* ce : te->getChildWithTagNameIterator ("AudioClip"))
        {
            String err;
            File f (ce->getStringAttribute ("file"));
            if (auto* c = addAudioClip (*t, f, ce->getDoubleAttribute ("start"), err))
            {
                const ScopedLock sl (lock);
                c->offset = jlimit (0.0, c->sourceLength, ce->getDoubleAttribute ("offset"));
                c->length = jlimit (0.0, c->sourceLength - c->offset, ce->getDoubleAttribute ("length", c->sourceLength));
            }
            else
                problems.add (err);
        }

        for (auto* ce : te->getChildWithTagNameIterator ("MidiClip"))
        {
            auto* c = addMidiClip (*t, ce->getDoubleAttribute ("start"), ce->getDoubleAttribute ("length", 16.0));
            const ScopedLock sl (lock);
            c->name = ce->getStringAttribute ("name", "MIDI");
            for (auto* ne : ce->getChildWithTagNameIterator ("N"))
                c->notes.push_back ({ ne->getIntAttribute ("n", 60), ne->getIntAttribute ("v", 100),
                                      ne->getDoubleAttribute ("s"), ne->getDoubleAttribute ("l", 1.0) });
            for (auto* ke : ce->getChildWithTagNameIterator ("C"))
                c->ctls.push_back ({ ke->getIntAttribute ("t"), ke->getIntAttribute ("n"), ke->getIntAttribute ("v"), ke->getDoubleAttribute ("s") });
        }
    }

    for (auto* re : xml.getChildWithTagNameIterator ("Region"))
        regions.push_back (songmap::regionFromXml (*re));

    sendChangeMessage();
    return true;
}
