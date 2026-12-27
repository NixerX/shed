// Based on the out-of-process scanner in JUCE's AudioPluginHost (extras/AudioPluginHost), GPLv3.
#include "PluginScanner.h"
#include <condition_variable>
#include <mutex>
#include <queue>

using namespace juce;

namespace pluginscan
{

//==============================================================================
// The worker side: receives "format name + file/identifier", loads it, replies with the descriptions as XML.
class Worker final : private ChildProcessWorker,
                     private AsyncUpdater
{
public:
    Worker() { formatManager.addDefaultFormats(); }

    using ChildProcessWorker::initialiseFromCommandLine;

private:
    void handleMessageFromCoordinator (const MemoryBlock& mb) override
    {
        if (mb.isEmpty()) return;
        const std::lock_guard<std::mutex> l (mutex);
        // most formats can be scanned right here; ones that need the message thread are queued for it
        if (const auto results = doScan (mb); ! results.isEmpty())
            sendResults (results);
        else
        {
            pending.emplace (mb);
            triggerAsyncUpdate();
        }
    }

    void handleConnectionLost() override { JUCEApplicationBase::quit(); }

    void handleAsyncUpdate() override
    {
        for (;;)
        {
            const std::lock_guard<std::mutex> l (mutex);
            if (pending.empty()) return;
            sendResults (doScan (pending.front()));
            pending.pop();
        }
    }

    OwnedArray<PluginDescription> doScan (const MemoryBlock& block)
    {
        MemoryInputStream stream { block, false };
        const auto formatName = stream.readString();
        const auto identifier = stream.readString();

        PluginDescription pd;
        pd.fileOrIdentifier = identifier;
        pd.uniqueId = pd.deprecatedUid = 0;

        AudioPluginFormat* format = nullptr;
        for (auto* f : formatManager.getFormats())
            if (f->getName() == formatName) format = f;

        OwnedArray<PluginDescription> results;
        if (format != nullptr
            && (MessageManager::getInstance()->isThisTheMessageThread() || format->requiresUnblockedMessageThreadDuringCreation (pd)))
            format->findAllTypesForFile (results, identifier);
        return results;
    }

    void sendResults (const OwnedArray<PluginDescription>& results)
    {
        XmlElement xml ("LIST");
        for (auto* d : results) xml.addChildElement (d->createXml().release());
        const auto str = xml.toString();
        sendMessageToCoordinator ({ str.toRawUTF8(), str.getNumBytesAsUTF8() });
    }

    AudioPluginFormatManager formatManager;
    std::mutex mutex;
    std::queue<MemoryBlock> pending;
};

static std::unique_ptr<Worker> worker;

bool startWorkerIfRequested (const String& commandLine)
{
    auto w = std::make_unique<Worker>();
    if (! w->initialiseFromCommandLine (commandLine, workerUID, 0))
        return false;
    worker = std::move (w);
    return true;
}

void shutdownWorker() { worker.reset(); }

//==============================================================================
// Shed's side: launches the worker and waits for its answer for each plugin file.
class Coordinator final : private ChildProcessCoordinator
{
public:
    Coordinator() { ok = launchWorkerProcess (File::getSpecialLocation (File::currentExecutableFile), workerUID, 0, 0); }

    enum class State { timeout, gotResult, connectionLost };
    struct Response { State state; std::unique_ptr<XmlElement> xml; };

    bool isRunning() const { return ok; }

    Response getResponse()
    {
        std::unique_lock<std::mutex> l { mutex };
        if (! condvar.wait_for (l, std::chrono::milliseconds { 50 }, [&] { return gotResult || connectionLost; }))
            return { State::timeout, nullptr };
        const auto state = connectionLost ? State::connectionLost : State::gotResult;
        connectionLost = gotResult = false;
        return { state, std::move (result) };
    }

    using ChildProcessCoordinator::sendMessageToWorker;

private:
    void handleMessageFromWorker (const MemoryBlock& mb) override
    {
        const std::lock_guard<std::mutex> l { mutex };
        result = parseXML (mb.toString());
        gotResult = true;
        condvar.notify_one();
    }

    void handleConnectionLost() override
    {
        const std::lock_guard<std::mutex> l { mutex };
        connectionLost = true;
        condvar.notify_one();
    }

    std::mutex mutex;
    std::condition_variable condvar;
    std::unique_ptr<XmlElement> result;
    bool connectionLost = false, gotResult = false, ok = false;
};

class OutOfProcessScanner final : public KnownPluginList::CustomScanner
{
public:
    bool findPluginTypesFor (AudioPluginFormat& format, OwnedArray<PluginDescription>& result,
                             const String& fileOrIdentifier) override
    {
        if (coordinator == nullptr)
            coordinator = std::make_unique<Coordinator>();

        if (! coordinator->isRunning())
        {
            // couldn't start a worker (shouldn't happen): fall back to scanning here
            coordinator = nullptr;
            format.findAllTypesForFile (result, fileOrIdentifier);
            return true;
        }

        MemoryBlock block;
        {
            MemoryOutputStream stream { block, false };
            stream.writeString (format.getName());
            stream.writeString (fileOrIdentifier);
        }
        if (! coordinator->sendMessageToWorker (block)) { coordinator = nullptr; return false; }

        for (;;)
        {
            if (shouldExit()) return true;
            auto response = coordinator->getResponse();
            if (response.state == Coordinator::State::timeout) continue;

            if (response.xml != nullptr)
                for (auto* item : response.xml->getChildIterator())
                {
                    auto d = std::make_unique<PluginDescription>();
                    if (d->loadFromXml (*item)) result.add (std::move (d));
                }

            if (response.state == Coordinator::State::gotResult) return true;
            coordinator = nullptr;   // the plugin crashed the worker: start a fresh one for the next file
            return false;
        }
    }

    void scanFinished() override { coordinator = nullptr; }

private:
    std::unique_ptr<Coordinator> coordinator;
};

std::unique_ptr<KnownPluginList::CustomScanner> createOutOfProcessScanner()
{
    return std::make_unique<OutOfProcessScanner>();
}

}
