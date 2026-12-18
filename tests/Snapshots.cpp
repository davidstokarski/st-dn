// Editor snapshots: StDnPluginTests --snapshot <dir> renders the editor in its important states as PNGs (2x).
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ui/Strip.h"
#include "Signals.h"
#include <st_shell/testing/st_test_app.h>

using namespace stdn;

namespace
{
void setParam (StDnProcessor& p, const juce::String& id, float plain)
{
    auto& prm = p.param (id);
    prm.setValueNotifyingHost (prm.convertTo0to1 (plain));
}

/** Streams the test DI (looped) with EMI, block by block. */
struct Feed
{
    signals::Buffer di = signals::mix (signals::guitar (48000.0, 2), signals::noise (signals::Noise::emi, 48000.0, 8.0, -58.0f, 2));
    int pos = 0;
    void operator() (StDnProcessor& p, int samples)
    {
        juce::MidiBuffer midi;
        for (; samples > 0; samples -= 400)
        {
            signals::Buffer b (2, 400);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 400; ++i) b.setSample (c, i, di.getSample (c, (pos + i) % di.getNumSamples()));
            pos = (pos + 400) % di.getNumSamples();
            p.processBlock (b, midi);
        }
    }
};

struct Job { juce::String name; double stopAt; float scale = 1.0f; std::function<void (StDnProcessor&)> setup; bool strip = false, multiView = false; };

struct Snapshotter : juce::Timer
{
    StDnProcessor proc;
    Feed feed;
    juce::File dir;
    std::vector<Job> jobs;
    size_t index = 0;
    int ticks = 0;
    std::unique_ptr<juce::Component> view;

    void timerCallback() override
    {
        constexpr int liveTicks = 70;
        if (view == nullptr)
        {
            if (index >= jobs.size()) { stopTimer(); juce::JUCEApplicationBase::quit(); return; }
            const auto& job = jobs[index];
            proc.presets.loadPreset (0);
            setParam (proc, ids::bypass, 0.0f);
            setParam (proc, ids::delta, 0.0f);
            if (job.setup) job.setup (proc);
            // end at `stopAt` seconds into the DI (second pass: the profile is learned), the last ticks live
            feed.pos = 0;
            feed (proc, (int) ((8.0 + job.stopAt) * 48000.0) - liveTicks * 800);
            if (job.strip)
            {
                view = proc.createStripView();
                view->setSize (proc.getStripWidth (110), 110);
            }
            else
            {
                view.reset (proc.createEditor());
                view->setSize (juce::roundToInt (StDnEditor::designWidth * job.scale), juce::roundToInt (StDnEditor::designHeight * job.scale));
                if (job.multiView) dynamic_cast<StDnEditor*> (view.get())->openMultiView();
            }
            ticks = 0;
        }
        feed (proc, 800);
        if (++ticks < liveTicks) return;
        const auto file = dir.getChildFile (jobs[index].name + ".png");
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat().writeImageToStream (view->createComponentSnapshot (view->getLocalBounds(), true, 2.0f), out);
        std::cout << "wrote " << file.getFullPathName() << "\n";
        view.reset();
        ++index;
    }
};

juce::File snapshotDir;

struct SnapshotApp : juce::JUCEApplicationBase
{
    std::unique_ptr<Snapshotter> snap;
    const juce::String getApplicationName() override { return "StDnSnapshots"; }
    const juce::String getApplicationVersion() override { return "1"; }
    bool moreThanOneInstanceAllowed() override { return true; }
    void anotherInstanceStarted (const juce::String&) override {}
    void suspended() override {}
    void resumed() override {}
    void systemRequestedQuit() override { quit(); }
    void unhandledException (const std::exception*, const juce::String&, int) override {}
    void shutdown() override { snap.reset(); }

    void initialise (const juce::String&) override
    {
        snapshotDir.createDirectory();
        snap = std::make_unique<Snapshotter>();
        snap->dir = snapshotDir;
        snap->proc.setPlayConfigDetails (2, 2, 48000.0, 512);
        snap->proc.prepareToPlay (48000.0, 512);
        snap->jobs = {
            { "01_playing", 6.2, 1.0f, {} },
            { "02_pause", 5.35, 1.0f, {} },
            { "03_chugs", 2.5, 1.0f, [] (StDnProcessor& p) { setParam (p, ids::strength, 100.0f); } },
            { "04_threshold_low", 4.0, 1.0f, [] (StDnProcessor& p) { setParam (p, ids::threshold, -70.0f); } },
            { "05_bypass", 4.0, 1.0f, [] (StDnProcessor& p) { setParam (p, ids::bypass, 1.0f); } },
            { "06_delta_small", 5.9, 0.75f, [] (StDnProcessor& p) { setParam (p, ids::delta, 1.0f); } },
            { "07_multiview", 3.0, 1.0f, {}, false, true },
            { "08_strip", 3.0, 1.0f, {}, true },
        };
        snap->startTimerHz (60);
    }
};

juce::JUCEApplicationBase* createSnapshotApp() { return new SnapshotApp(); }
}

int runSnapshots (int argc, char** argv);
int runSnapshots (int argc, char** argv)
{
    juce::StringArray args (argv + 1, argc - 1);
    snapshotDir = juce::File::getCurrentWorkingDirectory().getChildFile (args[args.indexOf ("--snapshot") + 1]);
    juce::JUCEApplicationBase::createInstance = &createSnapshotApp;
    return st::runTestApp (argc, argv);
}
