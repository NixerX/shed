#pragma once
#include <JuceHeader.h>

// Out-of-process plugin scanning.
//
// Shed re-launches its own executable as a worker process to load each plugin while scanning, so a plugin that
// crashes (or insists on its own UI thread, like Kontakt) takes down the worker instead of Shed. The worker uses its
// own message thread, which is what plugins that start a UI framework while loading expect.
namespace pluginscan
{
    constexpr const char* workerUID = "shedpluginscanner";

    // Call first thing in JUCEApplication::initialise(). Returns true if this process was launched as a scanner
    // worker; the app should then do nothing else (no windows). The worker quits when Shed goes away.
    bool startWorkerIfRequested (const juce::String& commandLine);
    void shutdownWorker();

    // A KnownPluginList scanner that does the loading in the worker process.
    std::unique_ptr<juce::KnownPluginList::CustomScanner> createOutOfProcessScanner();
}
