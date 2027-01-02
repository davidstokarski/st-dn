// Editor snapshots: StDnPluginTests --snapshot <dir> renders the editor in its important states as PNGs (2x).
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ui/Strip.h"
#include "Signals.h"
#include <st_shell/testing/st_gestures.h>
#include <st_shell/testing/st_test_app.h>

using namespace stdn;

namespace
{
void setParam (StDnProcessor& p, const juce::String& id, float plain)
{
    auto& prm = p.param (id);
    prm.setValueNotifyingHost (prm.convertTo0to1 (plain));
}

st::HeaderBar* findHeader (juce::Component& c)
{
    if (auto* h = dynamic_cast<st::HeaderBar*> (&c)) return h;
    for (auto* child : c.getChildren()) if (auto* h = findHeader (*child)) return h;
    return nullptr;
}

/** Streams the test DI (looped) with EMI, block by block. */
struct Feed
{
    signals::Buffer di = signals::mix (signals::guitar (48000.0, 2), signals::noise (signals::Noise::emi, 48000.0, 8.0, -58.0f, 2));
    int pos = 0;
    bool silent = false;
    void operator() (StDnProcessor& p, int samples)
    {
        juce::MidiBuffer midi;
        for (; samples > 0; samples -= 400)
        {
            signals::Buffer b (2, 400);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 400; ++i) b.setSample (c, i, silent ? 0.0f : di.getSample (c, (pos + i) % di.getNumSamples()));
            pos = (pos + 400) % di.getNumSamples();
            p.processBlock (b, midi);
        }
    }
};

struct Job
{
    juce::String name;
    double stopAt;
    float scale = 1.0f;
    std::function<void (StDnProcessor&)> setup;
    std::function<void (StDnEditor&)> afterOpen;
    bool strip = false, silent = false, pausedHost = false;
    int waitMs = 0;   // after afterOpen, for what opens on a timer of its own
};

struct Snapshotter : juce::Timer
{
    std::unique_ptr<StDnProcessor> proc;   // fresh for every job: nothing learned yet, default display time
    Feed feed;
    juce::File dir;
    std::vector<Job> jobs;
    size_t index = 0;
    int ticks = 0;
    juce::uint32 heldUntil = 0;
    std::unique_ptr<juce::Component> view;

    void timerCallback() override
    {
        constexpr int liveTicks = 70;
        if (view == nullptr)
        {
            if (index >= jobs.size()) { stopTimer(); juce::JUCEApplicationBase::quit(); return; }
            const auto& job = jobs[index];
            proc = std::make_unique<StDnProcessor>();
            proc->setPlayConfigDetails (2, 2, 48000.0, 512);
            proc->prepareToPlay (48000.0, 512);
            proc->presets.loadPreset (0);
            if (job.setup) job.setup (*proc);
            // end at `stopAt` seconds into the DI (second pass: the profile is learned), the last ticks live
            feed.pos = 0;
            feed.silent = job.silent;
            if (! job.pausedHost) feed (*proc, (int) ((8.0 + job.stopAt) * 48000.0) - liveTicks * 800);
            if (job.strip)
            {
                view = proc->createStripView();
                view->setSize (680, 148);
            }
            else
            {
                view.reset (proc->createEditor());
                view->setSize (juce::roundToInt (StDnEditor::designWidth * job.scale), juce::roundToInt (StDnEditor::designHeight * job.scale));
                dynamic_cast<StDnEditor*> (view.get())->driveFramesManually();   // the same picture in every run
            }
            ticks = 0;
        }
        if (juce::Time::getMillisecondCounter() < heldUntil) return;
        if (! jobs[index].pausedHost) feed (*proc, 800);
        if (auto* ed = dynamic_cast<StDnEditor*> (view.get())) ed->stepFrame (800.0 / 48000.0);
        if (++ticks == liveTicks - 25 && jobs[index].afterOpen)
        {
            jobs[index].afterOpen (*dynamic_cast<StDnEditor*> (view.get()));
            heldUntil = juce::Time::getMillisecondCounter() + (juce::uint32) jobs[index].waitMs;
        }
        if (ticks < liveTicks) return;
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
juce::String snapshotOnly;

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
        auto set = [] (const juce::String& id, float v) { return [id, v] (StDnProcessor& p) { setParam (p, id, v); }; };
        auto seconds = [] (double s) { return [s] (StDnProcessor& p) { p.uiState.setProperty ("displaySeconds", s, nullptr); }; };
        auto point = [] (juce::Component& c, juce::Point<float> at)
        {
            const auto e = st::testing::mouseEvent (c, at).withNewPosition (at);
            c.mouseEnter (e);
            c.mouseMove (e);
        };
        snap->jobs = {
            { .name = "01_playing", .stopAt = 6.2 },
            { .name = "02_pause", .stopAt = 5.35 },
            { .name = "03_chugs", .stopAt = 2.5, .setup = set (ids::strength, 100.0f) },
            { .name = "04_threshold_low", .stopAt = 4.0, .setup = set (ids::threshold, -70.0f) },
            { .name = "05_bypass", .stopAt = 4.0, .setup = set (ids::bypass, 1.0f) },
            { .name = "06_delta_small", .stopAt = 5.9, .scale = 0.75f, .setup = set (ids::delta, 1.0f) },
            { .name = "07_multiview", .stopAt = 3.0, .afterOpen = [] (StDnEditor& ed) { ed.openMultiView(); } },
            { .name = "08_strip", .stopAt = 3.0, .strip = true },
            { .name = "09_threshold_high", .stopAt = 5.35, .setup = set (ids::threshold, -20.0f) },
            { .name = "10_threshold_min", .stopAt = 5.35, .setup = set (ids::threshold, -90.0f) },
            { .name = "11_threshold_max", .stopAt = 5.35, .setup = set (ids::threshold, 0.0f) },
            { .name = "12_silence", .stopAt = 0.0, .silent = true },
            { .name = "13_first_open", .stopAt = 0.0, .pausedHost = true },
            { .name = "14_strength_zero", .stopAt = 5.35, .setup = set (ids::strength, 0.0f) },
            { .name = "15_label_collision", .stopAt = 5.35, .setup = set (ids::threshold, -61.0f) },
            { .name = "16_label_close", .stopAt = 5.35, .setup = set (ids::threshold, -54.0f) },
            { .name = "17_two_seconds", .stopAt = 5.35, .setup = seconds (2.0) },
            { .name = "18_sixteen_seconds", .stopAt = 5.35, .setup = seconds (16.0) },
            { .name = "19_dial_typing", .stopAt = 5.35, .afterOpen = [] (StDnEditor& ed) { ed.getDial().showTextEntry(); } },
            { .name = "30_line_typing", .stopAt = 5.35, .afterOpen = [] (StDnEditor& ed) { st::testing::doubleClick (ed.getLevelView(), ed.getLevelView().handleBounds().getCentre()); } },
            { .name = "31_line_typing_top", .stopAt = 5.35, .setup = set (ids::threshold, 0.0f), .afterOpen = [] (StDnEditor& ed) { st::testing::doubleClick (ed.getLevelView(), ed.getLevelView().handleBounds().getCentre()); } },
            { .name = "20_line_hover", .stopAt = 5.6, .afterOpen = [point] (StDnEditor& ed) { point (ed.getLevelView(), ed.getLevelView().handleBounds().getCentre()); } },
            { .name = "21_knob_hover", .stopAt = 5.6, .afterOpen = [point] (StDnEditor& ed)
                { for (auto* k : ed.getKnobs()) point (*k, k->getDialBounds().getCentre()); } },
            { .name = "25_knob_typing", .stopAt = 5.35, .afterOpen = [] (StDnEditor& ed) { ed.getKnobs()[1]->showTextEntry(); } },
            { .name = "26_undo_history", .stopAt = 5.35, .afterOpen = [] (StDnEditor& ed)
                {
                    auto& view = ed.getLevelView();
                    const auto at = view.handleBounds().getCentre();
                    view.mouseDown (st::testing::mouseEvent (view, at));
                    view.mouseDrag (st::testing::mouseEvent (view, at.translated (0.0f, 12.0f)));
                    view.mouseUp (st::testing::mouseEvent (view, at.translated (0.0f, 12.0f)));
                    juce::Timer::callAfterDelay (150, [safe = juce::Component::SafePointer<st::HeaderBar> (findHeader (ed))]
                    {
                        if (safe == nullptr) return;
                        safe->showUndoHistory();
                        for (auto* c : safe->getParentComponent()->getChildren())
                            if (auto* list = dynamic_cast<st::UndoHistoryList*> (c)) list->setKeepOpen (true);
                    });
                }, .waitMs = 600 },
            { .name = "27_save_prompt", .stopAt = 5.35, .afterOpen = [] (StDnEditor& ed)
                { if (auto* h = findHeader (ed)) st::TextPrompt::show (*h->getParentComponent(), "Save preset", "My guitar", "Save", {}); } },
            { .name = "22_smallest", .stopAt = 5.35, .scale = 0.6f },
            { .name = "23_largest", .stopAt = 5.35, .scale = 2.0f },
            { .name = "24_strength_half", .stopAt = 5.35, .setup = set (ids::strength, 40.0f) },
            { .name = "28_three_quarters", .stopAt = 5.35, .scale = 0.75f },
            { .name = "29_extreme", .stopAt = 5.6, .setup = [] (StDnProcessor& p) { p.presets.loadPreset (2); p.uiState.setProperty ("displaySeconds", 8.0, nullptr); } },
        };
        // --only <text>: just the pictures with that in their name
        if (snapshotOnly.isNotEmpty())
            std::erase_if (snap->jobs, [] (const Job& j) { return ! j.name.contains (snapshotOnly); });
        if (snap->jobs.empty())
        {
            std::cout << "no picture with \"" << snapshotOnly << "\" in its name" << std::endl;
            std::_Exit (2);
        }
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
    if (const int at = args.indexOf ("--only"); at >= 0) snapshotOnly = args[at + 1];
    juce::JUCEApplicationBase::createInstance = &createSnapshotApp;
    return st::runTestApp (argc, argv);
}
